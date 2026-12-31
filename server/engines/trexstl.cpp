/*
This file is part of "Ostinato"

This is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program.  If not, see <http://www.gnu.org/licenses/>
*/

#include "trexstl.h"

#include "abstractprotocol.h"
#include "ip4.pb.h"
#include "packetlistcount.h"    // kMaxGapNs
#include "protocollistiterator.h"
#include "settings.h"
#include "streambase.h"
#include "tcp.pb.h"
#include "trexastf.h"
#include "udp.pb.h"
#include "../common/astfprofile.h"

#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>

struct TrexServer
{
    QList<int> ids;     // of its ports in drone; written only while they are made
    QMutex mutex;       // of the two below, never held while anything is waited
    std::weak_ptr<EngineScript> astf;   // the last run of connections
    int astfPort = -1;  // the port that has it
};

namespace {

constexpr int kMaxStreams = 10000;
constexpr int kMaxListValues = 65535;
constexpr int kComparedFrames = 64;

const QString kUnsupported = QStringLiteral("unsupported_feature");
const QString kOutOfRange = QStringLiteral("out_of_range");

struct JobProblem { QString code, text; };

// What a modifier does to the template, as the job says it
struct Field
{
    int offset, size;
    quint32 mask;
    OstProto::VariableField::Mode mode;
    qint64 init = 0, min = 0, max = 0, step = 0;
    QList<quint32> values;      // list

    QJsonObject toJson() const
    {
        static const char *const kOps[] = {"inc", "dec", "random", "list"};
        QJsonObject json{{"offset", offset}, {"size", size},
                         {"op", kOps[mode]}, {"mask", qint64(mask)}};
        if (mode == OstProto::VariableField::kList) {
            QJsonArray list;
            for (quint32 value : values)
                list.append(qint64(value));
            json.insert("values", list);
            return json;
        }
        if (mode != OstProto::VariableField::kRandom) {
            json.insert("init", init);
            json.insert("step", step);
        }
        json.insert("min", min);
        json.insert("max", max);
        return json;
    }

