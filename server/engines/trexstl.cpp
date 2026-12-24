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
#include "externaljob.h"
#include "framevalueattrib.h"
#include "ip4.pb.h"
#include "pcapbackend.h"    // packetListErrorText()
#include "protocollistiterator.h"
#include "protocolmanager.h"
#include "settings.h"
#include "streambase.h"
#include "tcp.pb.h"
#include "udp.pb.h"

#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QTemporaryDir>

#include <algorithm>
#include <cmath>

extern ProtocolManager *OstProtocolManager;

namespace {

constexpr int kMaxStreams = 10000;
constexpr int kMaxListValues = 65535;
constexpr int kComparedFrames = 64;
constexpr qint64 kMaxCounter = qint64(1) << 53;     // exact in JSON
constexpr int kMaxMessage = 500;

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

QJsonObject makeJob(const QList<const StreamBase*> &streams,
                    OstProto::TransmitMode mode, JobProblem *problem)
{
    QList<const StreamBase*> enabled;
    for (const StreamBase *stream : streams) {
        if (stream->isEnabled())
            enabled.append(stream);
    }
    if (enabled.size() > kMaxStreams) {
        *problem = {kOutOfRange,
                    QStringLiteral("more than %1 streams").arg(kMaxStreams)};
        return {};
    }
    std::sort(enabled.begin(), enabled.end(),
              [](const StreamBase *a, const StreamBase *b) {
        return StreamBase::StreamLessThan(const_cast<StreamBase*>(a),
                                          const_cast<StreamBase*>(b));
    });

    const bool interleaved = mode == OstProto::kInterleavedTransmit;
    QList<const StreamBase*> sent;
    bool loop = false;      // the last one goes back to the first
    for (const StreamBase *stream : std::as_const(enabled)) {
        if (interleaved) {
            if (stream->sendUnit() == StreamBase::e_su_bursts) {
                *problem = {kUnsupported, QStringLiteral("stream %1: TRex "
                    "cannot send bursts in interleaved mode")
                    .arg(stream->id())};
                return {};
            }
            sent.append(stream);
            continue;
        }
        if (stream->frameCount() > 0)
            sent.append(stream);
        loop = stream->nextWhat() == StreamBase::e_nw_goto_id;
        if (loop || stream->nextWhat() == StreamBase::e_nw_stop)
            break;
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
            const double rate = stream.burstRate();
            json.insert("mode", "multi_burst");
            json.insert("packets_per_burst", qint64(stream.burstSize()));
            json.insert("bursts", qint64(stream.numBursts()));
            json.insert("ibg_us", rate > 0 ? 1e6 / rate : 0.0);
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
        json.insert("self_start", interleaved || i == 0);
        json.insert("next", next);
        array.append(json);
    }
    return {{"streams", array}};
}

} // namespace

std::optional<TrexEvent> parseTrexEvent(const QByteArray &line)
{
    const QJsonObject json = QJsonDocument::fromJson(line).object();
    const QString name = json.value("event").toString();
    TrexEvent event;
    if (name == "running")
        return event;
    if (name == "error") {
        const QJsonValue message = json.value("message");
        if (!message.isString())
            return std::nullopt;
        event.kind = TrexEvent::Error;
        event.message = message.toString().left(kMaxMessage);
        return event;
    }
    if (name != "stats" && name != "end")
        return std::nullopt;
    event.kind = name == "end" ? TrexEvent::End : TrexEvent::Stats;

    static constexpr struct {
        const char *name;
        quint64 EngineCounters::*member;
    } kCounters[] = {
        {"opackets", &EngineCounters::txPkts},
        {"obytes", &EngineCounters::txBytes},
        {"ipackets", &EngineCounters::rxPkts},
        {"ibytes", &EngineCounters::rxBytes},
        {"oerrors", &EngineCounters::txFailures},
        {"ierrors", &EngineCounters::rxErrors}};
    for (const auto &counter : kCounters) {
        // -1: missing, of another type or not a whole number of 64 bits
        const qint64 value =
            json.value(QLatin1String(counter.name)).toInteger(-1);
        if (value < 0 || value > kMaxCounter)
            return std::nullopt;
        event.counters.*counter.member = quint64(value);
    }
    event.seconds = json.value("seconds").toDouble(-1);
    if (!(event.seconds >= 0 && event.seconds <= 1e9))
        return std::nullopt;
    return event;
}

