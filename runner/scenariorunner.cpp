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

#include "scenariorunner.h"

#include "enginecapabilities.h"
#include "framecutwarning.h"
#include "packet.h"
#include "packetlistcount.h"
#include "ratelayers.h"
#include "rpcframe.h"
#include "sign.pb.h"
#include "streambase.h"
#include "streamrandom.h"

#include <QElapsedTimer>
#include <QEventLoop>
#include <QSet>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>

namespace {

const int kConnectTimeoutMs = 4000;
const int kPollMs = 100;
const int kMaxStopMs = 5000;
// drone copies the counters of the TX thread to the port once a second
// (server/pcaptxstats.cpp): a reading is settled when the next one, 1.2 s
// later, is the same
const int kSettleMs = 1200;
const int kSettleTries = 10;
const int kFewFrames = 4096;
// drone updates its counters no more often
const int kProgressMs = 1000;
const char kCancelledText[] = "the run was cancelled";

// The result of a call that failed
RunCode fail(RunResult &result, RunCode exit, const QString &code,
             const QString &message)
{
    result.code = exit;
    result.error = {code, message, {}};
    return exit;
}

// Asked before something is changed or started
RunCode askCancel(const RunOptions &options, RunResult &result)
{
    if (!options.isCancelled || !options.isCancelled())
        return RunCode::Ok;
    return fail(result, RunCode::Cancelled, "cancelled", kCancelledText);
}

// A document the ports cannot send, with what is wrong with it
RunCode invalidDocument(RunResult &result,
                        const QList<ValidationIssue> &issues,
                        const char *code, const QString &message)
{
    QJsonArray list;
    for (const ValidationIssue &issue : issues)
        list.append(QJsonObject{{"code", issue.code},
                                {"field", issue.field},
                                {"reason", issue.reason},
                                {"recommendation", issue.recommendation}});
    result.issues = list;
    return fail(result, RunCode::Input, code, message);
}

} // namespace

// What the user must know of a command that goes on
void addWarning(QJsonObject &doc, const QString &text)
{
    if (text.isEmpty())
        return;
    const QString before = doc.value("warnings").toString();
    doc["warnings"] = before.isEmpty() ? text.trimmed()
                                       : before + '\n' + text.trimmed();
}

RunCode droneFailure(const DroneClient &client, RunResult &result,
                     const QString &message)
{
    const bool refused = client.errorCode() == "drone_refused"
        || !DroneClient::leaseCode(client.errorCode().toStdString()).isEmpty();
    return fail(result, refused ? RunCode::Refused : RunCode::Connection,
                client.errorCode(), message);
}

RunCode connectDrone(DroneClient &client, const DroneAddress &address,
                     const DroneAuth &auth, RunResult &result,
                     quint32 maxMessageBytes)
{
    QString error;
    if (client.connectTo(address, auth, kConnectTimeoutMs, &error,
                         DroneClient::kCallTimeoutMs, maxMessageBytes))
        return RunCode::Ok;
    const RunCode exit = droneFailure(client, result, error);
    if (client.errorCode() == "tls_pin_mismatch") {
        result.error.details["pinned"] =
            QString::fromLatin1(auth.pinnedSha256);
        result.error.details["presented"] =
            QString::fromLatin1(client.presentedSha256());
    }
    return exit;
}

// The ports of drone, with their configuration
bool readPorts(DroneClient &client, OstProto::PortConfigList *ports,
               QString *error, int timeoutMs, int maxPorts, bool *cut)
{
    OstProto::PortIdList ids;
    if (!client.call(&OstProto::OstService::Stub::getPortIdList,
                     OstProto::Void(), &ids, error, timeoutMs))
        return false;
    QSet<quint32> wanted;
    if (maxPorts) { // before anything else is asked of drone
        OstProto::PortIdList first;
        for (const OstProto::PortId &id : ids.port_id()) {
            if (wanted.contains(id.id()))
                continue;
            if (wanted.size() == maxPorts) {
                if (cut)
                    *cut = true;
                break;
            }
            wanted.insert(id.id());
            *first.add_port_id() = id;
        }
        ids = first;
    }
    if (!client.call(&OstProto::OstService::Stub::getPortConfig, ids, ports,
                     error, timeoutMs))
        return false;
    if (maxPorts) { // drone answers what it likes: once each of those asked
        OstProto::PortConfigList asked;
        for (OstProto::Port &port : *ports->mutable_port())
            if (wanted.remove(port.port_id().id()))
                asked.add_port()->Swap(&port);
        ports->Swap(&asked);
    }
    return true;
}

QString transmitMode(const OstProto::Port &port)
{
    return port.transmit_mode() == OstProto::kInterleavedTransmit
        ? "interleaved" : "sequential";
}

RunCode invalidScenario(RunResult &result,
                        const QList<ValidationIssue> &issues)
{
    return invalidDocument(result, issues, "invalid_scenario",
                           "the scenario cannot be run: see issues");
}