    // What TRex writes in frame 'i'; a random field is left as it is
    void apply(QByteArray &frame, int i) const
    {
        quint32 value = 0;
        if (mode == OstProto::VariableField::kRandom)
            return;
        if (mode == OstProto::VariableField::kList) {
            value = values.at(i % values.size());
        } else {
            const qint64 delta = (i % ((max - min + 1) / step)) * step;
            value = quint32(mode == OstProto::VariableField::kIncrement
                            ? init + delta : init - delta);
        }
        for (int b = 0; b < size; b++) {
            const int shift = 8 * (size - 1 - b);
            const uchar byteMask = uchar(mask >> shift);
            frame[offset + b] = char((uchar(frame.at(offset + b)) & ~byteMask)
                                     | (uchar(value >> shift) & byteMask));
        }
    }
};

// The first IP and the first TCP or UDP header of the frames of a stream
struct Headers
{
    const AbstractProtocol *ip = nullptr, *l4 = nullptr;
};

// The modifiers of the stream that change something, at their place in the
// frame of 'length' bytes
QList<Field> fieldsOf(const StreamBase &stream, int length, Headers *headers,
                      JobProblem *problem)
{
    QList<Field> fields;
    std::unique_ptr<ProtocolListIterator> iter(
        stream.createProtocolListIterator());
    const AbstractProtocol *previous = nullptr;
    while (iter->hasNext()) {
        const AbstractProtocol *protocol = iter->next();
        const quint32 number = protocol->protocolNumber();
        if (!headers->ip && (number == OstProto::Protocol::kIp4FieldNumber
                    || number == OstProto::Protocol::kIp6FieldNumber))
            headers->ip = protocol;
        // only right after that IP: TRex would take its addresses for the
        // checksum of what is behind an inner one
        if (!headers->l4 && headers->ip && previous == headers->ip
                && (number == OstProto::Protocol::kTcpFieldNumber
                    || number == OstProto::Protocol::kUdpFieldNumber))
            headers->l4 = protocol;
        previous = protocol;
        if (number == OstProto::Protocol::kUserScriptFieldNumber
                && protocol->protocolFrameVariableCount() > 1) {
            *problem = {kUnsupported, "a user script that varies from frame "
                                      "to frame cannot be sent by TRex"};
            return {};
        }

        for (int k = 0; k < protocol->variableFieldCount(); k++) {
            const OstProto::VariableField &vf = protocol->variableField(k);
            Field field;
            field.size = 1 << vf.type();
            // drone skips a field that does not fit in its protocol
            const qint64 at = protocol->protocolFrameOffset()
                              + qint64(vf.offset());
            if (qint64(vf.offset()) + field.size
                        > protocol->protocolFrameSize()
                    || at < 0 || at + field.size > length)
                continue;
            field.offset = int(at);

            const quint32 top = field.size == 4
                ? 0xffffffffu : (1u << (8 * field.size)) - 1;
            field.mask = vf.mask() & top;
            field.mode = vf.mode();
            if (field.mask == 0)
                continue;

            if (vf.mode() == OstProto::VariableField::kRandom) {
                field.max = top;
            } else if (vf.mode() == OstProto::VariableField::kList) {
                if (vf.list_values_size() > kMaxListValues) {
                    *problem = {kOutOfRange, QStringLiteral("a list of more "
                        "than %1 values").arg(kMaxListValues)};
                    return {};
                }
                if (vf.list_values_size() < 2)
                    continue;       // the value is in the template
                for (quint32 value : vf.list_values())
                    field.values.append(value & field.mask);
            } else {
                const quint64 count = qMax(vf.count(), 1u);
                if (count == 1 || vf.step() == 0)
                    continue;       // the value is in the template
                // shortcut: TRex goes on from the other end with what is left
                // of a step, so the range is count whole steps; one that ends
                // beyond the field is refused (a value list could say it)
                const quint64 span = count * vf.step() - 1;
                const bool up =
                    vf.mode() == OstProto::VariableField::kIncrement;
                if (vf.value() > top
                        || span > (up ? top - vf.value() : vf.value())) {
                    *problem = {kOutOfRange, QStringLiteral("a modifier of "
                        "%1 values in steps of %2 from %3 does not fit in its "
                        "%4 bits").arg(count).arg(vf.step()).arg(vf.value())
                        .arg(8 * field.size)};
                    return {};
                }
                field.init = vf.value();
                field.step = vf.step();
                field.min = up ? field.init : field.init - qint64(span);
                field.max = up ? field.init + qint64(span) : field.init;
            }
            fields.append(field);
        }
    }
    return fields;
}

// Which checksums TRex has to compute again, and the bytes they are in
QJsonValue checksumOf(const Headers &headers, const QByteArray &packet,
                      QByteArray *ignored, JobProblem *problem)
{
    if (!headers.ip)
        return QJsonValue::Null;
    const bool ip4 = headers.ip->protocolNumber()
                     == OstProto::Protocol::kIp4FieldNumber;
    if (!ip4 && !headers.l4)
        return QJsonValue::Null;

    const auto byHand = [](const AbstractProtocol *protocol) {
        OstProto::Protocol data;
        protocol->protoDataCopyInto(data);
        switch (protocol->protocolNumber()) {
        case OstProto::Protocol::kIp4FieldNumber:
            return data.GetExtension(OstProto::ip4).is_override_cksum();
        case OstProto::Protocol::kTcpFieldNumber:
            return data.GetExtension(OstProto::tcp).is_override_cksum();
        case OstProto::Protocol::kUdpFieldNumber:
            return data.GetExtension(OstProto::udp).is_override_cksum();
        default:
            return false;
        }
    };
    if (byHand(headers.ip) || (headers.l4 && byHand(headers.l4))) {
        *problem = {kUnsupported, "a checksum set by hand cannot be kept "
                                  "while modifiers change the frame"};
        return QJsonValue::Null;
    }

    const auto skip = [&](int at) {
        for (int b = qMax(at, 0); b < at + 2 && b < packet.size(); b++)
            (*ignored)[b] = char(0xff);
    };
    const int l3 = headers.ip->protocolFrameOffset();
    if (ip4)
        skip(l3 + 10);
    if (!headers.l4)
        return QJsonObject{{"kind", "ipv4"}, {"l3", l3}};

    const bool udp = headers.l4->protocolNumber()
                     == OstProto::Protocol::kUdpFieldNumber;
    const int l4 = headers.l4->protocolFrameOffset();
    skip(l4 + (udp ? 6 : 16));
    return QJsonObject{{"kind", "l4"}, {"l3", l3}, {"l4", l4},
                       {"type", udp ? "udp" : "tcp"}};
}

// The packet, fields and checksum of a stream; empty with a problem
QJsonObject packetOf(const StreamBase &stream, JobProblem *problem)
{
    QByteArray packet(kMaxDronePktSize, 0);
    const auto frame = [&](QByteArray &buf, int i) {
        buf.resize(kMaxDronePktSize);
        buf.resize(stream.frameValue(reinterpret_cast<uchar*>(buf.data()),
                                     int(buf.size()), i));
    };
    frame(packet, 0);

    Headers headers;
    const QList<Field> fields =
        fieldsOf(stream, int(packet.size()), &headers, problem);
    if (!problem->text.isEmpty())
        return {};

    QByteArray ignored(packet.size(), 0);   // the bits not compared
    QJsonValue checksum = QJsonValue::Null;
    if (!fields.isEmpty()) {
        checksum = checksumOf(headers, packet, &ignored, problem);
        if (!problem->text.isEmpty())
            return {};
    }

    // ignored has only the checksums yet: a modifier of one would be lost
    for (const Field &field : fields) {
        for (int b = 0; b < field.size; b++) {
            const uchar bits =
                uchar(field.mask >> (8 * (field.size - 1 - b)));
            if (bits && ignored.at(field.offset + b)) {
                *problem = {kUnsupported,
                            "a modifier of a checksum that TRex computes"};
                return {};
            }
        }
    }
    QJsonArray array;
    for (const Field &field : fields) {
        for (int b = 0; field.mode == OstProto::VariableField::kRandom
                        && b < field.size; b++) {
            char &skipped = ignored[field.offset + b];
            skipped = char(uchar(skipped)
                           | uchar(field.mask >> (8 * (field.size - 1 - b))));
        }
        array.append(field.toJson());
    }

    // Whatever else varies (address modes, random payload) shows here
    QByteArray drone;
    for (int i = 0; i < kComparedFrames; i++) {
        frame(drone, i);
        QByteArray trex = packet;
        for (const Field &field : fields)
            field.apply(trex, i);
        bool same = drone.size() == trex.size();
        for (int b = 0; same && b < trex.size(); b++)
            same = !((trex.at(b) ^ drone.at(b)) & ~ignored.at(b));
        if (!same) {
            *problem = {kUnsupported, QStringLiteral("TRex cannot make frame "
                "%1 as drone does; what varies has to be a field modifier")
                .arg(i + 1)};
            return {};
        }
    }

    // TRex writes these bits itself: without them the same streams always give
    // the same job
    for (int b = 0; b < packet.size(); b++)
        packet[b] = char(packet.at(b) & ~ignored.at(b));
    return {{"packet", QString::fromLatin1(packet.toHex())},
            {"fields", array}, {"checksum", checksum}};
}

// A rate of 0, and what drone takes for it, is the top speed
QJsonValue rateOrNull(double rate)
{
    return std::isfinite(rate) && rate > 0 ? QJsonValue(rate)
                                           : QJsonValue(QJsonValue::Null);
}

// What drone waits after the last burst or packet of a stream; 0: top speed
double gapUs(const StreamBase &stream)
{
    const double rate = stream.sendUnit() == StreamBase::e_su_bursts
        ? stream.burstRate() : stream.packetRate();
    return rate > 0 ? qMin(1e6 / rate, kMaxGapNs / 1000) : 0;
}

QJsonObject makeJob(const QList<const StreamBase*> &streams,
                    OstProto::TransmitMode mode, JobProblem *problem)
{
    const auto enabled = std::count_if(streams.begin(), streams.end(),
        [](const StreamBase *stream) { return stream->isEnabled(); });
    if (enabled > kMaxStreams) {
        *problem = {kOutOfRange,
                    QStringLiteral("more than %1 streams").arg(kMaxStreams)};
        return {};
    }

    const bool interleaved = mode == OstProto::kInterleavedTransmit;
    bool loop = false;      // the last one goes back to the first
    const QList<const StreamBase*> sent = streamsToSend(streams, mode, &loop);
    for (const StreamBase *stream : sent) {
        if (interleaved && stream->sendUnit() == StreamBase::e_su_bursts) {
            *problem = {kUnsupported, QStringLiteral("stream %1: TRex "
                "cannot send bursts in interleaved mode").arg(stream->id())};
            return {};
        }
    }

    QJsonArray array;
    for (int i = 0; i < sent.size(); i++) {
        const StreamBase &stream = *sent.at(i);
        JobProblem refused;
        QJsonObject json = packetOf(stream, &refused);
        if (!refused.text.isEmpty()) {
            *problem = {refused.code, QStringLiteral("stream %1: %2")
                        .arg(stream.id()).arg(refused.text)};
            return {};
        }

        const bool bursts = stream.sendUnit() == StreamBase::e_su_bursts;
        const bool forEver = interleaved
                             || (loop && sent.size() == 1 && !bursts);
        if (forEver) {
            json.insert("mode", "continuous");
            json.insert("pps", rateOrNull(stream.packetRate()));
        } else if (bursts) {
            json.insert("mode", "multi_burst");
            json.insert("packets_per_burst", qint64(stream.burstSize()));
            json.insert("bursts", qint64(stream.numBursts()));
            json.insert("ibg_us", gapUs(stream));
        } else {
            json.insert("mode", "burst");
            json.insert("packets", qint64(stream.numPackets()));
            json.insert("pps", rateOrNull(stream.packetRate()));
        }

        QJsonValue next = QJsonValue::Null;
        if (!forEver && i + 1 < sent.size())
            next = i + 1;
        else if (!forEver && loop)
            next = 0;
        // TRex starts the next stream with the last packet of this one, and adds
        // only the isg of that next one (trex_stl_stream_node.h): so it is the
        // gap of the stream before, or a list goes out faster than asked. The
        // first one of a loop waits it at the start too
        const StreamBase *before = i > 0 ? sent.at(i - 1)
                                 : loop  ? sent.last() : nullptr;
        json.insert("isg_us", before && !forEver ? gapUs(*before) : 0);
        json.insert("self_start", interleaved || i == 0);
        json.insert("next", next);
        array.append(json);
    }
    return {{"streams", array}};
}

} // namespace

