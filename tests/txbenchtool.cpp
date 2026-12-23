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

// Not a test (CTest does not run it): measures the TX of a drone on the
// loopback adapter, by RPC, for docs/next/TX_BASELINE_REPORT.md (OST-400). It
// is built in the build tree only; tests/txbench/run-txbench.ps1 runs it
// against a drone it starts. It sends traffic only through the loopback port of
// the drone: any other port makes it exit before it changes anything.
//
//   txbenchtool --drone 127.0.0.1:<port> --scenario <name> [--label <text>]
//               [--run <n>] [--json <file>]
//
// One run: connects (checkVersion as the GUI does), finds the loopback port,
// deletes its streams, sets the transmit mode, adds the streams of the scenario
// (one addStream and one modifyStream each), builds, transmits, polls the stats
// every 100 ms until the transmission ends (or 30 s pass: stopTransmit and
// "partial"), reads the stats and deletes the streams. It prints one JSON
// line, and appends it to the file of --json.
//
// Exit codes: 0 done, 1 wrong arguments, 2 the port is not the loopback (or the
// drone is not on this PC): nothing was changed, 3 no connection to drone,
// 4 drone failed a call or refused the version, 5 the JSON file could not be
// written.
#include "protocol.pb.h"
#include "mac.pb.h"
#include "eth2.pb.h"
#include "ip4.pb.h"
#include "udp.pb.h"
#include "payload.pb.h"
#include "version.h"

#include "pbrpcchannel.h"
#include "rpcframe.h"
#include "rpcsynccall.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>

#include <cstdio>

namespace {

enum ExitCode {
    kExitOk = 0,
    kExitUsage = 1,
    kExitNotLoopback = 2,
    kExitConnect = 3,
    kExitRpc = 4,
    kExitOutput = 5,
};

const int kConnectTimeoutMs = 3000;   // Windows takes seconds to report a refused loopback connect
const int kCallTimeoutMs = 20000;
const int kBuildTimeoutMs = 300000;  // 10000 streams, a list of 100000 packets
const int kPollMs = 100;
const int kMaxTxMs = 30000;          // a run lasts 30 s at most
const int kMaxStopMs = 5000;
// drone copies the counters of the TX thread to the port once a second
// (server/pcaptxstats.cpp): a read is settled when the next one, 1.2 s later,
// is the same
const int kSettleMs = 1200;
const int kSettleTries = 10;

// All scenarios: frames of 64 bytes, Ethernet II + IPv4 + UDP + payload, and a
// signature in the first stream: with one in the list 7132b35 sends packet by
// packet, as the current drone always does here. Without it 7132b35 uses a send
// queue for each packet sequence of 1 s or less, which the loopback adapter does
// not take, and counts those packets as sent.
struct Scenario
{
    const char *name;
    bool interleaved;   // else sequential, each stream goes to the next
    int streams;
    double pps;         // of each stream
    quint32 packets;    // of each stream (the packets of 10 s at 'pps' when interleaved)
    double targetPps;   // of the port
};

const Scenario kScenarios[] = {
    { "single-topspeed",  false, 1,     1000000, 2000000, 1000000 },
    { "single-10k",       false, 1,     10000,   100000,  10000 },
    { "interleaved-1000", true,  1000,  10,      100,     10000 },
    { "sequential-10000", false, 10000, 10000,   10,      10000 },
};

const Scenario *findScenario(const QString &name)
{
    for (const Scenario &s : kScenarios)
        if (name == QLatin1String(s.name))
            return &s;
    return nullptr;
}

// The only port that is ever written to: Npcap's loopback adapter on Windows,
// "lo" on Linux
bool isLoopbackPortName(const QString &name)
{
#ifdef Q_OS_WIN
    return name.contains(QLatin1String("NPF_Loopback"), Qt::CaseInsensitive);
#else
    return name == QLatin1String("lo");
#endif
}

bool isLoopbackHost(const QString &host)
{
    if (host.compare(QLatin1String("localhost"), Qt::CaseInsensitive) == 0)
        return true;
    QHostAddress address;
    return address.setAddress(host) && address.isLoopback();
}

void waitMs(int ms)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

int fail(int code, const QString &message)
{
    fprintf(stderr, "txbenchtool: %s\n", qPrintable(message));
    return code;
}

// What a run reads from drone and the calls it makes
class Run
{
public:
    explicit Run(PbRpcChannel *channel) : stub_(channel) {}