namespace {

void waitMs(int ms)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

// A call that answers an Ack; 'refusal' is the error.code of a kRpcError
template <typename Request>
RunCode ackCall(DroneClient &client,
                void (OstProto::OstService::Stub::*method)(
                    google::protobuf::RpcController *, const Request *,
                    OstProto::Ack *, google::protobuf::Closure *),
                const Request &request, RunResult &result,
                int timeoutMs = DroneClient::kCallTimeoutMs,
                const char *refusal = "drone_refused")
{
    OstProto::Ack ack;
    QString error;
    if (!client.call(method, request, &ack, &error, timeoutMs))
        return droneFailure(client, result, error);
    if (ack.status() != OstProto::Ack::kRpcSuccess) {
        const QString lease = DroneClient::leaseCode(ack.error_code());
        if (lease == "lease_expired")
            client.setLeaseLost();
        return fail(result, RunCode::Refused,
                    lease.isEmpty() ? QString(refusal) : lease,
                    QString::fromStdString(ack.notes()));
    }
    return RunCode::Ok;
}

void tell(const RunOptions &options, RunPhase phase)
{
    if (options.phase)
        options.phase(phase);
}

bool cancelAsked(const RunOptions &options)
{
    return options.isCancelled && options.isCancelled();
}

RunCode readPortStats(DroneClient &client, quint32 portId,
                      OstProto::PortStats *stats, RunResult &result,
                      int timeoutMs = DroneClient::kCallTimeoutMs)
{
    OstProto::PortIdList ids;
    ids.add_port_id()->set_id(portId);
    OstProto::PortStatsList list;
    QString error;
    if (!client.call(&OstProto::OstService::Stub::getStats, ids, &list,
                     &error, timeoutMs))
        return droneFailure(client, result, error);
    if (list.port_stats_size() != 1) // drone leaves out unknown ports
        return fail(result, RunCode::Refused, "drone_refused",
                    "drone has no stats for the port");
    *stats = list.port_stats(0);
    return RunCode::Ok;
}

// One port of a run
struct Target
{
    DroneClient *client = nullptr;
    QString agent;              // of a scenario; empty for --streams
    QString wanted;             // the id or the name of the port
    OstProto::Port port;        // as drone has it
    OstProto::TransmitMode mode = OstProto::kSequentialTransmit; // to set
    bool exactRates = false;    // to set, as the mode
    OstProto::StreamConfigList streams;
    OstProto::StreamIdList old; // the streams it has
    // Of the scenario: TCP connections, and its streams and mode stay
    std::optional<OstProto::AstfProfile> astf;
    OstProto::PortStats before, stats;
    double seconds = 0;
    bool started = false;
    bool stopAsked = false;
    bool streamStats = false;   // of the scenario: turned on and reported
    bool receive = false;       // and nothing else: it is not started
    bool externalEngine = false; // as the manifest of the port says
};

// The port a failure of a scenario is about; --streams has only one
RunCode named(const Target &t, RunCode exit, RunResult &result)
{
    if (exit != RunCode::Ok && !t.agent.isEmpty()) {
        result.error.details["agent"] = t.agent.left(200);
        if (!t.wanted.isEmpty())
            result.error.details["port"] = t.wanted.left(200);
    }
    return exit;
}

OstProto::PortIdList portIdList(const Target &t)
{
    OstProto::PortIdList list;
    *list.add_port_id() = t.port.port_id();
    return list;
}

RunCode findPort(Target &t, RunResult &result)
{
    QString error;
    OstProto::PortConfigList ports;
    if (!readPorts(*t.client, &ports, &error))
        return droneFailure(*t.client, result, error);

    for (const OstProto::Port &port : ports.port()) {
        if (isWantedPort(port.port_id().id(),
                         QString::fromStdString(port.name()), t.wanted)) {
            t.port = port;
            t.mode = port.transmit_mode();
            t.exactRates = port.exact_interleaved_rates();
            return RunCode::Ok;
        }
    }
    return fail(result, RunCode::Input, "port_not_found",
                "drone has no port " + t.wanted.left(200));
}

// The port is free to take the streams
RunCode checkIdle(Target &t, bool replaceStreams, RunResult &result)
{
    const RunCode exit =
        readPortStats(*t.client, t.port.port_id().id(), &t.before, result);
    if (exit != RunCode::Ok)
        return exit;
    // Before the transmit, and also for a port that only receives: drone
    // does not let us clear its stream statistics. A borrowed lease is ours
    // because drone renewed its lease_id, whatever the owner text says
    if (t.before.state().has_lease_owner()
            && !t.client->borrows(t.port.port_id().id()))
        return fail(result, RunCode::Refused, "port_leased",
                    QStringLiteral("the port is leased by \"%1\"").arg(
                        QString::fromStdString(t.before.state().lease_owner())
                            .left(200)));
    if (t.before.state().is_transmit_on()) {
        t.client->keepLease(t.port.port_id().id()); // drone's expiry stops it
        return fail(result, RunCode::Refused, "port_busy",
                    "the port is transmitting");
    }
    if (t.receive || t.astf) // its streams stay
        return RunCode::Ok;
    QString error;
    if (!t.client->call(&OstProto::OstService::Stub::getStreamIdList,
                        t.port.port_id(), &t.old, &error))
        return droneFailure(*t.client, result, error);
    if (t.old.stream_id_size() && !replaceStreams)
        return fail(result, RunCode::Refused, "port_has_streams",
                    "the port has streams");
    return RunCode::Ok;
}

// Replaces the streams of the port and builds them
RunCode setUp(Target &t, RunResult &result)
{
    using Stub = OstProto::OstService::Stub;
    if (t.astf) // nothing of the port is changed
        return RunCode::Ok;
    DroneClient &client = *t.client;
    RunCode exit = RunCode::Ok;
    const bool newMode = t.mode != t.port.transmit_mode();
    const bool turnOn = t.streamStats && !t.port.is_tracking_stream_stats();
    const bool newExact = t.exactRates != t.port.exact_interleaved_rates();
    if (newMode || newExact || turnOn) {
        OstProto::PortConfigList config;
        OstProto::Port *port = config.add_port();
        *port->mutable_port_id() = t.port.port_id();
        if (newMode)
            port->set_transmit_mode(t.mode);
        if (newExact)
            port->set_exact_interleaved_rates(t.exactRates);
        if (turnOn)
            port->set_is_tracking_stream_stats(true);
        exit = ackCall(client, &Stub::modifyPort, config, result);
        if (exit != RunCode::Ok)
            return exit;
    }
    if (turnOn) { // drone answers the same if they did not start
        OstProto::PortConfigList now;
        QString error;
        if (!client.call(&Stub::getPortConfig, portIdList(t), &now, &error))
            return droneFailure(client, result, error);
        if (now.port_size() != 1 || !now.port(0).is_tracking_stream_stats())
            return fail(result, RunCode::Refused, "no_stream_stats",
                        "drone could not turn on the stream statistics of "
                        "the port");
    }
    if (t.receive)
        return exit;

    OstProto::StreamIdList added;
    *added.mutable_port_id() = t.port.port_id();
    *t.streams.mutable_port_id() = t.port.port_id();
    for (int i = 0; i < t.streams.stream_size(); i++) {
        OstProto::Stream *stream = t.streams.mutable_stream(i);
        stream->mutable_stream_id()->set_id(quint32(i + 1));
        stream->mutable_core()->set_ordinal(quint32(i));
        *added.add_stream_id() = stream->stream_id();
    }
    OstProto::BuildConfig build;
    *build.mutable_port_id() = t.port.port_id();

    if (t.old.stream_id_size())
        exit = ackCall(client, &Stub::deleteStream, t.old, result);
    if (exit == RunCode::Ok)
        exit = ackCall(client, &Stub::addStream, added, result);
    if (exit == RunCode::Ok)
        exit = ackCall(client, &Stub::modifyStream, t.streams, result,
                       DroneClient::kBuildTimeoutMs);
    if (exit == RunCode::Ok)
        exit = ackCall(client, &Stub::resolveDeviceNeighbors, portIdList(t),
                       result);
    if (exit == RunCode::Ok)
        exit = ackCall(client, &Stub::build, build, result,
                       DroneClient::kBuildTimeoutMs, "build_failed");
    return exit;
}

// Reads the counters of the ports again until they stop, from the reading in
// 'reading'; one wait serves them all
RunCode settlePortStats(QList<Target> &targets,
                        OstProto::PortStats Target::*reading,
                        RunResult &result,
                        int timeoutMs = DroneClient::kCallTimeoutMs)
{
    QList<bool> settled; // a port that only receives has nothing to wait for
    for (const Target &t : targets)
        settled << t.receive;
    for (int i = 0; i < kSettleTries && settled.contains(false); i++) {
        waitMs(kSettleMs);
        for (qsizetype j = 0; j < targets.size(); j++) {
            if (settled.at(j))
                continue;
            Target &t = targets[j];
            OstProto::PortStats &stats = t.*reading;
            const OstProto::PortStats last = stats;
            const RunCode exit = readPortStats(
                *t.client, t.port.port_id().id(), &stats, result, timeoutMs);
            if (exit != RunCode::Ok)
                return named(t, exit, result);
            settled[j] = stats.tx_pkts() == last.tx_pkts()
                && stats.tx_bytes() == last.tx_bytes()
                && stats.tx_attempts() == last.tx_attempts()
                && stats.tx_failures() == last.tx_failures();
        }
    }
    return RunCode::Ok;
}

// What drone counted of the sequence numbers of a stream; null if it has none
QJsonValue sequenceCounts(const OstProto::StreamStats &s)
{
    if (!s.has_rx_unique())
        return QJsonValue::Null;

    static const char *const kGapSizes[] = {"1", "2-3", "4-7", "8-15", "16+"};
    QJsonObject gaps;
    for (int i = 0; i < int(std::size(kGapSizes)); i++)
        gaps[kGapSizes[i]] = qint64(
            i < s.rx_gap_histogram_size() ? s.rx_gap_histogram(i) : 0);
    return QJsonObject{
        {"unique", qint64(s.rx_unique())},
        {"duplicates", qint64(s.rx_duplicates())},
        {"reordered", qint64(s.rx_reordered())},
        {"max_reorder_depth", qint64(s.rx_max_reorder_depth())},
        {"late", qint64(s.rx_late())},
        {"stale", qint64(s.rx_stale())},
        {"gaps", gaps}};
}

// The latency of the samples of a stream; null if there is none
QJsonValue latencyStats(const OstProto::StreamStats &s)
{
    if (!s.latency_samples())
        return QJsonValue::Null;

    // null: too few samples for it
    const auto orNull = [](bool has, quint64 ns) {
        return has ? QJsonValue(qint64(ns)) : QJsonValue(QJsonValue::Null);
    };
    QJsonValue ipdv(QJsonValue::Null);
    if (s.has_ipdv_min())
        ipdv = QJsonObject{
            {"min_ns", qint64(s.ipdv_min())},
            {"max_ns", qint64(s.ipdv_max())},
            {"p99_abs_ns", orNull(s.has_ipdv_p99_abs(), s.ipdv_p99_abs())}};
    return QJsonObject{
        {"samples", qint64(s.latency_samples())},
        {"min_ns", qint64(s.latency_min())},
        {"max_ns", qint64(s.latency_max())},
        {"stddev_ns", s.latency_stddev()},
        {"p50_ns", orNull(s.has_latency_p50(), s.latency_p50())},
        {"p95_ns", orNull(s.has_latency_p95(), s.latency_p95())},
        {"p99_ns", orNull(s.has_latency_p99(), s.latency_p99())},
        {"p999_ns", orNull(s.has_latency_p999(), s.latency_p999())},
        {"ipdv", ipdv},
        {"timestamp_source", QString::fromStdString(s.timestamp_source())}};
}

OstProto::StreamGuidList allStreams(const Target &t)
{
    OstProto::StreamGuidList guids; // no guid: all those of the port
    *guids.mutable_port_id_list() = portIdList(t);
    return guids;
}

// The guids of the signatures of the scenario, of every port: one that only
// receives counts those of the ports that send
QList<quint32> signatureGuids(const QList<Target> &targets)
{
    QList<quint32> guids;
    QSet<quint32> seen;
    for (const Target &t : targets) {
        for (const OstProto::Stream &stream : t.streams.stream()) {
            for (const OstProto::Protocol &protocol : stream.protocol()) {
                if (protocol.protocol_id().id()
                        != OstProto::Protocol::kSignFieldNumber)
                    continue;
                const quint32 guid = // 24 bits, as sign.cpp sends it
                    protocol.GetExtension(OstProto::sign).stream_guid()
                    & 0xFFFFFF;
                if (!seen.contains(guid))
                    guids.append(guid);
                seen.insert(guid);
            }
        }
    }
    return guids;
}

// The stream stats of the port, all of them or those of 'own'; of one that
// reports them, once what it has received of its streams stops growing (not the
// counters of the port: any traffic changes them)
RunCode readStreamStats(Target &t, const std::optional<QList<quint32>> &own,
                        OstProto::StreamStatsList *stats, RunResult &result)
{
    QList<OstProto::StreamGuidList> asks;
    if (!own)
        asks.append(allStreams(t));
    for (qsizetype i = 0; own && i < own->size(); i += kGuidsPerCall) {
        OstProto::StreamGuidList part = allStreams(t);
        for (quint32 guid : own->mid(i, kGuidsPerCall))
            part.add_stream_guid()->set_id(guid);
        asks.append(part);
    }
    if (asks.isEmpty()) // an empty list of guids would ask for all
        return RunCode::Ok;

    std::optional<std::pair<quint64, quint64>> last;
    for (int i = 0; i < kSettleTries; i++) {
        if (i)
            waitMs(kSettleMs);
        stats->Clear();
        for (const OstProto::StreamGuidList &ask : std::as_const(asks)) {
            OstProto::StreamStatsList part;
            QString error;
            if (!t.client->call(&OstProto::OstService::Stub::getStreamStats,
                                ask, &part, &error))
                return droneFailure(*t.client, result, error);
            if (!own) {
                stats->MergeFrom(part);
                continue;
            }
            // Only what was asked, and once: else drone says how much is kept
            QSet<quint32> wanted;
            for (const auto &guid : ask.stream_guid())
                wanted.insert(guid.id());
            for (OstProto::StreamStats &s : *part.mutable_stream_stats())
                if (s.port_id().id() == t.port.port_id().id()
                        && wanted.remove(s.stream_guid().id()))
                    stats->add_stream_stats()->Swap(&s);
        }
        if (!t.streamStats)
            break;
        std::pair<quint64, quint64> received{0, 0};
        for (const OstProto::StreamStats &s : stats->stream_stats()) {
            received.first += s.rx_pkts();
            received.second += s.rx_bytes();
        }
        if (last == received)
            break;
        last = received;
    }
    return RunCode::Ok;
}

// What was asked of the port and what it did; null without the duration of
// drone (1.3.0, or a port that did not stop)
QJsonValue rateReport(const Target &t)
{
    const OstProto::PortStats &stats = t.stats;
    const OstProto::PortStats &before = t.before;
    const double seconds = stats.tx_duration();
    if (!(seconds > 0))
        return QJsonValue::Null;

    const quint64 sent = (stats.tx_attempts() - before.tx_attempts())
        - (stats.tx_failures() - before.tx_failures());
    const double achieved = double(sent) / seconds;
    const std::optional<double> target = targetPps(t.streams, t.mode);
    QJsonValue deviation(QJsonValue::Null);
    if (target && sent >= 100) // under that, one packet is over 1 %
        deviation = 100 * (achieved - *target) / *target;

    const RateLayers layers = rateLayers(stats.tx_pkts() - before.tx_pkts(),
                                         stats.tx_bytes() - before.tx_bytes(),
                                         l2HeaderBytes(t.streams));
    const auto bps = [seconds](quint64 bytes) {
        return 8 * double(bytes) / seconds;
    };

    QJsonValue windows(QJsonValue::Null);
    if (stats.tx_windows())
        windows = QJsonObject{
            {"count", qint64(stats.tx_windows())},
            {"min_pps", stats.tx_window_pps_min()},
            {"max_pps", stats.tx_window_pps_max()}};

    return QJsonObject{
        {"target_pps", target ? QJsonValue(*target) : QJsonValue::Null},
        {"achieved_pps", achieved},
        {"deviation_percent", deviation},
        {"achieved_bps", QJsonObject{
            {"l1", bps(layers.l1)},
            {"l2", bps(layers.l2)},
            {"l3", layers.l3 ? QJsonValue(bps(*layers.l3))
                             : QJsonValue::Null}}},
        {"windows", windows}};
}

// The connections of a port with ASTF; null if drone does not say, and of a
// port that was not started: drone keeps those of its last start
QJsonValue astfCounts(const Target &t, const OstProto::PortStats &stats)
{
    if (!t.started || !stats.has_astf())
        return QJsonValue::Null;
    const OstProto::AstfStats &astf = stats.astf();
    return QJsonObject{
        {"attempted", qint64(astf.attempted())},
        {"established", qint64(astf.established())},
        {"closed", qint64(astf.closed())},
        {"errors", qint64(astf.errors())},
        {"notes", QString::fromStdString(astf.notes())}};
}

// The run ends well whatever the connections did: a script must not take it
// for good
void warnOfConnections(const Target &t, RunResult &result)
{
    if (!t.started)
        return;
    const OstProto::AstfStats &astf = t.stats.astf();
    QString wrong;
    if (!astf.established()) { // 0 also when drone does not say
        wrong = "no TCP connection was established";
    } else if (astf.errors() || !astf.notes().empty()) {
        // notes says what went wrong, also when TRex counts no error
        wrong = "problems in the TCP connections";
        if (!astf.notes().empty())
            wrong += ": " + QString::fromStdString(astf.notes());
    }
    if (!wrong.isEmpty())
        addWarning(result.report,
                   t.agent + QStringLiteral(" port %1: %2")
                                 .arg(QString::number(t.port.port_id().id()),
                                      wrong));
}

// The same with the frames that the network card, or its driver, did not take
void warnOfFailedSends(const Target &t, RunResult &result)
{
    const quint64 failed = t.stats.tx_failures() - t.before.tx_failures();
    if (!t.stats.has_tx_failures() || !failed)
        return;
    addWarning(result.report,
               (t.agent.isEmpty() ? QString() : t.agent + ' ')
                   + QStringLiteral("port %1: %2 of %3 frames could not be sent")
                         .arg(t.port.port_id().id())
                         .arg(failed)
                         .arg(t.stats.tx_attempts() - t.before.tx_attempts()));
}

// What a port that has stopped sent, or what one that only receives got
RunCode portResult(Target &t, const std::optional<QList<quint32>> &own,
                   QJsonObject *entry, RunResult &result)
{
    OstProto::StreamStatsList streamStats;
    RunCode exit = RunCode::Ok;
    if (!t.astf) // no stream of such a port was sent
        exit = readStreamStats(t, own, &streamStats, result);
    if (exit == RunCode::Ok && t.receive)
        exit = readPortStats(*t.client, t.port.port_id().id(), &t.stats,
                             result);
    if (exit != RunCode::Ok)
        return named(t, exit, result);

    QJsonArray perStream;
    double measured = 0; // by drone, when it keeps stream stats
    for (const OstProto::StreamStats &s : streamStats.stream_stats()) {
        measured = qMax(measured, s.tx_duration());
        perStream.append(QJsonObject{
            {"guid", qint64(s.stream_guid().id())},
            {"tx_pkts", qint64(s.tx_pkts())},
            {"tx_bytes", qint64(s.tx_bytes())},
            {"rx_pkts", qint64(s.rx_pkts())},
            {"rx_bytes", qint64(s.rx_bytes())},
            {"tx_duration", s.tx_duration()},
            {"latency", qint64(s.latency())},
            {"jitter", qint64(s.jitter())},
            {"sequence", sequenceCounts(s)},
            {"latency_stats", latencyStats(s)}});
    }

    const OstProto::PortStats &stats = t.stats;
    const OstProto::PortStats &before = t.before;
    QJsonObject &r = *entry;
    if (!t.agent.isEmpty())
        r["agent"] = t.agent;
    r["port"] = QJsonObject{
        {"id", qint64(t.port.port_id().id())},
        {"name", QString::fromStdString(t.port.name())}};
    if (!t.agent.isEmpty())
        r["role"] = t.receive ? "receive" : "transmit";
    if (t.astf) { // no packet of it is counted
        r["tx_seconds"] = stats.tx_duration() > 0 ? stats.tx_duration()
                                                  : t.seconds;
        r["astf"] = astfCounts(t, stats);
        warnOfConnections(t, result);
        return RunCode::Ok;
    }
    r["stream_stats"] = perStream;
    if (t.receive) {
        r["rx_pkts"] = qint64(stats.rx_pkts() - before.rx_pkts());
        r["rx_bytes"] = qint64(stats.rx_bytes() - before.rx_bytes());
        return RunCode::Ok;
    }
    OstProto::Port sent = t.port;
    sent.set_transmit_mode(t.mode);
    r["transmit_mode"] = transmitMode(sent);
    r["streams"] = t.streams.stream_size();
    r["tx_pkts"] = qint64(stats.tx_pkts() - before.tx_pkts());
    r["tx_bytes"] = qint64(stats.tx_bytes() - before.tx_bytes());
    // null: a 1.3.0 drone does not count them, which is not zero failures
    r["tx_attempts"] = stats.has_tx_attempts()
        ? QJsonValue(qint64(stats.tx_attempts() - before.tx_attempts()))
        : QJsonValue(QJsonValue::Null);
    r["tx_failures"] = stats.has_tx_failures()
        ? QJsonValue(qint64(stats.tx_failures() - before.tx_failures()))
        : QJsonValue(QJsonValue::Null);
    warnOfFailedSends(t, result);
    r["tx_seconds"] = stats.tx_duration() > 0 ? stats.tx_duration()
        : measured > 0 ? measured : t.seconds;
    r["rate"] = rateReport(t);
    return RunCode::Ok;
}

// A failure of the drone of 't', not of one of its ports
RunCode droneNamed(const Target &t, RunCode exit, RunResult &result)
{
    Target drone;
    drone.agent = t.agent;
    return named(drone, exit, result);
}

// One lease per drone, of the ports that send through it and have none
RunCode acquireLeases(const QList<Target> &targets, const QString &owner,
                      RunResult &result)
{
    for (const Target &t : targets) {
        DroneClient &client = *t.client;
        if (t.receive || client.hasLease(t.port.port_id().id())
                || !client.grantedFeature(kRpcFeatureLeases))
            continue;
        OstProto::PortIdList ports;
        for (const Target &other : targets)
            if (other.client == t.client && !other.receive
                    && !client.hasLease(other.port.port_id().id()))
                *ports.add_port_id() = other.port.port_id();
        QString error;
        if (!client.acquireLease(ports, owner, &error))
            return droneNamed(t, droneFailure(client, result, error), result);
    }
    return RunCode::Ok;
}

// The drones of a run, by agent (empty with --streams)
using Drones = QList<std::pair<QString, DroneClient *>>;

// The last check of a run: a lease that ended before it is released or given
// back means drone stopped the ports, so there are no results
void releaseLeases(const Drones &drones, const RunOptions &options,
                   RunCode exit, QList<QJsonObject> *results,
                   RunResult &result)
{
    for (const auto &[agent, client] : drones) {
        if (!client->holdsLease())
            continue;
        QString error;
        QList<std::pair<quint32, QDeadlineTimer>> back;
        const bool released =
            client->releaseLease(options.callTimeoutMs, &error, &back);
        for (const auto &[portId, expires] : std::as_const(back))
            result.returned.append({agent, portId, expires});
        if (released || (exit != RunCode::Ok && exit != RunCode::Timeout
                         && exit != RunCode::Cancelled))
            continue;
        if (client->errorCode() == "lease_expired") {
            results->clear();
            Target drone;
            drone.agent = agent;
            exit = droneNamed(drone, droneFailure(*client, result, error),
                              result);
        } else {
            addWarning(result.report, "the lease was not released: " + error);
        }
    }
}

bool isOn(const Target &t)
{
    return t.stats.state().is_transmit_on();
}

// One renewal of the leases and one stopTransmit for the ports of each drone,
// those of its external engines in a call of their own after all the others:
// their stop waits for the process, so it always has the time of a call. A
// leased port is stopped only once drone confirms its lease: it may be somebody
// else's by now.
// A drone that left a call unanswered is not waited for again: its lease is
// left to expire. Without one (1.3.0) nothing else would stop it: it is asked
// once more, the last. A failure of one does not keep the others from being asked
RunCode stopPorts(const QList<Target *> &ports, const RunOptions &options,
                  int timeoutMs, RunResult &result)
{
    if (std::any_of(ports.cbegin(), ports.cend(), [](const Target *t) {
            return !t->stopAsked && isOn(*t);
        }))
        tell(options, RunPhase::Stopping);

    const auto isMute = [](const DroneClient *client) {
        return client->errorCode() == "connection_lost";
    };
    QSet<const DroneClient *> muteBefore;
    for (const Target *t : ports)
        if (isMute(t->client))
            muteBefore.insert(t->client);
    enum Turn { Pcap, External, Mute };
    const auto turnOf = [&](const Target *t) {
        return muteBefore.contains(t->client) ? Mute
             : t->externalEngine ? External : Pcap;
    };

    RunCode exit = RunCode::Ok;
    for (const Turn turn : {Pcap, External, Mute}) {
        QList<DroneClient *> done;
        for (Target *t : ports) {
            if (turnOf(t) != turn || done.contains(t->client))
                continue;
            DroneClient &client = *t->client;
            done.append(&client);
            if (isMute(&client) && (turn != Mute || client.holdsLease())) {
                client.keepLease();
                continue;
            }
            OstProto::PortIdList ids;
            for (Target *other : ports) {
                if (other->client != &client || turnOf(other) != turn)
                    continue;
                *ids.add_port_id() = other->port.port_id();
                other->stopAsked = true;
            }
            RunResult failed;
            QString error;
            QSet<quint32> refused;
            RunCode stopped = RunCode::Ok;
            if (client.holdsLease()
                    && !client.renewLease(timeoutMs, &error, &refused))
                stopped = droneFailure(client, failed, error);
            OstProto::PortIdList confirmed;
            if (stopped == RunCode::Ok || !isMute(&client))
                for (const OstProto::PortId &id : ids.port_id())
                    if (!refused.contains(id.id()))
                        *confirmed.add_port_id() = id;
            RunCode sent = RunCode::Ok;
            if (confirmed.port_id_size()) {
                RunResult refusal;
                sent = ackCall(client,
                               &OstProto::OstService::Stub::stopTransmit,
                               confirmed, refusal, turn == External
                                   ? DroneClient::kCallTimeoutMs : timeoutMs);
                if (sent != RunCode::Ok && stopped == RunCode::Ok) {
                    stopped = sent;
                    failed = refusal;
                }
            }
            if (stopped == RunCode::Ok)
                continue;
            // What was not stopped is left to the expiry of its lease
            if (isMute(&client)) {
                client.keepLease();
            } else {
                for (quint32 port : std::as_const(refused))
                    client.keepLease(port);
                if (sent != RunCode::Ok)
                    for (const OstProto::PortId &id : confirmed.port_id())
                        client.keepLease(id.id());
            }
            if (exit != RunCode::Ok) // the first failure is the one told
                continue;
            exit = ids.port_id_size() == 1 ? named(*t, stopped, failed)
                                           : droneNamed(*t, stopped, failed);
            result.code = failed.code;
            result.error = failed.error;
        }
    }
    return exit;
}

// What each port sent and got since the start, to options.progress. What only
// receives is read apart: in t.stats, the is_transmit_on of somebody else would
// make transmit() wait for that port and stop it
RunCode reportProgress(const QList<Target> &targets,
                       const RunOptions &options, RunResult &result)
{
    QJsonArray ports;
    for (const Target &t : targets) {
        OstProto::PortStats received;
        if (t.receive) {
            if (cancelAsked(options)) // transmit() sees it
                return RunCode::Ok;
            const RunCode exit = readPortStats(
                *t.client, t.port.port_id().id(), &received, result,
                options.callTimeoutMs);
            if (exit != RunCode::Ok)
                return named(t, exit, result);
        }
        const OstProto::PortStats &now = t.receive ? received : t.stats;
        QJsonObject entry{
            {"port", QJsonObject{
                {"id", qint64(t.port.port_id().id())},
                {"name", QString::fromStdString(t.port.name())}}},
            {"transmitting", now.state().is_transmit_on()},
            {"tx_pkts", qint64(now.tx_pkts() - t.before.tx_pkts())},
            {"tx_bytes", qint64(now.tx_bytes() - t.before.tx_bytes())},
            {"rx_pkts", qint64(now.rx_pkts() - t.before.rx_pkts())},
            {"rx_bytes", qint64(now.rx_bytes() - t.before.rx_bytes())}};
        if (!t.agent.isEmpty())
            entry["agent"] = t.agent;
        if (t.astf)
            entry["astf"] = astfCounts(t, now);
        ports.append(entry);
    }
    options.progress(QJsonObject{{"ports", ports}});
    return RunCode::Ok;
}

// Starts the ports, which are set up, and waits until they stop, the timeout
// passes or the run is cancelled; *results gets one object per port
RunCode transmit(QList<Target> &targets, const RunOptions &options,
                 QList<QJsonObject> *results, RunResult &result)
{
    using Stub = OstProto::OstService::Stub;
    const int waitFor = options.callTimeoutMs;
    // The transmission before may have just ended
    RunCode exit = settlePortStats(targets, &Target::before, result, waitFor);
    if (exit != RunCode::Ok)
        return exit;
    // What only receives counts from here
    for (Target &t : targets) {
        if (!t.receive)
            continue;
        exit = readPortStats(*t.client, t.port.port_id().id(), &t.before,
                             result, waitFor);
        if (exit == RunCode::Ok)
            exit = ackCall(*t.client, &Stub::clearStreamStats, allStreams(t),
                           result);
        if (exit != RunCode::Ok)
            return named(t, exit, result);
    }
    exit = askCancel(options, result); // the settle above takes a while
    if (exit != RunCode::Ok)
        return exit;
    const auto anyOn = [&] {
        return std::any_of(targets.cbegin(), targets.cend(), isOn);
    };
    tell(options, RunPhase::Running);
    bool cancelled = false;
    for (Target &t : targets) {
        if (t.receive)
            continue;
        if (anyOn() && cancelAsked(options)) { // between one start and the next
            cancelled = true;
            break;
        }
        // Before the call: a refusal may come with the port already sending
        t.started = true;
        t.stats.mutable_state()->set_is_transmit_on(true); // until read
        if (t.astf) {
            OstProto::AstfRequest request;
            *request.mutable_port_id() = t.port.port_id();
            *request.mutable_profile() = *t.astf;
            exit = ackCall(*t.client, &Stub::startAstf, request, result,
                           waitFor);
        } else {
            exit = ackCall(*t.client, &Stub::startTransmit, portIdList(t),
                           result, waitFor);
        }
        if (exit != RunCode::Ok)
            return named(t, exit, result);
    }

    QElapsedTimer clock;
    clock.start();
    const auto poll = [&](bool cancellable) {
        waitMs(kPollMs);
        // Of every drone: a lease lasts until the results are read
        for (const Target &t : targets)
            if (t.client->leaseLost())
                return droneNamed(t, fail(result, RunCode::Refused,
                    "lease_expired",
                    "the lease expired or was taken away"), result);
        bool readOne = false;
        for (Target &t : targets) {
            if (!isOn(t))
                continue;
            // A round over many ports of a slow drone is long
            if (cancellable && readOne && cancelAsked(options)) {
                cancelled = true;
                break;
            }
            readOne = true;
            const RunCode read = readPortStats(
                *t.client, t.port.port_id().id(), &t.stats, result, waitFor);
            if (read != RunCode::Ok)
                return named(t, read, result);
            // an external engine that broke, or drone's limit of time
            if (!isOn(t) && t.stats.has_tx_error())
                return named(t, fail(result, RunCode::Refused,
                    t.externalEngine ? "engine_failed" : "transmit_stopped",
                    QString::fromStdString(t.stats.tx_error())), result);
            if (!isOn(t) && t.seconds == 0)
                t.seconds = clock.elapsed() / 1000.0;
        }
        return RunCode::Ok;
    };
    QElapsedTimer reported; // the last progress
    while (!cancelled) {
        exit = poll(true);
        if (exit != RunCode::Ok)
            return exit;
        if (!cancelled && options.progress
                && (!reported.isValid() || reported.hasExpired(kProgressMs))) {
            reported.start();
            exit = reportProgress(targets, options, result);
            if (exit != RunCode::Ok)
                return exit;
        }
        // One that has ended by itself is not cancelled
        cancelled = cancelled || (anyOn() && cancelAsked(options));
        if (!anyOn() || clock.elapsed() >= options.timeoutMs)
            break;
    }

    const bool timedOut = !cancelled && anyOn();
    QList<Target *> on;
    for (Target &t : targets)
        if (isOn(t))
            on.append(&t);
    const double stoppedAt = clock.elapsed() / 1000.0;
    exit = stopPorts(on, options, waitFor, result);
    if (exit != RunCode::Ok)
        return exit;
    for (Target *t : std::as_const(on))
        t->seconds = stoppedAt;
    clock.restart();
    while (anyOn() && clock.elapsed() < kMaxStopMs) {
        exit = poll(false);
        if (exit != RunCode::Ok)
            return exit;
    }

    exit = settlePortStats(targets, &Target::stats, result);
    if (exit != RunCode::Ok)
        return exit;
    std::optional<QList<quint32>> own;
    if (options.ownStreamsOnly)
        own = signatureGuids(targets);
    for (Target &t : targets) {
        if (!t.started) // the duration drone has is that of another transmit
            t.stats.clear_tx_duration();
        QJsonObject entry;
        exit = portResult(t, own, &entry, result);
        if (exit != RunCode::Ok)
            return exit;
        results->append(entry);
    }
    if (timedOut || cancelled) {
        QString message = cancelled ? QString(kCancelledText)
            : QStringLiteral("the transmission did not end in %1 s")
                  .arg(options.timeoutMs / 1000);
        if (anyOn())
            message += " and drone has not stopped it";
        // Released, those ports would go on sending with no owner
        for (const Target &t : targets)
            if (isOn(t))
                t.client->keepLease(t.port.port_id().id());
        return fail(result,
                    cancelled ? RunCode::Cancelled : RunCode::Timeout,
                    cancelled ? "cancelled" : "timeout", message);
    }
    return RunCode::Ok;
}

// A failed run of several ports does not leave the others sending
void stopStarted(QList<Target> &targets, const RunOptions &options)
{
    QList<Target *> started;
    for (Target &t : targets)
        if (t.started)
            started.append(&t);
    RunResult ignored; // the failure that counts is in the result
    // Not the time of a call: a drone that hangs delays the other stops
    stopPorts(started, options, qMin(options.callTimeoutMs, kMaxStopMs),
              ignored);
}

// The agents of a scenario, one connection each
using Agents = std::map<QString, DroneClient>;

// What the engine of the port can do: that of 1.3.0 if drone does not say
RunCode portEngine(Target &t, EngineCapabilities *engine, RunResult &result)
{
    *engine = legacyCapabilities();
    if (!t.client->grantedFeature(kRpcFeatureCapabilities))
        return RunCode::Ok;
    OstProto::PortCapabilitiesList capabilities;
    QString error;
    if (!t.client->call(&OstProto::OstService::Stub::getCapabilities,
                        portIdList(t), &capabilities, &error))
        return droneFailure(*t.client, result, error);
    const quint32 portId = t.port.port_id().id();
    QString warning;
    *engine = portCapabilities(capabilities, portId, &warning);
    t.externalEngine = engine->engineId != "pcap";
    if (!warning.isEmpty())
        addWarning(result.report,
                   (t.agent.isEmpty() ? QString() : t.agent + ' ')
                       + QStringLiteral("port %1: %2")
                             .arg(portId).arg(warning));
    return RunCode::Ok;
}

// A stream with what the engine does not have is not sent at all. Lengths out
// of range are not looked at: they are sent cut, with a warning
RunCode checkFeatures(Target &t, RunResult &result)
{
    EngineCapabilities engine;
    const RunCode exit = portEngine(t, &engine, result);
    if (exit != RunCode::Ok)
        return exit;
    const QList<ValidationIssue> issues = refusedStreams(engine, t.streams);
    if (issues.isEmpty())
        return RunCode::Ok;
    return invalidDocument(result, issues, "invalid_streams",
                           "the port cannot send the streams: see issues");
}

// The mean of the bytes on the wire of the frames of a stream, each of 64 at
// least (AbstractPort::wireBytes()). Its lengths start over after 'sent' of them:
// if the first ones are longer than all of them together, it is their mean.
// Under 2% it does not count, as that of 10 frames of an imix, the usual number.
// If they take more than a second to start over, the stream can go on with the
// longest for as long: those of a range in order count as the longest one, and
// those of a list as the second with the most bytes
double meanWireBytes(const OstProto::StreamCore &core, double sent,
                     double perSecond)
{
    const auto larger = [](double all, double first) {
        return first > 1.02 * all ? first : all;
    };
    // Of a frame of each length from 'from' to 'to'
    const auto total = [](double from, double to) {
        const double few = qBound(0.0, 64 - from, to - from + 1);
        return 64 * few + (to - from + 1 - few) * (from + few + to) / 2;
    };
    double mean = 64;
    switch (core.len_mode()) {
    case OstProto::StreamCore::e_fl_fixed:
        mean = qMax<double>(core.frame_len(), 64);
        break;
    case OstProto::StreamCore::e_fl_imix:
    case OstProto::StreamCore::e_fl_list: {
        const QList<quint16> lengths = StreamBase::lengthSequence(core);
        if (lengths.isEmpty())  // as StreamBase::frameLen()
            break;
        const double rest = std::fmod(sent, lengths.size());
        double all = 0, first = 0;
        for (qsizetype i = 0; i < lengths.size(); i++) {
            const double bytes = qMax<double>(lengths.at(i), 64);
            all += bytes;
            if (i < rest)
                first += bytes;
        }
        mean = larger(all / lengths.size(),
                      ((sent - rest) / lengths.size() * all + first) / sent);
        // Two whole lists and the rest have every second there is in 'sent'
        const auto set =
            qsizetype(qMin(sent, 2.0 * lengths.size() + rest));
        const double second = std::ceil(qMax(perSecond, 1.0));
        if (second >= qMin(set, lengths.size()))
            break;
        double bytes = 0;
        for (qsizetype i = 0; i < set + qsizetype(second); i++) {
            const auto wire = [&](qsizetype frame) {
                return qMax<double>(lengths.at(frame % set % lengths.size()),
                                    64);
            };
            bytes += wire(i);
            if (i >= second)
                bytes -= wire(i - qsizetype(second));
            mean = qMax(mean, bytes / second); // less than it until i is there
        }
        break;
    }
    default: {
        const double min = core.frame_len_min();
        const double max = qMax<double>(min, core.frame_len_max());
        const double count = max - min + 1;
        const double all = total(min, max);
        mean = all / count;
        if (core.len_mode() != OstProto::StreamCore::e_fl_random
                && qMin(sent, count) > qMax(perSecond, 1.0)) {
            mean = qMax(max, 64.0);
        } else if (core.len_mode() == OstProto::StreamCore::e_fl_dec) {
            const double rest = std::fmod(sent, count);
            mean = larger(mean, ((sent - rest) / count * all
                                 + total(max - rest + 1, max)) / sent);
        } else if (core.len_mode() == OstProto::StreamCore::e_fl_random
                   && core.has_random_seed()) {
            // As StreamBase::frameLen(). drone repeats a set of 'count' of them
            // or more: the longest of those it can take, because the seed can
            // be looked for. With more frames, no seed is far from the mean
            const int last = int(qMin<double>(sent, kFewFrames));
            double first = 0, longest = 0;
            for (int i = 1; i <= last; i++) {
                first += qMax(min + double(streamRandom(core.random_seed(), 0,
                                                        quint64(i - 1))
                                           % quint64(count)), 64.0);
                if (i >= count || i == last)
                    longest = qMax(longest, first / i);
            }
            mean = larger(mean, longest);
        }
    }
    }
    return mean + Packet::kEthOverhead;
}

// Bits per second on the wire, preamble and gap included: of each stream of a
// sequential port, and of their sum on an interleaved one, as drone sends them.
// Of bursts, which go at top speed, the mean, and one holds a second at the
// limit at most, as if all its frames were the longest: a longer one, now and
// then, could go on until the end of the run. The streams of an interleaved port
// start each turn together, so there a packet counts as a burst of one
void checkRate(const OstProto::StreamConfigList &streams, bool interleaved,
               bool exactRates, double maxBitsPerSec, const QString &at,
               QList<ValidationIssue> *issues)
{
    // A rate that comes to the limit through a percentage is not over it
    const double limit = maxBitsPerSec * (1 + 1e-9);
    const QString over = QStringLiteral("more than %1 Mbit/s on the wire")
                             .arg(maxBitsPerSec / 1e6);
    const QString longBurst =
        QStringLiteral("a burst of more than one second at %1 Mbit/s")
            .arg(maxBitsPerSec / 1e6);
    const auto add = [issues](const QString &field, const QString &reason,
                              const QString &recommendation) {
        issues->append({"rate_over_limit", field, reason, recommendation});
    };
    QList<InterleavedRate> rates;   // of the enabled ones, as drone does
    for (const OstProto::Stream &stream : streams.stream()) {
        const OstProto::StreamControl &control = stream.control();
        if (!stream.core().is_enabled())
            continue;
        if (control.unit() == OstProto::StreamControl::e_su_bursts)
            rates.append({true, control.bursts_per_sec(),
                          control.packets_per_burst()});
        else
            rates.append({false, control.packets_per_sec(), 1});
    }
    // An interleaved port repeats a turn, which can hold more than the rates ask
    const InterleavedPlan plan =
        interleaved ? interleavedPlan(rates, exactRates) : InterleavedPlan();
    double sum = 0, together = 0;
    qsizetype next = 0;
    for (int i = 0; i < streams.stream_size(); i++) {
        const OstProto::Stream &stream = streams.stream(i);
        if (!stream.core().is_enabled())
            continue;
        const QString field = at + QStringLiteral("streams[%1]").arg(i);
        const OstProto::StreamControl &control = stream.control();
        const qsizetype n = next++;
        const bool bursts = rates.at(n).bursts;
        const double perBurst = double(rates.at(n).burstSize);
        double rate = rates.at(n).rate;
        if (!(perBurst * rate > 0)) {
            add(field, "the stream is sent at top speed",
                "give the stream a lower rate");
            continue;
        }
        double times = bursts ? control.num_bursts() : control.num_packets();
        bool twice = false; // its last burst, and the first of the next turn
        if (interleaved) {
            const InterleavedStream &s = plan.streams.at(n);
            const quint64 step = qMax<quint64>(plan.minGap, 1);
            const quint64 turn = bursts
                ? interleavedTurnBursts(s.ibg1, s.ibg2, s.nb1, step,
                                        plan.durationNs)
                : interleavedTurnBursts(s.ipg1, s.ipg2, s.np1, step,
                                        plan.durationNs);
            times = double(turn);
            rate = qMax(rate, times * 1e9 / double(plan.durationNs));
            twice = turn * (bursts ? s.ibg2 : s.ipg2) > plan.durationNs;
        }
        const double bits = 8 * perBurst
            * meanWireBytes(stream.core(), qMax(perBurst * times, 1.0),
                            perBurst * rate);
        const double burst = 8 * perBurst
            * (qMax<int>(StreamBase::largestFrameLen(stream.core()), 64)
               + Packet::kEthOverhead);
        if (interleaved) {
            sum += bits * rate;
            together += twice ? 2 * burst : burst;
        } else if (bits * rate > limit) {
            add(field, over, "give the stream a lower rate");
        } else if (bursts && burst > limit) {
            add(field, longBurst, "use shorter bursts");
        }
    }
    if (sum > limit)
        add(at.chopped(1), over, "lower the rates of its streams");
    else if (together > limit)
        add(at.chopped(1), longBurst,
            "use shorter bursts, or fewer streams: they go out together");
}

// What the port of the scenario takes of the port of drone: the streams to send
// go to t.streams, what does not fit to *issues
RunCode fitTarget(Target &t, const ScenarioPort &wanted, qsizetype index,
                  std::optional<quint64> seed, double maxBitsPerSec,
                  QList<ValidationIssue> *issues, RunResult &result)
{
    EngineCapabilities engine;
    const RunCode exit = portEngine(t, &engine, result);
    if (exit != RunCode::Ok)
        return exit;

    PortFit fit = checkFit(wanted, index, seed, t.port.speed(), engine,
                           maxBitsPerSec);
    if (!t.receive && !t.astf) { // else it keeps its mode
        t.mode = wanted.mode;
        t.exactRates = fit.exactRates.value_or(t.exactRates);
        t.streams = std::move(fit.streams);
    }
    issues->append(fit.issues.mid(0, kMaxValidationIssues - issues->size()));
    return RunCode::Ok;
}

RunCode connectAgent(DroneClient &client, const QString &agent,
                     const DroneAuth &auth, RunResult &result,
                     quint32 maxMessageBytes)
{
    DroneAddress address; // checked when the scenario was read
    parseAgentAddress(agent, &address.host, &address.port);
    return connectDrone(client, address, auth, result, maxMessageBytes);
}

// The leases lent to the run, renewed before anything else is asked: the ports
// are checked drone by drone, and a slow one would let the next one's expire
RunCode adoptLeases(const Scenario &scenario,
                    const QHash<QString, DroneAuth> &auths,
                    const RunOptions &options, quint32 maxMessageBytes,
                    Agents &agents, RunResult &result)
{
    for (const BorrowedLease &lease : options.borrowed) {
        RunCode exit = askCancel(options, result);
        if (exit != RunCode::Ok)
            return exit;
        const bool inScenario = std::any_of(
            scenario.ports.cbegin(), scenario.ports.cend(),
            [&](const ScenarioPort &port) {
                return port.agent == lease.agent;
            });
        if (!inScenario || !auths.contains(lease.agent)) {
            fail(result, RunCode::Input, "unknown_agent",
                 "the agent is not known");
            result.error.details["agent"] = lease.agent.left(200);
            return RunCode::Input;
        }
        const auto [agent, added] = agents.try_emplace(lease.agent);
        Target t;
        t.agent = lease.agent;
        t.wanted = QString::number(lease.portId);
        t.client = &agent->second;
        if (added)
            exit = connectAgent(*t.client, t.agent, auths.value(t.agent),
                                result, maxMessageBytes);
        QString error;
        if (exit == RunCode::Ok
                && !t.client->grantedFeature(kRpcFeatureLeases))
            exit = fail(result, RunCode::Refused, "leases_unsupported",
                        "drone has no port leases");
        if (exit == RunCode::Ok) {
            result.borrowedAsked++;
            if (!t.client->adoptLease(lease.id, lease.portId, lease.ttlSec,
                                      options.callTimeoutMs, &error))
                exit = droneFailure(*t.client, result, error);
        }
        if (exit != RunCode::Ok)
            return named(t, exit, result);
    }
    return RunCode::Ok;
}

// Connects to the agents and checks every port; nothing is changed. A run also
// needs the ports to be free
RunCode checkScenario(const Scenario &scenario,
                      const QHash<QString, DroneAuth> &auths, bool forRun,
                      const RunOptions &options, quint32 maxMessageBytes,
                      Agents &agents, QList<Target> *targets, RunResult &result)
{
    // Every agent before the first connection: a default DroneAuth would
    // connect to whatever address the document names
    for (const ScenarioPort &port : scenario.ports) {
        if (!auths.contains(port.agent)) {
            fail(result, RunCode::Input, "unknown_agent",
                 "the agent is not known");
            result.error.details["agent"] = port.agent.left(200);
            return RunCode::Input;
        }
    }

    QList<ValidationIssue> issues;
    for (qsizetype p = 0; p < scenario.ports.size(); p++) {
        const ScenarioPort &wanted = scenario.ports.at(p);
        Target t;
        t.agent = wanted.agent;
        const auto [agent, added] = agents.try_emplace(wanted.agent);
        t.client = &agent->second;
        RunCode exit = RunCode::Ok;
        if (added) {
            exit = connectAgent(*t.client, wanted.agent,
                                auths.value(wanted.agent), result,
                                maxMessageBytes);
            if (exit != RunCode::Ok)
                return named(t, exit, result);
        }
        t.wanted = wanted.port;
        t.streamStats = wanted.streamStats;
        t.receive = wanted.receiveOnly();
        t.astf = wanted.astf;
        exit = findPort(t, result);
        if (exit == RunCode::Ok && forRun)
            exit = checkIdle(t, options.replaceStreams, result);
        if (exit == RunCode::Ok)
            exit = fitTarget(t, wanted, p, scenario.seed,
                             options.maxBitsPerSec, &issues, result);
        if (exit != RunCode::Ok)
            return named(t, exit, result);

        // Also when one entry has its id and the other its name
        const bool twice = std::any_of(
            targets->cbegin(), targets->cend(), [&](const Target &other) {
                return other.client == t.client
                    && other.port.port_id().id() == t.port.port_id().id();
            });
        if (twice && issues.size() < kMaxValidationIssues)
            issues.append({"duplicate_port",
                           QStringLiteral("ports[%1].port").arg(p),
                           "the port is in the document twice",
                           "join its streams"});
        targets->append(std::move(t));
    }
    return issues.isEmpty() ? RunCode::Ok : invalidScenario(result, issues);
}

// With options.requireLease, asked of every drone before one of them is changed
RunCode requireLeases(const QList<Target> &targets, const RunOptions &options,
                      RunResult &result)
{
    for (const Target &t : targets)
        if (options.requireLease
                && !t.client->grantedFeature(kRpcFeatureLeases))
            return droneNamed(t, fail(result, RunCode::Refused,
                "leases_unsupported",
                "drone has no port leases: nothing would stop the traffic if "
                "this side died"), result);
    return RunCode::Ok;
}

} // namespace