EngineCapabilities trexStlCapabilities()
{
    EngineCapabilities caps;
    caps.engineId = "trex-stl";
    caps.engineVersion = "unknown";
    caps.platforms = {"linux-x86_64"};
    // Whether the server is in ASTF mode is only known once it is asked
    caps.tx = caps.rx = caps.statelessStreams = caps.statefulTcp = true;
    caps.hardwareTimestamps = "none";
    caps.rateUnits = {"pps", "bursts_per_sec"};
    caps.transmitModes = {"sequential", "interleaved"};
    caps.lengthModes = {"fixed"};
    caps.fieldModifiers = {"increment", "decrement", "random", "list"};
    caps.signatures = {"guid"};
    caps.protocols = registeredProtocols();
    caps.minFrameBytes = 64;
    caps.maxFrameBytes = 9216;
    caps.timestampSource = "none";
    return caps;
}

QJsonObject trexStlJob(const QList<const StreamBase*> &streams,
                       OstProto::TransmitMode mode, QString *problem,
                       QString *code)
{
    JobProblem refused;
    const QJsonObject job = makeJob(streams, mode, &refused);
    *problem = refused.text;
    if (code)
        *code = refused.code;
    return job;
}

TrexStlBackend::TrexStlBackend(EnginePort *port,
                               const TrexSettings &settings, int trexPort,
                               std::shared_ptr<TrexServer> server)
    : ScriptBackend(port), settings_(settings), trexPort_(trexPort),
      server_(server ? std::move(server) : std::make_shared<TrexServer>())
{
    server_->ids.append(port->id());
}