    QString error() const { return error_; }

    template <typename Request, typename Reply>
    bool call(const char *what,
              void (OstProto::OstService::Stub::*method)(
                  google::protobuf::RpcController *, const Request *, Reply *,
                  google::protobuf::Closure *),
              const Request &request, Reply *reply,
              int timeoutMs = kCallTimeoutMs)
    {
        QString why;
        if (!rpcSyncCall(&stub_, method, request, reply, timeoutMs, &why)) {
            error_ = QStringLiteral("%1 failed: %2").arg(QLatin1String(what), why);
            return false;
        }
        return true;
    }

    template <typename Request>
    bool callAck(const char *what,
                 void (OstProto::OstService::Stub::*method)(
                     google::protobuf::RpcController *, const Request *,
                     OstProto::Ack *, google::protobuf::Closure *),
                 const Request &request, int timeoutMs = kCallTimeoutMs)
    {
        OstProto::Ack ack;
        if (!call(what, method, request, &ack, timeoutMs))
            return false;
        if (ack.status() != OstProto::Ack::kRpcSuccess) {
            error_ = QStringLiteral("%1 refused: %2")
                         .arg(QLatin1String(what),
                              QString::fromStdString(ack.notes()));
            return false;
        }
        return true;
    }

    bool checkVersion()
    {
        OstProto::VersionInfo info;
        info.set_client_name("txbenchtool");
        info.set_version(version);
        info.set_rpc_features(kRpcFeatureCallId); // v1 if drone does not take it
        OstProto::VersionCompatibility compat;
        if (!call("checkVersion", &OstProto::OstService::Stub::checkVersion,
                  info, &compat))
            return false;
        if (compat.result() != OstProto::VersionCompatibility::kCompatible) {
            error_ = QStringLiteral("checkVersion: drone says incompatible: %1")
                         .arg(QString::fromStdString(compat.notes()));
            return false;
        }
        return true;
    }

    // The id of the loopback port of drone; -1 if there is none
    bool findLoopbackPort(int *portId, QStringList *names)
    {
        *portId = -1;

        OstProto::Void none;
        OstProto::PortIdList ids;
        if (!call("getPortIdList", &OstProto::OstService::Stub::getPortIdList,
                  none, &ids))
            return false;

        OstProto::PortConfigList configs;
        if (!call("getPortConfig", &OstProto::OstService::Stub::getPortConfig,
                  ids, &configs))
            return false;

        for (int i = 0; i < configs.port_size(); i++) {
            const QString name = QString::fromStdString(configs.port(i).name());
            names->append(name);
            if (*portId < 0 && isLoopbackPortName(name))
                *portId = int(configs.port(i).port_id().id());
        }
        return true;
    }

    bool deleteStreams(int portId)
    {
        OstProto::PortId port;
        port.set_id(quint32(portId));
        OstProto::StreamIdList ids;
        if (!call("getStreamIdList",
                  &OstProto::OstService::Stub::getStreamIdList, port, &ids))
            return false;
        if (ids.stream_id_size() == 0)
            return true;
        return callAck("deleteStream",
                       &OstProto::OstService::Stub::deleteStream, ids);
    }