PortFit checkFit(const ScenarioPort &wanted, qsizetype index,
                 std::optional<quint64> seed, double speedMbps,
                 const EngineCapabilities &engine, double maxBitsPerSec)
{
    PortFit fit;
    if (wanted.receiveOnly()) // nothing to send
        return fit;

    const QString at = QStringLiteral("ports[%1].").arg(index);
    if (wanted.astf) { // nothing else of the port is looked at
        if (!engine.statefulTcp)
            fit.issues.append(
                {"unsupported_feature", at + "astf",
                 "the engine of the port has no TCP connections",
                 "use a port of TRex"});
        // TCP decides what goes out: no limit can be checked before
        if (maxBitsPerSec > 0)
            fit.issues.append(
                {"rate_unknown", at + "astf",
                 "what TCP will send is not known, and the rate is limited",
                 "an admin can start it with override_limits"});
        return fit;
    }
    QList<ValidationIssue> found;
    // The same stream_id on two ports must not send the same frames
    std::optional<quint64> portSeed;
    if (seed)
        portSeed = streamSeed(*seed, quint32(index));
    fit.streams = scenarioStreams(wanted, speedMbps, &found, portSeed);
    for (ValidationIssue &issue : found)
        issue.field.prepend(at);
    OstProto::Port asked;
    asked.set_transmit_mode(wanted.mode);
    if (!engine.transmitModes.contains(transmitMode(asked)))
        found.append({"unsupported_feature", at + "transmit_mode",
                      "the engine of the port does not have the mode",
                      "use another transmit_mode"});
    const bool interleaved = wanted.mode == OstProto::kInterleavedTransmit;
    // A drone without it is not sent the field
    if (engine.features.contains(kExactRatesFeature)) {
        if (interleaved)
            fit.exactRates = wanted.exactRates;
    } else if (wanted.exactRates) {
        found.append({"unsupported_feature", at + "exact_rates",
                      "the engine of the port does not have exact rates",
                      "remove exact_rates"});
    }
    for (ValidationIssue issue : validateStreams(engine, fit.streams)) {
        // "stream[i].x" of the list is "streams[i].stream.x" of the document
        const qsizetype end = issue.field.indexOf(']');
        issue.field = at + "streams[" + issue.field.mid(7, end - 7)
            + "].stream." + issue.field.mid(end + 2);
        found.append(issue);
    }
    if (maxBitsPerSec > 0)
        checkRate(fit.streams, interleaved, fit.exactRates.value_or(false),
                  maxBitsPerSec, at, &found);
    fit.issues = found.mid(0, kMaxValidationIssues);
    return fit;
}