EngineCapabilities TrexStlBackend::capabilities() const
{
    return trexStlCapabilities();
}

QByteArray TrexStlBackend::makeJob(const QList<const StreamBase*> &streams,
                                   OstProto::TransmitMode mode,
                                   QString *problem, QString *code) const
{
    const QJsonObject job = trexStlJob(streams, mode, problem, code);
    if (job.value("streams").toArray().isEmpty())
        return {};
    return QJsonDocument(job).toJson(QJsonDocument::Compact);
}

EngineScriptSpec TrexStlBackend::scriptSpec() const
{
    if (!otherCounters().isEmpty())     // ASTF: the whole server
        return settings_.scriptSpec();
    return settings_.scriptSpec({"--port=" + QString::number(trexPort_)});
}

BackendResult TrexStlBackend::start()
{
    const BackendResult result = ScriptBackend::start();
    if (result.ok && !otherCounters().isEmpty()) {
        QMutexLocker lock(&server_->mutex);
        server_->astf = lastRun();
        server_->astfPort = port().id();
    }
    return result;
}

bool TrexStlBackend::isTransmitting() const
{
    const int busy = astfPort();
    return (busy >= 0 && busy != port().id())
        || ScriptBackend::isTransmitting();
}

BackendResult TrexStlBackend::prepareAstf(const OstProto::AstfProfile &profile)
{
    if (isTransmitting())
        return {false, "the port is transmitting", {}};

    const SafetyPolicy &safety = port().safetyPolicy();
    const QString *limit = !safety.targets.isEmpty() ? &kSafetyAllowedTargetsKey
        : safety.maxBitsPerSec > 0 ? &kSafetyMaxRateKey
        : safety.maxPacketsPerSec > 0 ? &kSafetyMaxPacketRateKey : nullptr;
    if (limit)
        return refuseOther(QString("drone cannot see the traffic of TCP "
            "connections, and %1 in drone.ini sets a limit").arg(*limit));
    if (safety.maxTransmitSeconds
            && profile.duration_sec() > safety.maxTransmitSeconds)
        return refuseOther(QString("duration_sec is over %1 in drone.ini, "
            "%2 s").arg(kSafetyMaxDurationKey,
                        QString::number(safety.maxTransmitSeconds)));

    QStringList problems;
    for (const ValidationIssue &issue : validateAstf(profile))
        problems.append(issue.field + ": " + issue.reason);
    if (!problems.isEmpty())
        return refuseOther(problems.join("; "));

    prepareOther(QJsonDocument(trexAstfJob(profile))
                     .toJson(QJsonDocument::Compact), trexAstfCounters());
    return {};
}