    bool portStats(int portId, quint64 *pkts, quint64 *bytes, bool *txOn)
    {
        OstProto::PortIdList ids;
        ids.add_port_id()->set_id(quint32(portId));
        OstProto::PortStatsList stats;
        if (!call("getStats", &OstProto::OstService::Stub::getStats, ids,
                  &stats))
            return false;
        if (stats.port_stats_size() != 1) {
            error_ = QStringLiteral("getStats: no stats for port %1")
                         .arg(portId);
            return false;
        }
        *pkts = stats.port_stats(0).tx_pkts();
        *bytes = stats.port_stats(0).tx_bytes();
        *txOn = stats.port_stats(0).state().is_transmit_on();
        return true;
    }

    // The counters of the port once drone has copied the last ones of the TX
    // thread (see kSettleMs)
    bool settledPortStats(int portId, quint64 *pkts, quint64 *bytes)
    {
        bool txOn = false;
        if (!portStats(portId, pkts, bytes, &txOn))
            return false;
        for (int i = 0; i < kSettleTries; i++) {
            waitMs(kSettleMs);
            quint64 p = 0, b = 0;
            if (!portStats(portId, &p, &b, &txOn))
                return false;
            const bool same = p == *pkts && b == *bytes;
            *pkts = p;
            *bytes = b;
            if (same)
                return true;
        }
        error_ = QStringLiteral("getStats: the counters of port %1 still change "
                                "after %2 s").arg(portId).arg(kSettleTries * kSettleMs / 1000.0);
        return false;
    }

private:
    OstProto::OstService::Stub stub_;
    QString error_;
};

// Ethernet II + IPv4 + UDP + payload, 64 bytes with the FCS; the first stream
// ends in a signature (13 bytes, see kScenarios). The MAC addresses are fixed:
// resolving them would need a device and a neighbour.
OstProto::Stream makeStream(const Scenario &sc, int index)
{
    OstProto::Stream stream;
    stream.mutable_stream_id()->set_id(quint32(index + 1));

    OstProto::StreamCore *core = stream.mutable_core();
    core->set_name(QStringLiteral("bench %1").arg(index + 1).toStdString());
    core->set_is_enabled(true);
    core->set_ordinal(quint32(index));
    core->set_len_mode(OstProto::StreamCore::e_fl_fixed);
    core->set_frame_len(64);

    OstProto::StreamControl *control = stream.mutable_control();
    control->set_unit(OstProto::StreamControl::e_su_packets);
    control->set_mode(OstProto::StreamControl::e_sm_fixed);
    control->set_num_packets(sc.packets);
    control->set_packets_per_sec(sc.pps);
    control->set_next(OstProto::StreamControl::e_nw_goto_next);

    const int ids[] = {OstProto::Protocol::kMacFieldNumber,
                       OstProto::Protocol::kEth2FieldNumber,
                       OstProto::Protocol::kIp4FieldNumber,
                       OstProto::Protocol::kUdpFieldNumber,
                       OstProto::Protocol::kPayloadFieldNumber};
    for (int id : ids) {
        OstProto::Protocol *p = stream.add_protocol();
        p->mutable_protocol_id()->set_id(quint32(id));
        if (id == OstProto::Protocol::kMacFieldNumber) {
            OstProto::Mac *mac = p->MutableExtension(OstProto::mac);
            // Npcap's loopback (DLT_NULL) reads the first 4 bytes as the
            // address family: a MAC starting 02:00:00:00 is AF_INET, and as
            // no IPv4 header follows every send fails (error 87). Zero MACs
            // are family 0, which it takes, as in the live tests of OST-020
            mac->set_dst_mac(0);
            mac->set_dst_mac_mode(OstProto::Mac::e_mm_fixed);
            mac->set_src_mac(0);
            mac->set_src_mac_mode(OstProto::Mac::e_mm_fixed);
        }
    }
    if (index == 0)
        stream.add_protocol()->mutable_protocol_id()->set_id(
            OstProto::Protocol::kSignFieldNumber);
    return stream;
}

// Deletes the streams of the port and stops its transmission; nothing more can
// be done if it fails
void cleanUp(Run *run, int portId, bool transmitting)
{
    if (transmitting) {
        OstProto::PortIdList ids;
        ids.add_port_id()->set_id(quint32(portId));
        run->callAck("stopTransmit", &OstProto::OstService::Stub::stopTransmit,
                     ids);
    }
    run->deleteStreams(portId);
}

int measure(Run *run, const Scenario &sc, const QString &label, int runNumber,
            QJsonObject *result)
{
    QElapsedTimer wallClock;
    wallClock.start();

    int portId = -1;
    QStringList names;
    if (!run->findLoopbackPort(&portId, &names))
        return fail(kExitRpc, run->error());

    // Nothing has been changed yet: any port that is not the loopback ends here
    if (portId < 0)
        return fail(kExitNotLoopback,
                    QStringLiteral("drone has no loopback port (its ports: %1)")
                        .arg(names.join(QStringLiteral(", "))));

    OstProto::PortIdList portList;
    portList.add_port_id()->set_id(quint32(portId));

    // Streams and transmit mode of the port
    if (!run->deleteStreams(portId))
        return fail(kExitRpc, run->error());

    OstProto::PortConfigList portConfig;
    OstProto::Port *p = portConfig.add_port();
    p->mutable_port_id()->set_id(quint32(portId));
    p->set_transmit_mode(sc.interleaved ? OstProto::kInterleavedTransmit
                                        : OstProto::kSequentialTransmit);
    if (!run->callAck("modifyPort", &OstProto::OstService::Stub::modifyPort,
                      portConfig)) {
        return fail(kExitRpc, run->error());
    }

    for (int i = 0; i < sc.streams; i++) {
        OstProto::StreamIdList ids;
        ids.mutable_port_id()->set_id(quint32(portId));
        ids.add_stream_id()->set_id(quint32(i + 1));
        if (!run->callAck("addStream", &OstProto::OstService::Stub::addStream,
                          ids)) {
            run->deleteStreams(portId);
            return fail(kExitRpc, run->error());
        }

        OstProto::StreamConfigList config;
        config.mutable_port_id()->set_id(quint32(portId));
        config.add_stream()->CopyFrom(makeStream(sc, i));
        if (!run->callAck("modifyStream",
                          &OstProto::OstService::Stub::modifyStream, config)) {
            run->deleteStreams(portId);
            return fail(kExitRpc, run->error());
        }
    }

    // Build
    OstProto::BuildConfig build;
    build.mutable_port_id()->set_id(quint32(portId));
    QElapsedTimer buildClock;
    buildClock.start();
    if (!run->callAck("build", &OstProto::OstService::Stub::build, build,
                      kBuildTimeoutMs)) {
        run->deleteStreams(portId);
        return fail(kExitRpc, run->error());
    }
    const double buildMs = buildClock.nsecsElapsed() / 1e6;

    // Transmit: the counters of the port are not reset, the run counts the
    // difference
    quint64 pkts0 = 0, bytes0 = 0;
    bool txOn = false;
    if (!run->settledPortStats(portId, &pkts0, &bytes0)) {
        run->deleteStreams(portId);
        return fail(kExitRpc, run->error());
    }

    const quint64 expected = quint64(sc.streams) * sc.packets;
    if (!run->callAck("startTransmit",
                      &OstProto::OstService::Stub::startTransmit, portList)) {
        cleanUp(run, portId, true);
        return fail(kExitRpc, run->error());
    }
    QElapsedTimer txClock;
    txClock.start();

    // An interleaved list goes round until it is stopped: one pass is what is
    // measured
    quint64 pkts = pkts0, bytes = bytes0;
    bool partial = false;
    bool stopNeeded = false;
    double txSeconds = 0;
    for (;;) {
        waitMs(kPollMs);
        if (!run->portStats(portId, &pkts, &bytes, &txOn)) {
            cleanUp(run, portId, true);
            return fail(kExitRpc, run->error());
        }
        txSeconds = txClock.nsecsElapsed() / 1e9;
        if (!txOn)
            break;
        if (sc.interleaved && pkts - pkts0 >= expected) {
            stopNeeded = true;
            break;
        }
        if (txClock.elapsed() >= kMaxTxMs) {
            partial = true;
            stopNeeded = true;
            break;
        }
    }

    if (stopNeeded) {
        OstProto::PortIdList ids;
        ids.add_port_id()->set_id(quint32(portId));
        if (!run->callAck("stopTransmit",
                          &OstProto::OstService::Stub::stopTransmit, ids)) {
            run->deleteStreams(portId);
            return fail(kExitRpc, run->error());
        }
        txSeconds = txClock.nsecsElapsed() / 1e9; // it sent until the stop
        // Wait for the port to stop
        QElapsedTimer stopClock;
        stopClock.start();
        while (txOn && stopClock.elapsed() < kMaxStopMs) {
            quint64 p = 0, b = 0;
            waitMs(kPollMs);
            if (!run->portStats(portId, &p, &b, &txOn))
                break;
        }
    }

    // The counters at the end, once drone has copied the last ones
    if (!run->settledPortStats(portId, &pkts, &bytes)) {
        run->deleteStreams(portId);
        return fail(kExitRpc, run->error());
    }

    // The duration drone measured, when it keeps one (it does with stream
    // stats on, which the run leaves off: they cost time per packet)
    double txDuration = 0;
    OstProto::StreamGuidList guids;
    guids.mutable_port_id_list()->add_port_id()->set_id(quint32(portId));
    OstProto::StreamStatsList streamStats;
    if (run->call("getStreamStats",
                  &OstProto::OstService::Stub::getStreamStats, guids,
                  &streamStats)) {
        for (int i = 0; i < streamStats.stream_stats_size(); i++)
            if (streamStats.stream_stats(i).tx_duration() > txDuration)
                txDuration = streamStats.stream_stats(i).tx_duration();
    }
    const bool fromDrone = txDuration > 0;
    if (fromDrone)
        txSeconds = txDuration;

    if (!run->deleteStreams(portId))
        return fail(kExitRpc, run->error());

    const quint64 txPkts = pkts - pkts0;
    const quint64 txBytes = bytes - bytes0;
    result->insert(QStringLiteral("label"), label);
    result->insert(QStringLiteral("scenario"), QLatin1String(sc.name));
    result->insert(QStringLiteral("run"), runNumber);
    result->insert(QStringLiteral("streams"), sc.streams);
    result->insert(QStringLiteral("frames_expected"), double(expected));
    result->insert(QStringLiteral("target_pps"), sc.targetPps);
    result->insert(QStringLiteral("build_ms"), buildMs);
    result->insert(QStringLiteral("tx_pkts"), double(txPkts));
    result->insert(QStringLiteral("tx_bytes"), double(txBytes));
    result->insert(QStringLiteral("tx_seconds"), txSeconds);
    // Where tx_seconds comes from: "tx_duration" of drone or the polls (100 ms)
    result->insert(QStringLiteral("tx_seconds_source"),
                   fromDrone ? QStringLiteral("tx_duration")
                             : QStringLiteral("polled"));
    result->insert(QStringLiteral("wall_seconds"), wallClock.nsecsElapsed() / 1e9);
    result->insert(QStringLiteral("achieved_pps"),
                   txSeconds > 0 ? double(txPkts) / txSeconds : 0.0);
    result->insert(QStringLiteral("partial"), partial);
    return kExitOk;
}

void printHelp()
{
    printf("usage: txbenchtool --drone 127.0.0.1:<port> --scenario <name> "
           "[--label <text>] [--run <n>] [--json <file>]\n"
           "Measures the TX of a drone on its loopback port (OST-400).\n"
           "scenarios:");
    for (const Scenario &s : kScenarios)
        printf(" %s", s.name);
    printf("\nexit codes: 0 done, 1 wrong arguments, 2 the port is not the "
           "loopback, 3 no connection,\n4 a call failed, 5 the JSON file "
           "could not be written\n");
}

} // namespace

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);

    QCommandLineParser parser;
    parser.addOption(QCommandLineOption(QStringLiteral("drone"), QString(),
                                        QStringLiteral("host:port")));
    parser.addOption(QCommandLineOption(QStringLiteral("scenario"), QString(),
                                        QStringLiteral("name")));
    parser.addOption(QCommandLineOption(QStringLiteral("label"), QString(),
                                        QStringLiteral("text")));
    parser.addOption(QCommandLineOption(QStringLiteral("run"), QString(),
                                        QStringLiteral("n"),
                                        QStringLiteral("1")));
    parser.addOption(QCommandLineOption(QStringLiteral("json"), QString(),
                                        QStringLiteral("file")));
    parser.addOption(QCommandLineOption(QStringLiteral("help")));

    if (!parser.parse(app.arguments()))
        return fail(kExitUsage, parser.errorText());
    if (parser.isSet(QStringLiteral("help"))) {
        printHelp();
        return kExitOk;
    }

    if (!parser.isSet(QStringLiteral("drone")))
        return fail(kExitUsage, QStringLiteral("--drone is required (try --help)"));
    const QString drone = parser.value(QStringLiteral("drone"));
    const qsizetype colon = drone.lastIndexOf(QLatin1Char(':'));
    bool portOk = false;
    const int dronePort = colon > 0 ? drone.mid(colon + 1).toInt(&portOk) : 0;
    if (!portOk || dronePort < 1 || dronePort > 65535)
        return fail(kExitUsage, QStringLiteral("--drone is host:port"));
    const QString host = drone.left(colon);

    const Scenario *sc = findScenario(parser.value(QStringLiteral("scenario")));
    if (!sc)
        return fail(kExitUsage, QStringLiteral("--scenario is required and "
                                               "one of those of --help"));
    bool runOk = false;
    const int runNumber = parser.value(QStringLiteral("run")).toInt(&runOk);
    if (!runOk)
        return fail(kExitUsage, QStringLiteral("--run is a number"));

    // The measure sends traffic: only the PC itself
    if (!isLoopbackHost(host))
        return fail(kExitNotLoopback,
                    QStringLiteral("%1 is not this PC: drone must be on the "
                                   "loopback address").arg(host));

    PbRpcChannel channel(host, quint16(dronePort),
                         OstProto::Notification::default_instance());
    QEventLoop loop;
    QTimer deadline;
    deadline.setSingleShot(true);
    QObject::connect(&deadline, &QTimer::timeout, &loop, &QEventLoop::quit);
    QObject::connect(&channel, &PbRpcChannel::connected, &loop,
                     &QEventLoop::quit);
    QObject::connect(&channel, &PbRpcChannel::error, &loop, &QEventLoop::quit);
    deadline.start(kConnectTimeoutMs);
    channel.establish();
    loop.exec();
    if (channel.state() != QAbstractSocket::ConnectedState)
        return fail(kExitConnect,
                    QStringLiteral("cannot connect to %1: %2")
                        .arg(drone, channel.errorString()));

    Run run(&channel);
    if (!run.checkVersion())
        return fail(kExitRpc, run.error());

    QJsonObject result;
    const int code = measure(&run, *sc,
                             parser.value(QStringLiteral("label")), runNumber,
                             &result);
    if (code != kExitOk)
        return code;

    const QByteArray line =
        QJsonDocument(result).toJson(QJsonDocument::Compact) + '\n';
    fwrite(line.constData(), 1, size_t(line.size()), stdout);
    if (parser.isSet(QStringLiteral("json"))) {
        QFile file(parser.value(QStringLiteral("json")));
        if (!file.open(QIODevice::WriteOnly | QIODevice::Append)
                || file.write(line) != line.size())
            return fail(kExitOutput,
                        QStringLiteral("cannot write %1: %2")
                            .arg(file.fileName(), file.errorString()));
    }
    return kExitOk;
}