bool isWantedPort(quint32 id, const QString &name, const QString &wanted)
{
    bool isId = false;
    const uint wantedId = wanted.toUInt(&isId);
    return isId ? id == wantedId : name == wanted;
}

ScenarioRunner::ScenarioRunner(QHash<QString, DroneAuth> agents,
                               quint32 maxMessageBytes)
    : agents_(std::move(agents)), maxMessageBytes_(maxMessageBytes)
{
}

RunResult ScenarioRunner::check(const Scenario &scenario)
{
    RunResult result;
    Agents agents;
    QList<Target> targets;
    checkScenario(scenario, agents_, false, RunOptions(), maxMessageBytes_,
                  agents, &targets, result);
    return result;
}

RunResult ScenarioRunner::run(const Scenario &scenario,
                              const RunOptions &options)
{
    RunResult result;
    Agents agents;
    QList<Target> targets;
    tell(options, RunPhase::Validating);
    RunCode exit = adoptLeases(scenario, agents_, options, maxMessageBytes_,
                               agents, result);
    if (exit == RunCode::Ok)
        exit = checkScenario(scenario, agents_, true, options,
                             maxMessageBytes_, agents, &targets, result);
    if (exit == RunCode::Ok)
        exit = requireLeases(targets, options, result);
    if (exit == RunCode::Ok) {
        tell(options, RunPhase::Reserving);
        exit = acquireLeases(targets, options.leaseOwner, result);
    }
    if (exit == RunCode::Ok)
        tell(options, RunPhase::Preparing);
    for (Target &t : targets) {
        if (exit == RunCode::Ok)
            exit = askCancel(options, result);
        if (exit != RunCode::Ok)
            break;
        addWarning(result.report, frameCutWarning(t.streams.stream()));
        exit = named(t, setUp(t, result), result);
    }
    QList<QJsonObject> results;
    if (exit == RunCode::Ok) {
        exit = transmit(targets, options, &results, result);
        // After a timeout or a cancel, transmit() has stopped them
        if (exit != RunCode::Ok && exit != RunCode::Timeout
                && exit != RunCode::Cancelled)
            stopStarted(targets, options);
    }
    // In the order of the ports, then those where no port was checked
    Drones drones;
    const auto add = [&drones](const QString &agent, DroneClient *client) {
        if (!drones.contains({agent, client}))
            drones.append({agent, client});
    };
    for (const Target &t : targets)
        add(t.agent, t.client);
    for (auto &[agent, client] : agents)
        add(agent, &client);
    releaseLeases(drones, options, exit, &results, result);
    if (!results.isEmpty()) {
        QJsonArray ports;
        for (const QJsonObject &entry : results)
            ports.append(entry);
        result.report["ports"] = ports;
    }
    return result;
}