QList<int> TrexStlBackend::astfPorts() const
{
    return server_->ids;
}

int TrexStlBackend::astfPort() const
{
    std::weak_ptr<EngineScript> last;
    int id;
    {
        QMutexLocker lock(&server_->mutex);
        last = server_->astf;
        id = server_->astfPort;
    }
    // busy while its process lives, also one that stops or has failed
    const std::shared_ptr<EngineScript> run = last.lock();
    return run && run->isAlive() ? id : -1;
}

std::optional<OstProto::AstfStats> TrexStlBackend::astfStats() const
{
    if (otherCounters().isEmpty() || !lastRun())
        return std::nullopt;
    return trexAstfStats(*lastRun(), stopAskedOfRun());
}

QList<ScriptPort> createTrexPorts(const QSettings &settings,
                                  const QString &scriptPath, int firstId,
                                  QString *problem)
{
    problem->clear();
    if (!settings.contains(kTrexPythonKey) && !settings.contains(kTrexPortsKey))
        return {};

    TrexSettings trex;
    trex.python = settings.value(kTrexPythonKey).toString();
    trex.script = scriptPath;
    trex.clientPath = settings.value(kTrexClientPathKey).toString();
    trex.server = settings.value(kTrexServerKey, trex.server).toString();

    const auto refuse = [problem](const char *why) {
        *problem = why;
        return QList<ScriptPort>();
    };
    const QFileInfo python(trex.python), client(trex.clientPath);
    if (!python.isAbsolute() || !python.isFile())
        return refuse("Engines/TRex/Python is not the absolute path of a "
                      "file");
    if (!client.isAbsolute() || !client.isDir())
        return refuse("Engines/TRex/ClientPath is not the absolute path of a "
                      "folder");
    if (!QFileInfo(scriptPath).isFile())
        return refuse("the TRex script of drone is missing");
    // a host name or an address, nothing Python could take for an option
    static const QRegularExpression kHost(
        QRegularExpression::anchoredPattern("[A-Za-z0-9.:][A-Za-z0-9.:-]*"));
    if (!kHost.match(trex.server).hasMatch())
        return refuse("Engines/TRex/Server is not a host name or an address");

    const QList<int> numbers = enginePorts(settings, kTrexPortsKey);
    if (numbers.isEmpty())
        return refuse("Engines/TRex/Ports is not a list of different "
                      "numbers from 0 to 255");

    QList<ScriptPort> ports;
    const auto server = std::make_shared<TrexServer>();
    for (int number : numbers) {
        auto *port = new EnginePort(firstId + int(ports.size()),
                                    QStringLiteral("trex:%1").arg(number));
        ports.append({port, new TrexStlBackend(port, trex, number, server)});
    }
    return ports;
}