EngineCapabilities trexStlCapabilities()
{
    EngineCapabilities caps;
    caps.engineId = "trex-stl";
    caps.engineVersion = "unknown";
    caps.platforms = {"linux-x86_64"};
    caps.tx = caps.rx = caps.statelessStreams = true;
    caps.hardwareTimestamps = "none";
    caps.rateUnits = {"pps", "bursts_per_sec"};
    caps.transmitModes = {"sequential", "interleaved"};
    caps.lengthModes = {"fixed"};
    caps.fieldModifiers = {"increment", "decrement", "random", "list"};
    caps.signatures = {"guid"};
    const auto *protocols = OstProto::Protocol_k_descriptor();
    for (int i = 0; i < protocols->value_count(); i++) {
        const int number = protocols->value(i)->number();
        if (OstProtocolManager->isRegisteredProtocol(number))
            caps.protocols.append(number);
    }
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

struct TrexStlBackend::Run
{
    QTemporaryDir dir;          // the job file
    bool running = false, ended = false, stopRequested = false;
    QString error;              // why it failed, as a line said it
    EngineCounters counters;
    double seconds = 0;
    ExternalJob job;            // last: ends before what onLine() writes
};

TrexStlBackend::TrexStlBackend(EnginePort *port,
                               const TrexStlSettings &settings, int trexPort)
    : port_(port), settings_(settings), trexPort_(trexPort)
{
    port_->setEngine(this);
}

TrexStlBackend::~TrexStlBackend()
{
    TrexStlBackend::cleanup();
    port_->setEngine(nullptr);
}

EngineCapabilities TrexStlBackend::capabilities() const
{
    return trexStlCapabilities();
}

QList<const StreamBase*> TrexStlBackend::streams() const
{
    QList<const StreamBase*> streams;
    for (int i = 0; i < port_->streamCount(); i++)
        streams.append(port_->streamAtIndex(i));
    return streams;
}

QList<ValidationIssue> TrexStlBackend::validate() const
{
    OstProto::StreamConfigList config;
    for (const StreamBase *stream : streams())
        stream->protoDataCopyInto(*config.add_stream());
    QList<ValidationIssue> issues = validateStreams(capabilities(), config);
    if (!issues.isEmpty())
        return issues;

    OstProto::Port port;
    port_->protoDataCopyInto(&port);
    QString problem, code;
    trexStlJob(streams(), port.transmit_mode(), &problem, &code);
    if (!problem.isEmpty())
        issues.append({code, {}, problem, {}});
    return issues;
}

BackendResult TrexStlBackend::prepare()
{
    if (isTransmitting())
        return {false, "the port is transmitting", {}};
    stop();         // the script of a transmission that failed may still run
    retire();
    json_.clear();
    job_ = JobLifecycle();
    job_.moveTo(JobState::Validating);

    const auto fail = [this](const QString &text) {
        job_.moveTo(JobState::Failed, text);
        return BackendResult{false, text, {}};
    };
    const EngineCapabilities engine = capabilities();
    const QList<const StreamBase*> all = streams();
    int errorFlags = 0;
    QByteArray buf(kMaxDronePktSize, 0);
    for (const StreamBase *stream : all) {
        if (!stream->isEnabled())
            continue;
        OstProto::StreamConfigList one;
        stream->protoDataCopyInto(*one.add_stream());
        const QList<ValidationIssue> refused = validateStreams(engine, one);
        if (!refused.isEmpty())
            return fail(QStringLiteral("stream %1: %2")
                        .arg(stream->id()).arg(refused.first().reason));
        FrameValueAttrib attrib;
        stream->frameValue(reinterpret_cast<uchar*>(buf.data()),
                           int(buf.size()), 0, &attrib);
        errorFlags |= int(attrib.errorFlags);
    }
    job_.moveTo(JobState::Preparing);

    OstProto::Port port;
    port_->protoDataCopyInto(&port);
    QString problem;
    const QJsonObject job = trexStlJob(all, port.transmit_mode(), &problem);
    if (!problem.isEmpty())
        return fail(problem);
    if (!job.value("streams").toArray().isEmpty())
        json_ = QJsonDocument(job).toJson(QJsonDocument::Compact);
    port_->updatePacketList();      // nothing is left to apply
    return {true, {}, packetListErrorText(errorFlags, 0)};
}

BackendResult TrexStlBackend::start()
{
    if (run_ || job_.state() != JobState::Preparing || port_->isDirty())
        return {false, "the streams of the port are not prepared", {}};

    if (json_.isEmpty()) {      // nothing to send: done at once
        job_.moveTo(JobState::Running);
        job_.moveTo(JobState::Completed);
        return {};
    }

    auto run = std::make_unique<Run>();
    const QString jobPath = run->dir.filePath("job.json");
    QFile file(jobPath);
    if (!run->dir.isValid() || !file.open(QIODevice::WriteOnly)
            || file.write(json_) != json_.size() || !file.flush()) {
        const QString text = "TRex: cannot write the job file";
        job_.moveTo(JobState::Failed, text);
        return {false, text, {}};
    }
    file.close();

    ExternalJobSpec spec;
    spec.program = settings_.python;
    spec.arguments = QStringList{"-I", "-B", settings_.script,
        "--client-path=" + settings_.clientPath,
        "--server=" + settings_.server,
        "--port=" + QString::number(trexPort_), "--job=" + jobPath};
    spec.workDir = run->dir.path();
    spec.silenceTimeoutMs = settings_.silenceTimeoutMs;
    spec.stopGraceMs = settings_.stopGraceMs;

    run_ = std::move(run);
    Run *current = run_.get();
    current->job.start(spec, [this, current](const QByteArray &line) {
        onLine(*current, line);
    });
    return {};
}

void TrexStlBackend::onLine(Run &run, const QByteArray &line)
{
    const std::optional<TrexEvent> event = parseTrexEvent(line);

    QMutexLocker lock(&mutex_);
    if (run.ended || !run.error.isEmpty())
        return;
    if (!event) {
        run.error = "TRex: the script wrote a line that cannot be read";
        qWarning("%s", qPrintable(run.error));
        run.job.requestStop();
        return;
    }
    switch (event->kind) {
    case TrexEvent::Running:
        run.running = true;
        QFile::remove(run.dir.filePath("job.json"));    // read by now
        break;
    case TrexEvent::End:
        run.ended = true;
        [[fallthrough]];
    case TrexEvent::Stats: {
        // a process outside drone counts: they must not go down
        EngineCounters &c = run.counters;
        const EngineCounters &n = event->counters;
        c = {qMax(c.txPkts, n.txPkts), qMax(c.txBytes, n.txBytes),
             qMax(c.rxPkts, n.rxPkts), qMax(c.rxBytes, n.rxBytes),
             qMax(c.txFailures, n.txFailures),
             qMax(c.rxErrors, n.rxErrors)};
        run.seconds = event->seconds;
        break;
    }
    case TrexEvent::Error:
        run.error = "TRex: " + event->message;
        if (run.running)
            run.error += "; the TRex server may still be transmitting";
        qWarning("%s", qPrintable(run.error));
        break;
    }
}

void TrexStlBackend::requestStop()
{
    if (run_ && run_->job.isRunning()) {
        run_->stopRequested = true;
        run_->job.requestStop();
    }
}

// Waits for the final counters. What broke is told by the call that stops
BackendResult TrexStlBackend::stop()
{
    requestStop();
    if (!run_ || !run_->stopRequested)
        return {};
    run_->job.waitForEnd(-1);
    run_->stopRequested = false;
    const QString why = failure();
    if (why.isEmpty())
        return {};
    return {false, why, {}};
}

QString TrexStlBackend::failure() const
{
    if (!run_)
        return {};
    const bool alive = run_->job.isRunning();   // false: all lines are in
    QMutexLocker lock(&mutex_);
    if (!run_->error.isEmpty())
        return run_->error;
    if (alive || run_->ended)
        return {};

    const ExternalJobEnd end = run_->job.end();
    if (!end.started)
        return "TRex: the Python of Engines/TRex/Python could not be run";
    QString why;
    if (end.silent) {
        why = QStringLiteral("the script said nothing for %1 s")
                  .arg(settings_.silenceTimeoutMs / 1000.0);
    } else if (end.killed) {
        why = "the script had to be killed";
    } else {
        why = end.crashed ? QStringLiteral("the script crashed")
            : QStringLiteral("the script ended with code %1")
                  .arg(end.exitCode);
        const QByteArray last = end.errorTail.trimmed();
        if (!last.isEmpty())
            why += ": " + QString::fromUtf8(
                last.mid(last.lastIndexOf('\n') + 1).right(kMaxMessage));
    }
    return "TRex: " + why + "; the TRex server may still be transmitting";
}

JobState TrexStlBackend::state() const
{
    if (!run_)
        return job_.state();
    const bool alive = run_->job.isRunning();
    QMutexLocker lock(&mutex_);
    if (!run_->error.isEmpty())
        return JobState::Failed;
    if (alive)
        return run_->running ? JobState::Running : JobState::Preparing;
    return run_->ended ? JobState::Completed : JobState::Failed;
}

bool TrexStlBackend::isStarting() const
{
    if (!run_ || !run_->job.isRunning())
        return false;
    QMutexLocker lock(&mutex_);
    return !run_->running && run_->error.isEmpty();
}

bool TrexStlBackend::isTransmitting() const
{
    // only a script that was started is Preparing with a run_
    const JobState now = state();
    return run_ && (now == JobState::Preparing || now == JobState::Running);
}

EngineCounters TrexStlBackend::counters() const
{
    QMutexLocker lock(&mutex_);
    EngineCounters sum = total_;
    if (run_) {
        const EngineCounters &c = run_->counters;
        sum = {sum.txPkts + c.txPkts, sum.txBytes + c.txBytes,
               sum.rxPkts + c.rxPkts, sum.rxBytes + c.rxBytes,
               sum.txFailures + c.txFailures, sum.rxErrors + c.rxErrors};
    }
    return sum;
}

double TrexStlBackend::lastDuration() const
{
    QMutexLocker lock(&mutex_);
    return run_ ? run_->seconds : lastSeconds_;
}

void TrexStlBackend::retire()
{
    if (!run_)
        return;
    total_ = counters();
    lastSeconds_ = lastDuration();
    run_.reset();
}

BackendStats TrexStlBackend::snapshot() const
{
    AbstractPort::PortStats stats;
    port_->stats(&stats);
    return {stats.txAttempts, stats.txPkts, stats.txFailures, stats.txBytes,
            stats.rxPkts, stats.rxBytes, "engine", "none"};
}

void TrexStlBackend::cleanup()
{
    stop();
}

QList<TrexPort> createTrexPorts(const QSettings &settings,
                                const QString &scriptPath, int firstId)
{
    if (!settings.contains(kTrexPythonKey) && !settings.contains(kTrexPortsKey))
        return {};

    TrexStlSettings trex;
    trex.python = settings.value(kTrexPythonKey).toString();
    trex.script = scriptPath;
    trex.clientPath = settings.value(kTrexClientPathKey).toString();
    trex.server = settings.value(kTrexServerKey, trex.server).toString();

    const auto refuse = [](const char *why) {
        qWarning("No TRex ports: %s", why);
        return QList<TrexPort>();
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

    QList<int> numbers;
    // "0,1" in the file is a list; in quotes, one text
    const QStringList items = settings.value(kTrexPortsKey).toStringList()
                                  .join(',').split(',');
    for (const QString &item : items) {
        bool ok = false;
        const int number = item.trimmed().toInt(&ok);
        if (!ok || number < 0 || number > 255 || numbers.contains(number))
            return refuse("Engines/TRex/Ports is not a list of different "
                          "numbers from 0 to 255");
        numbers.append(number);
    }

    QList<TrexPort> ports;
    for (int number : std::as_const(numbers)) {
        auto *port = new EnginePort(firstId + int(ports.size()),
                                    QStringLiteral("trex:%1").arg(number));
        ports.append({port, new TrexStlBackend(port, trex, number)});
    }
    return ports;
}