// Replaces the streams of the port, transmits them until the port stops or the
// timeout passes, and puts the results in the report
RunResult runStreams(const DroneAddress &address, const DroneAuth &auth,
                     const QString &port,
                     const OstProto::StreamConfigList &streams,
                     const RunOptions &options)
{
    RunResult result;
    DroneClient client;
    tell(options, RunPhase::Validating);
    RunCode exit = connectDrone(client, address, auth, result);
    if (exit != RunCode::Ok)
        return result;

    QList<Target> targets(1);
    Target &t = targets[0];
    t.client = &client;
    t.wanted = port;
    t.streams = streams;

    // Nothing is changed until all the checks have passed
    exit = findPort(t, result);
    if (exit == RunCode::Ok)
        exit = checkIdle(t, options.replaceStreams, result);
    if (exit == RunCode::Ok)
        exit = checkFeatures(t, result);
    if (exit == RunCode::Ok)
        exit = requireLeases(targets, options, result);
    if (exit == RunCode::Ok) {
        tell(options, RunPhase::Reserving);
        exit = acquireLeases(targets, options.leaseOwner, result);
    }
    if (exit == RunCode::Ok) {
        tell(options, RunPhase::Preparing);
        exit = askCancel(options, result);
    }
    if (exit == RunCode::Ok)
        exit = setUp(t, result);
    QList<QJsonObject> results;
    if (exit == RunCode::Ok) {
        exit = transmit(targets, options, &results, result);
        // Released, the port would go on sending with no owner
        if (exit != RunCode::Ok && exit != RunCode::Timeout
                && exit != RunCode::Cancelled && client.holdsLease())
            stopStarted(targets, options);
    }
    releaseLeases({{QString(), &client}}, options, exit, &results, result);
    if (!results.isEmpty()) {
        const QJsonObject &entry = results.at(0);
        for (auto it = entry.begin(); it != entry.end(); ++it)
            result.report.insert(it.key(), it.value());
    }
    return result;
}
