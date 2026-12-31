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

// The scenario runner (runner/) against FakeDrone, without the command line:
// what the CLI does not do (cancel, progress, two runs at once). No traffic is
// sent: everything stays on 127.0.0.1.

#include "fakedrone.h"
#include "droneinfo.h"
#include "scenariorunner.h"

#include "protocolmanager.h"
#include "streamrandom.h"

#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTcpServer>
#include <QTest>
#include <QThread>

#include <atomic>
#include <memory>

extern ProtocolManager *OstProtocolManager;

namespace {

const int kTimeoutMs = 30000;       // of a run
const int kEarlyMs = 20000;         // a cancelled one ends long before

// A port of a scenario that sends one Ethernet stream
QString sendingPort(const QString &agent, const QString &port)
{
    return QStringLiteral(
        R"({"agent":"%1","port":"%2","streams":[{)"
        R"("stream":{"stream_id":{"id":1},)"
        R"("core":{"is_enabled":true,"frame_len":64},)"
        R"("protocol":[{"protocol_id":{"id":100},"[OstProto.mac]":{}}]}}]})")
        .arg(agent, port);
}

// And one that only receives
QString receivingPort(const QString &agent, const QString &port)
{
    return QStringLiteral(R"({"agent":"%1","port":"%2","stream_stats":true})")
        .arg(agent, port);
}

std::optional<Scenario> scenarioOf(const QStringList &ports)
{
    QList<ValidationIssue> issues;
    return scenarioFromJson(
        QStringLiteral(
            R"({"format":"ostinato-scenario","version":1,"ports":[%1]})")
            .arg(ports.join(',')).toUtf8(),
        &issues);
}

RunOptions runOptions()
{
    RunOptions options;
    options.timeoutMs = kTimeoutMs;
    options.leaseOwner = QStringLiteral("tst_scenariorunner");
    return options;
}

// The first port of the report of a run
QJsonObject firstPort(const RunResult &result)
{
    return result.report.value("ports").toArray().at(0).toObject();
}

// A stream of 64 bytes; with a guid it carries the signature
QString streamOf(int id, const QString &control = QStringLiteral("{}"),
                 const QString &more = QString(), int guid = -1)
{
    const QString sign = guid < 0 ? QString() : QStringLiteral(
        R"(,{"protocol_id":{"id":105},"[OstProto.sign]":{"stream_guid":%1}})")
        .arg(guid);
    return QStringLiteral(
        R"({"stream":{"stream_id":{"id":%1},)"
        R"("core":{"is_enabled":true,"frame_len":64},"control":%2,)"
        R"("protocol":[{"protocol_id":{"id":100},"[OstProto.mac]":{}}%3]}%4})")
        .arg(QString::number(id), control, sign, more);
}

QString portOf(const QString &agent, const QString &port,
               const QStringList &streams, const QString &more = QString())
{
    return QStringLiteral(R"({"agent":"%1","port":"%2","streams":[%3]%4})")
        .arg(agent, port, streams.join(','), more);
}

// FakeDrone's engine is not "pcap", so its ports are those of an external one
EngineCapabilities pcapEngine()
{
    EngineCapabilities caps = FakeDrone::capabilities();
    caps.engineId = QStringLiteral("pcap");
    return caps;
}

QByteArray manifestOf(const EngineCapabilities &caps)
{
    return QJsonDocument(caps.toJson()).toJson(QJsonDocument::Compact);
}

void pcapPorts(FakeDrone &drone, const QList<quint32> &ids)
{
    for (quint32 id : ids)
        drone.manifests[id] = manifestOf(pcapEngine());
}

// A port with TCP connections in place of streams
QString astfPort(const QString &agent, const QString &port)
{
    return QStringLiteral(
        R"({"agent":"%1","port":"%2","astf":{"client_net":"16.0.0.0/24",)"
        R"("server_net":"48.0.0.0/24","connections_per_sec":100,)"
        R"("duration_sec":10,"request_bytes":100,"response_bytes":1000,)"
        R"("server_port":80}})")
        .arg(agent, port);
}

// What drone says of the connections of a port
OstProto::AstfStats connections(quint64 attempted, quint64 established,
                                quint64 errors, const char *notes = nullptr)
{
    OstProto::AstfStats stats;
    stats.set_attempted(attempted);
    stats.set_established(established);
    stats.set_closed(established);
    stats.set_errors(errors);
    if (notes)
        stats.set_notes(notes);
    return stats;
}

qint64 nowMs()
{
    return QDeadlineTimer::current().deadline();
}

// A lease taken before the run, as the Controller lends it
BorrowedLease borrowed(FakeDrone &drone, quint32 port, int ttlSec = 120)
{
    return {drone.address(), port, drone.lease(port), ttlSec};
}

// The ports whose lease the run gave back, in order
QList<quint32> returnedPorts(const RunResult &result)
{
    QList<quint32> ports;
    for (const ReturnedLease &lease : result.returned)
        ports << lease.portId;
    std::sort(ports.begin(), ports.end());
    return ports;
}

class TestScenarioRunner : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        OstProtocolManager = new ProtocolManager();
    }

    void cancelStopsAndReleases()
    {
        FakeDrone drone;
        drone.txPolls = -1; // until it is stopped
        QVERIFY(drone.start());
        const auto scenario = scenarioOf({sendingPort(drone.address(), "1")});
        QVERIFY(scenario);
        ScenarioRunner runner({{drone.address(), DroneAuth()}});
        bool progressed = false;
        RunOptions options = runOptions();
        options.progress = [&](const QJsonObject &) { progressed = true; };
        options.isCancelled = [&] { return progressed; };

        QElapsedTimer clock;
        clock.start();
        const RunResult result = runner.run(*scenario, options);

        QCOMPARE(result.code, RunCode::Cancelled);
        QVERIFY(clock.elapsed() < kEarlyMs);
        QCOMPARE(result.error.code, QString("cancelled"));
        QCOMPARE(result.error.message, QString("the run was cancelled"));
        QCOMPARE(drone.changes.count("stopTransmit"), 1);
        QVERIFY(!drone.leaseCalls.isEmpty());
        QCOMPARE(drone.leaseCalls.first(), QString("acquire"));
        QCOMPARE(drone.leaseCalls.last(), QString("release"));
        QCOMPARE(firstPort(result).value("tx_pkts").toInt(), 100);
    }

    void cancelBeforeTheStartSendsNothing()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        const auto scenario = scenarioOf({sendingPort(drone.address(), "1")});
        QVERIFY(scenario);
        ScenarioRunner runner({{drone.address(), DroneAuth()}});
        RunOptions options = runOptions();
        options.isCancelled = [] { return true; };

        const RunResult result = runner.run(*scenario, options);

        QCOMPARE(result.code, RunCode::Cancelled);
        QCOMPARE(result.error.code, QString("cancelled"));
        QCOMPARE(drone.changes, QStringList());
        QCOMPARE(drone.leaseCalls, QStringList({"acquire", "release"}));
        QVERIFY(!result.report.contains("ports"));
    }

    // Asked again once the port is set up, right before the start
    void cancelAfterTheSetUpDoesNotStart()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        const auto scenario = scenarioOf({sendingPort(drone.address(), "1")});
        QVERIFY(scenario);
        ScenarioRunner runner({{drone.address(), DroneAuth()}});
        int asked = 0;
        RunOptions options = runOptions();
        options.isCancelled = [&] { return ++asked > 1; };

        const RunResult result = runner.run(*scenario, options);

        QCOMPARE(result.code, RunCode::Cancelled);
        QVERIFY(drone.changes.contains("build"));
        QVERIFY(!drone.changes.contains("startTransmit"));
        QVERIFY(!drone.changes.contains("stopTransmit"));
        QCOMPARE(drone.leaseCalls.last(), QString("release"));
        QVERIFY(!result.report.contains("ports"));
    }

    // FakeDrone says both ports send: what only receives must not be waited
    // for, nor stopped
    void progressReportsEveryPort()
    {
        FakeDrone drone;
        drone.txPolls = -1;
        QVERIFY(drone.start());
        const auto scenario = scenarioOf({sendingPort(drone.address(), "1"),
                                          receivingPort(drone.address(), "2")});
        QVERIFY(scenario);
        ScenarioRunner runner({{drone.address(), DroneAuth()}});
        QList<QJsonObject> seen;
        RunOptions options = runOptions();
        options.progress = [&](const QJsonObject &progress) {
            seen << progress;
        };
        options.isCancelled = [&] { return seen.size() >= 2; };

        const RunResult result = runner.run(*scenario, options);

        QCOMPARE(result.code, RunCode::Cancelled);
        QVERIFY(seen.size() >= 2);
        const QJsonArray ports = seen.at(1).value("ports").toArray();
        QCOMPARE(ports.size(), 2);
        for (int i = 0; i < 2; i++) {
            const QJsonObject port = ports.at(i).toObject();
            QCOMPARE(port.value("agent").toString(), drone.address());
            QCOMPARE(port.value("port").toObject().value("id").toInt(), i + 1);
            QVERIFY(port.value("transmitting").toBool());
        }
        QCOMPARE(ports.at(0).toObject().value("port").toObject()
                     .value("name").toString(), QString("eth-fake0"));
        QCOMPARE(ports.at(0).toObject().value("tx_pkts").toInt(), 100);
        QCOMPARE(ports.at(0).toObject().value("tx_bytes").toInt(), 6400);
        QCOMPARE(ports.at(1).toObject().value("rx_pkts").toInt(), 100);
        QCOMPARE(ports.at(1).toObject().value("rx_bytes").toInt(), 6400);
        QCOMPARE(drone.changes.count("stopTransmit"), 1);
    }

    // Each one is cancelled only once both have said how they go: that is
    // possible only if both were sending at the same time
    void twoRunsInTwoThreads()
    {
        FakeDrone drones[2];
        std::optional<Scenario> scenarios[2];
        QString addresses[2];
        for (int i = 0; i < 2; i++) {
            drones[i].txPolls = -1;
            QVERIFY(drones[i].start());
            addresses[i] = drones[i].address();
            scenarios[i] = scenarioOf({sendingPort(addresses[i], "1")});
            QVERIFY(scenarios[i]);
        }

        std::atomic<int> sending{0};
        RunResult results[2];
        std::unique_ptr<QThread> threads[2];
        for (int i = 0; i < 2; i++) {
            threads[i].reset(QThread::create([&, i] {
                bool progressed = false;
                RunOptions options = runOptions();
                options.progress = [&](const QJsonObject &) {
                    if (!progressed)
                        ++sending;
                    progressed = true;
                };
                options.isCancelled = [&] { return sending == 2; };
                ScenarioRunner runner({{addresses[i], DroneAuth()}});
                results[i] = runner.run(*scenarios[i], options);
            }));
            threads[i]->start();
        }
        // The servers of the drones accept in this thread
        QVERIFY(QTest::qWaitFor([&] {
            return threads[0]->isFinished() && threads[1]->isFinished();
        }, 3 * kTimeoutMs));
        for (auto &thread : threads)
            thread->wait();

        for (const RunResult &result : results)
            QCOMPARE(result.code, RunCode::Cancelled);
    }

    // Neither agent is connected to, not even the known one
    void unknownAgentIsRefused()
    {
        FakeDrone known, unknown;
        QVERIFY(known.start());
        QVERIFY(unknown.start());
        const auto scenario = scenarioOf({sendingPort(known.address(), "1"),
                                          sendingPort(unknown.address(), "1")});
        QVERIFY(scenario);
        ScenarioRunner runner({{known.address(), DroneAuth()}});

        const RunResult results[] = {runner.check(*scenario),
                                     runner.run(*scenario, runOptions())};

        for (const RunResult &result : results) {
            QCOMPARE(result.code, RunCode::Input);
            QCOMPARE(result.error.code, QString("unknown_agent"));
            QCOMPARE(result.error.message, QString("the agent is not known"));
            QCOMPARE(result.error.details,
                     QJsonObject({{"agent", unknown.address()}}));
        }
        QVERIFY(known.tokensSent().isEmpty());
        QVERIFY(unknown.tokensSent().isEmpty());
    }

    void phasesInOrder_data()
    {
        QTest::addColumn<QString>("how");
        QTest::addColumn<QString>("phases");

        const QString run = "validating reserving preparing running";
        QTest::newRow("ends") << "ends" << run;
        QTest::newRow("cancelled") << "cancelled" << run + " stopping";
        QTest::newRow("cancelled before the start")
            << "early" << "validating reserving preparing";
        QTest::newRow("timed out") << "timeout" << run + " stopping";
        QTest::newRow("a port broke") << "broke" << run + " stopping";
    }

    void phasesInOrder()
    {
        QFETCH(QString, how);
        QFETCH(QString, phases);
        FakeDrone one, other;
        if (how == "cancelled" || how == "timeout" || how == "broke")
            one.txPolls = other.txPolls = -1;
        if (how == "broke") {
            one.txPolls = 2;
            one.txError = "fake engine broke";
        }
        QVERIFY(one.start());
        QVERIFY(other.start());
        const auto scenario = scenarioOf({sendingPort(one.address(), "1"),
                                          sendingPort(other.address(), "1")});
        QVERIFY(scenario);
        ScenarioRunner runner({{one.address(), DroneAuth()},
                               {other.address(), DroneAuth()}});
        QStringList seen;
        RunOptions options = runOptions();
        options.phase = [&](RunPhase phase) {
            static const char *const kNames[] = {
                "validating", "reserving", "preparing", "running", "stopping"};
            seen << kNames[int(phase)];
        };
        options.isCancelled = [&] {
            return how == "early"
                || (how == "cancelled" && seen.contains("running")
                    && other.calls("startTransmit"));
        };
        if (how == "timeout")
            options.timeoutMs = 300;

        runner.run(*scenario, options);

        QCOMPARE(seen.join(' '), phases);
    }

    // Nothing would stop the traffic of such a drone if this side died
    void noLeasesNoRun_data()
    {
        QTest::addColumn<bool>("sends");
        QTest::newRow("it sends") << true;
        QTest::newRow("it only receives") << false;
    }

    void noLeasesNoRun()
    {
        QFETCH(bool, sends);
        FakeDrone leasing, old;
        old.grantsLeases = false;
        QVERIFY(leasing.start());
        QVERIFY(old.start());
        const auto scenario = scenarioOf({
            sendingPort(leasing.address(), "1"),
            sends ? sendingPort(old.address(), "1")
                  : receivingPort(old.address(), "2")});
        QVERIFY(scenario);
        ScenarioRunner runner({{leasing.address(), DroneAuth()},
                               {old.address(), DroneAuth()}});
        RunOptions options = runOptions();
        options.requireLease = true;

        const RunResult result = runner.run(*scenario, options);

        QCOMPARE(result.code, RunCode::Refused);
        QCOMPARE(result.error.code, QString("leases_unsupported"));
        QCOMPARE(result.error.details,
                 QJsonObject({{"agent", old.address()}}));
        for (FakeDrone *drone : {&leasing, &old}) {
            QCOMPARE(drone->changes, QStringList());
            QCOMPARE(drone->leaseCalls, QStringList());
        }
    }

    // ostinato-cli adds what its own option does
    void portWithStreamsHasNeutralText()
    {
        FakeDrone drone;
        drone.streamIds = {7};
        QVERIFY(drone.start());
        const auto scenario = scenarioOf({sendingPort(drone.address(), "1")});
        QVERIFY(scenario);
        ScenarioRunner runner({{drone.address(), DroneAuth()}});

        const RunResult result = runner.run(*scenario, runOptions());

        QCOMPARE(result.error.code, QString("port_has_streams"));
        QCOMPARE(result.error.message, QString("the port has streams"));
    }

    // Port 1 runs at 1000 Mbit/s; a stream of 64 bytes at 1000 pps is
    // (64 + 20) * 8 * 1000 = 672000 bit/s on the wire
    void rateOverLimitIsRefused_data()
    {
        QTest::addColumn<QString>("mode");
        QTest::addColumn<QStringList>("streams");
        QTest::addColumn<double>("limit");
        QTest::addColumn<QString>("field");     // empty: accepted

        const QString kpps = R"({"packets_per_sec":1000})";
        const QStringList one{streamOf(1, kpps)};
        const QStringList two{streamOf(1, kpps), streamOf(2, kpps)};
        const QString first = "ports[0].streams[0]";
        QTest::newRow("sequential")
            << "sequential" << one << 500000.0 << first;
        QTest::newRow("sequential, each on its own")
            << "sequential" << two << 1e6 << QString();
        QTest::newRow("interleaved, the sum")
            << "interleaved" << two << 1e6 << "ports[0]";
        QTest::newRow("line_percent") << "sequential"
            << QStringList{streamOf(1, "{}",
                   R"(,"rate":{"value":50,"unit":"line_percent"})")}
            << 400e6 << first;
        QTest::newRow("line_percent at the limit") << "sequential"
            << QStringList{streamOf(1, "{}",
                   R"(,"rate":{"value":10,"unit":"line_percent"})")}
            << 100e6 << QString();
        QTest::newRow("top speed") << "sequential"
            << QStringList{streamOf(1, R"({"packets_per_sec":0})")}
            << 1e15 << first;
        QTest::newRow("top speed, interleaved") << "interleaved"
            << QStringList{streamOf(1, kpps),
                           streamOf(2, R"({"packets_per_sec":0})")}
            << 1e15 << "ports[0].streams[1]";
        QTest::newRow("at the limit")
            << "sequential" << one << 672000.0 << QString();
        const QString bursts = R"({"unit":"e_su_bursts","bursts_per_sec":10,)"
                               R"("packets_per_burst":100})";
        QTest::newRow("bursts, their mean") << "sequential"
            << QStringList{streamOf(1, bursts)} << 672000.0 << QString();
        QTest::newRow("bursts over it") << "sequential"
            << QStringList{streamOf(1, bursts)} << 671000.0 << first;
        // The card fills it up to 64, as the limit of drone counts it
        QTest::newRow("a short frame") << "sequential"
            << QStringList{streamOf(1, kpps).replace("\"frame_len\":64",
                                                     "\"frame_len\":20")}
            << 671000.0 << first;
    }

    void rateOverLimitIsRefused()
    {
        QFETCH(QString, mode);
        QFETCH(QStringList, streams);
        QFETCH(double, limit);
        QFETCH(QString, field);
        FakeDrone drone;
        QVERIFY(drone.start());
        const auto scenario = scenarioOf({portOf(
            drone.address(), "1", streams,
            QStringLiteral(R"(,"transmit_mode":"%1")").arg(mode))});
        QVERIFY(scenario);
        ScenarioRunner runner({{drone.address(), DroneAuth()}});
        RunOptions options = runOptions();
        options.maxBitsPerSec = limit;
        options.isCancelled = [] { return true; }; // nothing is to be sent

        const RunResult result = runner.run(*scenario, options);

        QCOMPARE(drone.changes, QStringList());
        if (field.isEmpty()) {
            QCOMPARE(result.error.code, QString("cancelled"));
            return;
        }
        QCOMPARE(result.code, RunCode::Input);
        QCOMPARE(result.error.code, QString("invalid_scenario"));
        QCOMPARE(result.issues.size(), 1);
        const QJsonObject issue = result.issues.at(0).toObject();
        QCOMPARE(issue.value("code").toString(), QString("rate_over_limit"));
        QCOMPARE(issue.value("field").toString(), field);
    }

    void answerOverLimitFailsTheRun()
    {
        FakeDrone drone;
        drone.portText = std::string(8000, 'x');
        QVERIFY(drone.start());
        const auto scenario = scenarioOf({sendingPort(drone.address(), "1")});
        QVERIFY(scenario);
        const QHash<QString, DroneAuth> agents{{drone.address(), DroneAuth()}};

        const RunResult cut =
            ScenarioRunner(agents, 4096).run(*scenario, runOptions());
        QCOMPARE(cut.code, RunCode::Connection);
        QCOMPARE(cut.error.code, QString("connection_lost"));
        QCOMPARE(drone.changes, QStringList());

        const RunResult whole =
            ScenarioRunner(agents).run(*scenario, runOptions());
        QCOMPARE(whole.code, RunCode::Ok);
    }

    // One drone goes mute, with four ports: the other is told to stop within
    // two waits of callTimeoutMs
    void stopReachesTheOthersWhenOneIsMute_data()
    {
        QTest::addColumn<QByteArray>("silent");
        QTest::newRow("while it is read") << QByteArray("getStats");
        QTest::newRow("at the start") << QByteArray("startTransmit");
        QTest::newRow("at the stop") << QByteArray("stopTransmit");
    }

    void stopReachesTheOthersWhenOneIsMute()
    {
        QFETCH(QByteArray, silent);
        const int kWaitMs = 2000;
        FakeDrone mute, other;
        mute.txPolls = other.txPolls = -1;
        mute.portIds = {1, 2, 3, 4};
        pcapPorts(mute, mute.portIds);
        pcapPorts(other, {1});
        if (silent != "getStats") // that one, once it sends
            mute.silent[silent] = -1;
        QVERIFY(mute.start());
        QVERIFY(other.start());
        QStringList ports;
        for (const char *port : {"1", "2", "3", "4"})
            ports << sendingPort(mute.address(), port);
        // The one that must be reached: started before the mute one, if that
        // one hangs at its start, and else stopped after it
        if (silent == "startTransmit")
            ports.prepend(sendingPort(other.address(), "1"));
        else
            ports.append(sendingPort(other.address(), "1"));
        const auto scenario = scenarioOf(ports);
        QVERIFY(scenario);
        ScenarioRunner runner({{mute.address(), DroneAuth()},
                               {other.address(), DroneAuth()}});
        qint64 asked = -1;
        int readsThen = 0;
        RunOptions options = runOptions();
        options.callTimeoutMs = kWaitMs;
        options.phase = [&](RunPhase phase) {
            if (silent == "startTransmit" && phase == RunPhase::Running)
                asked = nowMs();
        };
        options.progress = [&](const QJsonObject &) {
            if (asked >= 0)
                return;
            asked = nowMs();
            readsThen = mute.calls("getStats");
            if (silent == "getStats")
                mute.change([&] { mute.silent["getStats"] = -1; });
        };
        options.isCancelled = [&] {
            if (asked < 0 || silent == "startTransmit")
                return false;
            // Asked while the mute one is being read
            return silent != "getStats" || mute.calls("getStats") > readsThen;
        };

        const RunResult result = runner.run(*scenario, options);

        QCOMPARE(result.code, RunCode::Connection);
        QCOMPARE(result.error.code, QString("connection_lost"));
        QCOMPARE(result.error.details.value("agent").toString(),
                 mute.address());
        // Asked once more by the failed run, which is harmless
        QCOMPARE(other.stopCalls.value(0), QList<quint32>({1}));
        const qint64 took = other.stoppedAt.at(0) - asked;
        // Under two waits: a second one for the mute drone would pass this
        QVERIFY2(took < 2 * kWaitMs - 200, qPrintable(QString::number(took)));
        QVERIFY(!mute.leaseCalls.contains("release"));
        if (silent == "stopTransmit") // one call for its four ports
            QCOMPARE(mute.stopCalls, QList<QList<quint32>>({{1, 2, 3, 4}}));
        else // not waited for again
            QVERIFY(mute.stopCalls.isEmpty());
    }

    // No lease expires there (1.3.0): one that answers late is asked to stop all
    // the same, once and after the others
    void lateDroneWithoutLeaseIsAskedLast()
    {
        FakeDrone late, other;
        late.txPolls = other.txPolls = -1;
        late.grantsLeases = false;
        late.portIds = {1, 2};
        pcapPorts(late, late.portIds);
        pcapPorts(other, {1});
        QVERIFY(late.start());
        QVERIFY(other.start());
        const auto scenario = scenarioOf({sendingPort(late.address(), "1"),
                                          sendingPort(late.address(), "2"),
                                          sendingPort(other.address(), "1")});
        QVERIFY(scenario);
        ScenarioRunner runner({{late.address(), DroneAuth()},
                               {other.address(), DroneAuth()}});
        RunOptions options = runOptions();
        options.callTimeoutMs = 1000;
        options.progress = [&](const QJsonObject &) {
            late.change([&] { late.slowMs["getStats"] = 1500; });
        };

        const RunResult result = runner.run(*scenario, options);

        QCOMPARE(result.error.code, QString("connection_lost"));
        QCOMPARE(late.stopCalls, QList<QList<quint32>>({{1, 2}}));
        QVERIFY(!late.transmitting);
        QCOMPARE(other.stopCalls, QList<QList<quint32>>({{1}}));
        QVERIFY(other.stoppedAt.at(0) <= late.stoppedAt.at(0));
    }

    void cancelBetweenStarts_data()
    {
        QTest::addColumn<int>("txPolls");
        QTest::newRow("still sending") << -1;
        QTest::newRow("the first one has ended by itself") << 0;
    }

    void cancelBetweenStarts()
    {
        QFETCH(int, txPolls);
        FakeDrone one, other;
        one.txPolls = txPolls;
        other.rateStats.set_tx_duration(2); // of a transmit before this one
        pcapPorts(one, {1, 2});
        QVERIFY(one.start());
        QVERIFY(other.start());
        const auto scenario = scenarioOf({sendingPort(one.address(), "1"),
                                          sendingPort(one.address(), "2"),
                                          sendingPort(other.address(), "1")});
        QVERIFY(scenario);
        ScenarioRunner runner({{one.address(), DroneAuth()},
                               {other.address(), DroneAuth()}});
        RunOptions options = runOptions();
        options.isCancelled = [&] { return one.calls("startTransmit") > 0; };

        const RunResult result = runner.run(*scenario, options);

        QCOMPARE(result.code, RunCode::Cancelled);
        QCOMPARE(one.calls("startTransmit"), 1);
        QCOMPARE(other.calls("startTransmit"), 0);
        QCOMPARE(one.stopCalls, QList<QList<quint32>>({{1}}));
        QVERIFY(other.stopCalls.isEmpty());
        QVERIFY(!one.transmitting);
        QCOMPARE(one.leaseCalls.last(), QString("release"));
        QCOMPARE(other.leaseCalls.last(), QString("release"));
        const QJsonArray ports = result.report.value("ports").toArray();
        QCOMPARE(ports.size(), 3);
        QCOMPARE(ports.at(2).toObject().value("tx_pkts").toInt(), 0);
        QVERIFY(ports.at(2).toObject().value("rate").isNull());
    }

    // A round over many ports of a slow drone is long: the cancel does not
    // wait for its end
    void cancelBetweenReads()
    {
        FakeDrone drone;
        drone.txPolls = -1;
        drone.portIds = {1, 2, 3, 4};
        QVERIFY(drone.start());
        QStringList ports;
        for (const char *port : {"1", "2", "3", "4"})
            ports << sendingPort(drone.address(), port);
        const auto scenario = scenarioOf(ports);
        QVERIFY(scenario);
        ScenarioRunner runner({{drone.address(), DroneAuth()}});
        int base = -1; // the getStats calls when the cancel is first asked
        RunOptions options = runOptions();
        options.isCancelled = [&] {
            if (drone.calls("startTransmit") < 4)
                return false;
            if (base < 0)
                base = drone.calls("getStats");
            return drone.calls("getStats") > base;
        };

        const RunResult result = runner.run(*scenario, options);

        QCOMPARE(result.code, RunCode::Cancelled);
        QCOMPARE(drone.stopCalls, QList<QList<quint32>>({{1, 2, 3, 4}}));
        QCOMPARE(drone.readsAtStop - base, 1);
    }

    // An engine waits for its process: that is not being mute. Its ports are
    // stopped last, in a call of their own
    void slowStopOfAnEngineIsNotMute()
    {
        FakeDrone engine, other;
        engine.txPolls = other.txPolls = -1;
        pcapPorts(engine, {2});
        pcapPorts(other, {1});
        engine.slowStopMs[1] = 2000;
        QVERIFY(engine.start());
        QVERIFY(other.start());
        const auto scenario = scenarioOf({sendingPort(engine.address(), "1"),
                                          sendingPort(engine.address(), "2"),
                                          sendingPort(other.address(), "1")});
        QVERIFY(scenario);
        ScenarioRunner runner({{engine.address(), DroneAuth()},
                               {other.address(), DroneAuth()}});
        bool progressed = false;
        RunOptions options = runOptions();
        options.callTimeoutMs = 1000;
        options.progress = [&](const QJsonObject &) { progressed = true; };
        options.isCancelled = [&] { return progressed; };

        const RunResult result = runner.run(*scenario, options);

        QCOMPARE(result.code, RunCode::Cancelled);
        QCOMPARE(engine.stopCalls, QList<QList<quint32>>({{2}, {1}}));
        QCOMPARE(other.stopCalls, QList<QList<quint32>>({{1}}));
        QVERIFY(other.stoppedAt.at(0) <= engine.stoppedAt.at(1));
        QCOMPARE(engine.leaseCalls.last(), QString("release"));
    }

    void portRule_data()
    {
        QTest::addColumn<QString>("name");
        QTest::addColumn<QString>("wanted");
        QTest::addColumn<bool>("is");

        QTest::newRow("its id") << "eth0" << "2" << true;
        QTest::newRow("its name") << "eth0" << "eth0" << true;
        QTest::newRow("another id") << "eth0" << "0" << false;
        QTest::newRow("part of the name") << "eth0" << "eth" << false;
        QTest::newRow("a number is never a name") << "7" << "7" << false;
    }

    void portRule()
    {
        QFETCH(QString, name);
        QFETCH(QString, wanted);
        QFETCH(bool, is);

        QCOMPARE(isWantedPort(2, name, wanted), is);
    }

    // What the Controller checks with its copy of a drone is what the run does
    void offlineCheckSaysTheSame_data()
    {
        QTest::addColumn<QString>("what");

        for (const char *what : {"nothing", "mode", "exact rates", "speed",
                                 "protocol", "limit"})
            QTest::newRow(what) << QString(what);
    }

    void offlineCheckSaysTheSame()
    {
        QFETCH(QString, what);
        EngineCapabilities caps = FakeDrone::capabilities();
        if (what == "mode")
            caps.transmitModes = {"sequential"};
        if (what == "protocol")
            caps.protocols = {105};
        FakeDrone drone;
        drone.noSpeed = what == "speed";
        drone.manifests[1] = manifestOf(caps);
        QVERIFY(drone.start());

        QString more;
        if (what == "mode" || what == "exact rates")
            more = R"(,"transmit_mode":"interleaved")";
        if (what == "exact rates")
            more += R"(,"exact_rates":true)";
        const QString stream = what == "speed"
            ? streamOf(1, "{}",
                       R"(,"rate":{"value":50,"unit":"line_percent"})")
            : streamOf(1, R"({"packets_per_sec":1000})");
        const auto scenario =
            scenarioOf({portOf(drone.address(), "1", {stream}, more)});
        QVERIFY(scenario);
        const double limit = what == "limit" ? 1000 : 0;

        ScenarioRunner runner({{drone.address(), DroneAuth()}});
        RunOptions options = runOptions();
        options.maxBitsPerSec = limit;
        options.isCancelled = [] { return true; };
        const RunResult result = runner.run(*scenario, options);

        const PortFit fit = checkFit(scenario->ports.at(0), 0, scenario->seed,
                                     what == "speed" ? 0 : 1000, caps, limit);

        QJsonArray offline;
        for (const ValidationIssue &issue : fit.issues)
            offline.append(QJsonObject{
                {"code", issue.code}, {"field", issue.field},
                {"reason", issue.reason},
                {"recommendation", issue.recommendation}});
        QCOMPARE(offline, result.issues);
        QCOMPARE(offline.isEmpty(), what == "nothing");
        QCOMPARE(fit.streams.stream_size(), 1);
    }

    // At 1000 pps, (length + 20) * 8000 bit/s
    void rateCountsWhatIsSent_data()
    {
        QTest::addColumn<QString>("core");
        QTest::addColumn<QString>("control");
        QTest::addColumn<QString>("mode");
        QTest::addColumn<double>("fits");   // the least limit that lets it, in
        QTest::addColumn<double>("over");   // bit/s, and one that does not
        QTest::addColumn<quint64>("seed");  // 0: none

        const auto range = [](const char *mode, int min, int max) {
            return QStringLiteral(R"("len_mode":"%1","frame_len_min":%2,)"
                                  R"("frame_len_max":%3)")
                .arg(mode).arg(min).arg(max);
        };
        const auto list = [](const QList<std::pair<int, int>> &entries) {
            QStringList items;
            for (const auto &[length, weight] : entries)
                items << QStringLiteral(R"({"length":%1,"weight":%2})")
                             .arg(length).arg(weight);
            return QStringLiteral(R"("len_mode":"e_fl_list","length_list":[%1])")
                .arg(items.join(','));
        };
        const auto packets = [](int count) {
            return QStringLiteral(R"({"packets_per_sec":1000,"num_packets":%1})")
                .arg(count);
        };
        const auto bursts = [](double rate, int size) {
            return QStringLiteral(R"({"unit":"e_su_bursts","bursts_per_sec":%1,)"
                                  R"("packets_per_burst":%2})")
                .arg(rate).arg(size);
        };
        const QString one = "sequential", all = "interleaved";
        const quint64 none = 0;

        // Each frame is filled up to 64, not their mean
        QTest::newRow("short ones of a list")
            << list({{20, 1}, {124, 1}}) << packets(10) << one
            << 912000.0 << 911000.0 << none;
        QTest::newRow("short ones of a range")
            << range("e_fl_inc", 20, 108) << packets(890) << one
            << 761000.0 << 760000.0 << none;
        // The lengths start over with each turn: a short one has only the first
        QTest::newRow("the longest first")
            << range("e_fl_dec", 64, 1518) << packets(10) << one
            << 12268000.0 << 12200000.0 << none;
        QTest::newRow("a turn and a half")
            << range("e_fl_dec", 100, 199) << packets(150) << one
            << 1423000.0 << 1422000.0 << none; // the mean, 149.5, is 157.83 here
        QTest::newRow("the whole range")
            << range("e_fl_dec", 64, 1000) << packets(937) << one
            << 4416000.0 << 4410000.0 << none;
        // It goes most of a second or more, or of 18 minutes, with the longest
        QTest::newRow("a range of more than a second, the longest first")
            << range("e_fl_dec", 64, 1518) << packets(1455) << one
            << 12304000.0 << 12300000.0 << none;
        QTest::newRow("a range of more than a second, the longest last")
            << range("e_fl_inc", 64, 1518) << packets(1455) << one
            << 12304000.0 << 12300000.0 << none;
        QTest::newRow("a range of 18 minutes")
            << range("e_fl_dec", 64, 16384)
            << R"({"packets_per_sec":15,"num_packets":16321})" << one
            << 1968480.0 << 1968000.0 << none;
        // Entries of the same weight go in the order they are written
        const auto slow = [](int count) {
            return QStringLiteral(R"({"packets_per_sec":50,"num_packets":%1})")
                .arg(count);
        };
        using Entries = QList<std::pair<int, int>>;
        const auto entries = [](int length, int count) {
            return Entries(count, {length, 1});
        };
        QTest::newRow("a list of four seconds, the longest first")
            << list(entries(1518, 100) + entries(64, 100)) << slow(200) << one
            << 615200.0 << 615000.0 << none;
        QTest::newRow("a list of four seconds, the longest last")
            << list(entries(64, 100) + entries(1518, 100)) << slow(200) << one
            << 615200.0 << 615000.0 << none;
        QTest::newRow("a list cut where the longest are, and again")
            << list(entries(1518, 30) + entries(64, 70)) << slow(1030) << one
            << 615200.0 << 615000.0 << none;
        QTest::newRow("a list of less than a second")
            << list(entries(1518, 20) + entries(64, 20)) << slow(40) << one
            << 324400.0 << 324000.0 << none;
        QTest::newRow("the first of a list")
            << list({{1518, 3}, {64, 2}, {65, 2}, {66, 2}}) << packets(1) << one
            << 12304000.0 << 12300000.0 << none;
        QTest::newRow("ten frames of an imix")
            << R"("len_mode":"e_fl_imix")" << packets(10) << one
            << 3054667.0 << 3054000.0 << none;
        QTest::newRow("interleaved, the longest first")
            << range("e_fl_dec", 64, 1518) << packets(10) << all
            << 11908000.0 << 11900000.0 << none;
        QTest::newRow("random")
            << range("e_fl_random", 64, 1518) << packets(1) << one
            << 6488000.0 << 6480000.0 << none;
        quint64 seed = 1;   // whoever writes the scenario can look for one
        while (streamRandom(streamSeed(streamSeed(seed, 0), 1), 0, 0) % 1455
               != 1454)
            seed++;
        QTest::newRow("random, with a seed that was looked for")
            << range("e_fl_random", 64, 1518) << packets(1) << one
            << 12304000.0 << 12300000.0 << seed;

        // drone sends the same frames again and again: a set of 301, or a few
        const auto wireOf = [](quint64 given) { // the mean of the first set
            double bytes = 0;
            for (int i = 0; i < 301; i++)
                bytes += 84 + double(streamRandom(
                    streamSeed(streamSeed(given, 0), 1), 0, quint64(i)) % 301);
            return bytes / 301;
        };
        for (seed = 1; wireOf(seed) < 1.05 * 234; seed++) {}
        QTest::newRow("random, a set with a seed that was looked for")
            << range("e_fl_random", 64, 364) << packets(1000000) << one
            << 1.3 * 234 * 8000 << 1.04 * 234 * 8000 << seed;

        // A burst goes at top speed: one second at the limit, at most
        QTest::newRow("a burst that never ends")
            << R"("frame_len":64)" << bursts(0.001, 1000000) << one
            << 672e6 << 671e6 << none;
        QTest::newRow("a burst of a second")
            << R"("frame_len":64)" << bursts(0.5, 1000) << one
            << 672000.0 << 671000.0 << none;
        QTest::newRow("the longest burst, not their mean")
            << list({{1518, 100}, {64, 100}}) << bursts(0.1, 100) << one
            << 1230400.0 << 1230000.0 << none;
    }

    void rateCountsWhatIsSent()
    {
        QFETCH(QString, core);
        QFETCH(QString, control);
        QFETCH(QString, mode);
        QFETCH(double, fits);
        QFETCH(double, over);
        QFETCH(quint64, seed);
        const QString stream = streamOf(1, control).replace(
            R"("frame_len":64)", core);
        const auto scenario = scenarioOf({portOf(
            "127.0.0.1:1", "1", {stream},
            QStringLiteral(R"(,"transmit_mode":"%1")").arg(mode))});
        QVERIFY(scenario);
        const std::optional<quint64> given =
            seed ? std::optional<quint64>(seed) : std::nullopt;
        const auto codes = [&](double limit) {
            QStringList found;
            const PortFit fit = checkFit(scenario->ports.at(0), 0, given, 1000,
                                         pcapCapabilities(), limit);
            for (const ValidationIssue &issue : fit.issues)
                found << issue.code;
            return found;
        };

        QCOMPARE(codes(fits), QStringList());
        QCOMPARE(codes(over), QStringList{"rate_over_limit"});
    }

    // Those of an interleaved port can go out together
    void burstsOfAnInterleavedPortAddUp()
    {
        const QString burst = R"({"unit":"e_su_bursts","bursts_per_sec":0.1,)"
                              R"("packets_per_burst":600})"; // 403200 bits
        for (const char *mode : {"sequential", "interleaved"}) {
            const auto scenario = scenarioOf({portOf(
                "127.0.0.1:1", "1", {streamOf(1, burst), streamOf(2, burst)},
                QStringLiteral(R"(,"transmit_mode":"%1")").arg(mode))});
            QVERIFY(scenario);
            const PortFit fit = checkFit(scenario->ports.at(0), 0, {}, 1000,
                                         pcapCapabilities(), 672000);
            const bool together = mode == QByteArray("interleaved");
            QCOMPARE(fit.issues.size(), together ? 1 : 0);
            if (together)
                QCOMPARE(fit.issues.at(0).field, "ports[0]");
        }
    }

    // The first frame of every stream goes out at the start of each turn
    void packetsOfAnInterleavedPortGoTogether()
    {
        QStringList streams;
        for (int i = 1; i <= 100; i++)  // 123 kbit/s in all, and 1.23 Mbit at once
            streams << streamOf(i, R"({"packets_per_sec":0.1})")
                           .replace(R"("frame_len":64)", R"("frame_len":1518)");
        for (const char *mode : {"sequential", "interleaved"}) {
            const auto scenario = scenarioOf({portOf(
                "127.0.0.1:1", "1", streams,
                QStringLiteral(R"(,"transmit_mode":"%1")").arg(mode))});
            QVERIFY(scenario);
            const bool together = mode == QByteArray("interleaved");
            for (const double limit : {1230400.0, 1230000.0}) {
                const PortFit fit = checkFit(scenario->ports.at(0), 0, {}, 1000,
                                             pcapCapabilities(), limit);
                QCOMPARE(fit.issues.size(), together && limit < 1230400 ? 1 : 0);
                if (!fit.issues.isEmpty())
                    QCOMPARE(fit.issues.at(0).field, "ports[0]");
            }
        }
    }

    // An interleaved port repeats a turn, which can hold more than the rates ask
    void turnOfAnInterleavedPortIsCounted_data()
    {
        QTest::addColumn<QString>("first");
        QTest::addColumn<QString>("second");
        QTest::addColumn<bool>("exact");
        QTest::addColumn<double>("fits");
        QTest::addColumn<double>("over");

        // 100 ms: 100 frames of the first, and 2 of the second, not 1.02
        const QString fast = R"({"packets_per_sec":1000})";
        const QString slow = R"({"packets_per_sec":10.2})";
        QTest::newRow("a slow stream") << fast << slow << false
                                       << 685440.0 << 685000.0;
        QTest::newRow("a slow stream, exact rates") << fast << slow << true
                                                    << 683000.0 << 678000.0;
        // 4 bursts in 100 s, the last of them a second before the next turn
        QTest::newRow("two bursts together")
            << R"({"unit":"e_su_bursts","bursts_per_sec":0.0304,)"
               R"("packets_per_burst":600})"
            << R"({"packets_per_sec":1})" << false << 807072.0 << 807000.0;
    }

    void turnOfAnInterleavedPortIsCounted()
    {
        QFETCH(QString, first);
        QFETCH(QString, second);
        QFETCH(bool, exact);
        QFETCH(double, fits);
        QFETCH(double, over);
        const auto scenario = scenarioOf({portOf(
            "127.0.0.1:1", "1", {streamOf(1, first), streamOf(2, second)},
            QStringLiteral(R"(,"transmit_mode":"interleaved","exact_rates":%1)")
                .arg(exact ? "true" : "false"))});
        QVERIFY(scenario);
        for (const double limit : {fits, over}) {
            const PortFit fit = checkFit(scenario->ports.at(0), 0, {}, 1000,
                                         pcapCapabilities(), limit);
            QCOMPARE(fit.issues.size(), limit == fits ? 0 : 1);
            if (!fit.issues.isEmpty())
                QCOMPARE(fit.issues.at(0).code, "rate_over_limit");
        }
    }

    // What drone says of others, of another port or twice is not of the report
    void statsNobodyAskedForAreLeftOut()
    {
        FakeDrone drone;
        drone.statGuids = {1, 2, 3, 999};
        drone.tellsTooMuch = true;
        QVERIFY(drone.start());
        const auto scenario = scenarioOf({portOf(
            drone.address(), "1",
            {streamOf(1, "{}", QString(), 1), streamOf(2, "{}", QString(), 2)},
            R"(,"stream_stats":true)")});
        QVERIFY(scenario);
        RunOptions options = runOptions();
        options.ownStreamsOnly = true;

        const RunResult result =
            ScenarioRunner({{drone.address(), DroneAuth()}})
                .run(*scenario, options);

        QVERIFY2(result.code == RunCode::Ok, qPrintable(result.error.message));
        const QJsonArray stats = result.report.value("ports").toArray().at(0)
                                     .toObject().value("stream_stats").toArray();
        QList<int> guids, sent;
        for (const QJsonValue &entry : stats) {
            guids << entry.toObject().value("guid").toInt();
            sent << entry.toObject().value("tx_pkts").toInt();
        }
        QCOMPARE(guids, (QList<int>{1, 2}));
        QCOMPARE(sent, (QList<int>{100, 100}));
    }

    void manyStreamsKeepTheirReport_data()
    {
        QTest::addColumn<int>("streams");
        QTest::addColumn<bool>("signedOnes");
        QTest::addColumn<int>("others");    // guids on the port of somebody else

        QTest::newRow("more than one part") << 2500 << true << 1000;
        QTest::newRow("thousands of others") << 3 << true << 5000;
        QTest::newRow("no signature") << 3 << false << 5000;
    }

    void manyStreamsKeepTheirReport()
    {
        QFETCH(int, streams);
        QFETCH(bool, signedOnes);
        QFETCH(int, others);
        FakeDrone sender, receiver;
        QStringList list;
        QList<quint32> own;
        for (int i = 1; i <= streams; i++) {
            list << streamOf(i, "{}", QString(), signedOnes ? i : -1);
            own << quint32(i);
        }
        list << streamOf(streams + 1, "{}", QString(), // the guid of another
                         signedOnes ? 1 : -1);
        sender.statGuids = own;
        for (int i = 0; i < others; i++)
            sender.statGuids << quint32(100000 + i);
        receiver.statGuids = sender.statGuids;
        QVERIFY(sender.start());
        QVERIFY(receiver.start());
        const auto scenario = scenarioOf(
            {portOf(sender.address(), "1", list, R"(,"stream_stats":true)"),
             receivingPort(receiver.address(), "2")});
        QVERIFY(scenario);
        // All the stats of a port would not fit
        ScenarioRunner runner({{sender.address(), DroneAuth()},
                               {receiver.address(), DroneAuth()}}, 65536);
        RunOptions options = runOptions();
        options.ownStreamsOnly = true;

        const RunResult result = runner.run(*scenario, options);

        QVERIFY2(result.code == RunCode::Ok, qPrintable(result.error.message));
        const QList<quint32> expected = signedOnes ? own : QList<quint32>();
        const QJsonArray ports = result.report.value("ports").toArray();
        QCOMPARE(ports.size(), 2);
        for (int i = 0; i < 2; i++) {
            QList<quint32> reported;
            const QJsonArray stats =
                ports.at(i).toObject().value("stream_stats").toArray();
            for (const QJsonValue &entry : stats)
                reported << quint32(entry.toObject().value("guid").toInt());
            QCOMPARE(reported, expected);
        }
        for (const FakeDrone *drone : {&sender, &receiver}) {
            QCOMPARE(drone->askedGuids.isEmpty(), !signedOnes);
            for (const QList<quint32> &asked : drone->askedGuids) {
                // an empty list would ask for all
                QVERIFY(!asked.isEmpty());
                QVERIFY(asked.size() <= kGuidsPerCall);
            }
        }
    }

    // What ostinato-cli and the Controller share (runner/droneinfo.h)

    void tokenRule_data()
    {
        QTest::addColumn<QString>("host");
        QTest::addColumn<bool>("local");

        for (const char *host : {"localhost", "127.0.0.1", "127.0.0.2", "::1"})
            QTest::newRow(host) << QString(host) << true;
        for (const char *host : {"drone.example", "192.0.2.1", "0.0.0.0"})
            QTest::newRow(host) << QString(host) << false;
    }

    void tokenRule()
    {
        QFETCH(QString, host);
        QFETCH(bool, local);

        DroneAuth auth;
        auth.token = "secret";
        QCOMPARE(tokenMayGoTo(host, auth), local);
        auth.tls = true;    // and no pin: any certificate would do
        QCOMPARE(tokenMayGoTo(host, auth), local);
        auth.pinnedSha256 = "00:11";
        QCOMPARE(tokenMayGoTo(host, auth), true);
    }

    void pinText_data()
    {
        QTest::addColumn<QString>("text");
        QTest::addColumn<QByteArray>("pin");    // null: it is not one

        const QString digits = QStringLiteral("0a1B").repeated(16);
        const QByteArray pin = QByteArray("0A:1B:").repeated(16).chopped(1);
        QTest::newRow("plain") << digits << pin;
        QTest::newRow("colons") << QString::fromLatin1(pin) << pin;
        QTest::newRow("short") << digits.chopped(1) << QByteArray();
        QTest::newRow("long") << digits + '0' << QByteArray();
        QTest::newRow("notHex") << digits.chopped(1) + 'g' << QByteArray();
        QTest::newRow("spaces") << ' ' + digits << QByteArray();
        QTest::newRow("empty") << QString() << QByteArray();
    }

    void pinText()
    {
        QFETCH(QString, text);
        QFETCH(QByteArray, pin);

        const std::optional<QByteArray> read = pinFromText(text);
        QCOMPARE(read.has_value(), !pin.isNull());
        if (read)
            QCOMPARE(*read, pin);
    }

    // No more than the cap is asked about, each port once, and nothing that
    // was not asked for is listed
    void portsAreCapped()
    {
        FakeDrone drone;
        for (quint32 id = 1; id <= 300; ++id)
            drone.portIds << id << id;
        drone.extraPortIds = {9999};
        QVERIFY(drone.start());
        DroneClient client;
        QString error;
        QVERIFY2(connectTo(client, drone, {}, &error), qPrintable(error));

        QJsonObject doc;
        QVERIFY2(describePorts(client, doc, &error, kCallMs, 256),
                 qPrintable(error));

        const QJsonArray ports = doc.value("ports").toArray();
        QCOMPARE(ports.size(), 256);
        for (int i = 0; i < ports.size(); ++i)
            QCOMPARE(ports.at(i).toObject().value("id").toInt(), i + 1);
        QCOMPARE(ports.at(0).toObject().value("link").toString(), "up");
        QCOMPARE(ports.at(1).toObject().value("link").toString(), "down");
        QCOMPARE(drone.portsAsked, QList<int>({256, 256, 256}));
        QCOMPARE(doc.value("warnings").toString(),
                 "drone has more than 256 ports: the rest are left out");
    }

    // Without a cap (ostinato-cli) the list is what drone says, as before
    void portsWithoutCapAreAsDroneSays()
    {
        FakeDrone drone;
        drone.portIds = {1, 2, 2};
        drone.extraPortIds = {9};
        QVERIFY(drone.start());
        DroneClient client;
        QString error;
        QVERIFY2(connectTo(client, drone, {}, &error), qPrintable(error));

        QJsonObject doc;
        QVERIFY2(describePorts(client, doc, &error), qPrintable(error));

        QList<int> ids;
        const QJsonArray ports = doc.value("ports").toArray();
        for (const QJsonValue &port : ports)
            ids << port.toObject().value("id").toInt();
        QCOMPARE(ids, QList<int>({9, 1, 2, 2}));
        QVERIFY(!doc.contains("warnings"));
    }

    // With a pause drone did not compare the token, and only then it says for
    // how long
    void retryAfterIsOfTheLastAttempt()
    {
        FakeDrone drone;
        drone.token = "right";
        drone.pauses = {7};
        QVERIFY(drone.start());
        DroneClient client;
        QString error;

        QVERIFY(!connectTo(client, drone, "wrong", &error));
        QCOMPARE(client.errorCode(), "auth_failed");
        QVERIFY(client.retryAfterSec().has_value());
        QCOMPARE(*client.retryAfterSec(), 7u);

        QVERIFY(!connectTo(client, drone, "wrong", &error));
        QCOMPARE(client.errorCode(), "auth_failed");
        QVERIFY(!client.retryAfterSec().has_value());

        QVERIFY2(connectTo(client, drone, "right", &error), qPrintable(error));
        QCOMPARE(client.errorCode(), QString());
        QVERIFY(!client.retryAfterSec().has_value());
    }

    void anAttemptForgetsTheOneBefore()
    {
        FakeDrone drone;
        QVERIFY(drone.start(RpcTlsMode::Required));
        DroneClient client;
        DroneAddress address;
        parseAgentAddress(drone.address(), &address.host, &address.port);
        DroneAuth auth;
        auth.tls = true;
        auth.pinnedSha256 = QByteArray("00:").repeated(32).chopped(1);
        QString error;
        QVERIFY(!client.connectTo(address, auth, kCallMs, &error));
        QCOMPARE(client.errorCode(), "tls_pin_mismatch");

        QTcpServer closed;  // nobody listens on its port once it is closed
        QVERIFY(closed.listen(QHostAddress::LocalHost, 0));
        address.port = closed.serverPort();
        closed.close();
        QVERIFY(!client.connectTo(address, DroneAuth(), 2000, &error));
        QCOMPARE(client.errorCode(), "unreachable");
        QVERIFY(client.presentedSha256().isEmpty());
    }

    // Before any port is looked at: that goes drone by drone, and a slow one
    // would let the lease of the next one expire
    void adoptedLeaseIsRenewedAtOnce()
    {
        FakeDrone one, other;
        QMutex mutex;
        QStringList heard;
        const auto hear = [&](const QString &drone) {
            return [&, drone](const QByteArray &method) {
                QMutexLocker lock(&mutex);
                if (method != "checkVersion")
                    heard << drone + ' ' + method;
            };
        };
        one.heard = hear("one");
        other.heard = hear("other");
        QVERIFY(one.start());
        QVERIFY(other.start());
        const auto scenario = scenarioOf({sendingPort(one.address(), "1"),
                                          sendingPort(other.address(), "1")});
        QVERIFY(scenario);
        ScenarioRunner runner({{one.address(), DroneAuth()},
                               {other.address(), DroneAuth()}});
        RunOptions options = runOptions();
        // Not the order of the ports
        options.borrowed = {borrowed(other, 1), borrowed(one, 1)};

        const RunResult result = runner.run(*scenario, options);

        QCOMPARE(result.code, RunCode::Ok);
        QCOMPARE(heard.mid(0, 2),
                 QStringList({"other acquireLease", "one acquireLease"}));
        for (FakeDrone *drone : {&one, &other}) {
            QCOMPARE(drone->leaseCalls, QStringList({"renew", "renew"}));
            QVERIFY(drone->leasedPorts.isEmpty());
        }
        QCOMPARE(result.returned.size(), 2);
    }

    // A drone that stops answering is waited for once, not once per lease
    void severalLeasesOneMuteDrone_data()
    {
        QTest::addColumn<bool>("atTheStop");
        QTest::newRow("at the stop") << true;
        QTest::newRow("while they are given back") << false;
    }

    void severalLeasesOneMuteDrone()
    {
        QFETCH(bool, atTheStop);
        const int kWaitMs = 2000;
        FakeDrone mute, other;
        if (atTheStop)
            mute.txPolls = other.txPolls = -1;
        mute.portIds = {1, 2, 3};
        pcapPorts(mute, mute.portIds);
        pcapPorts(other, {1});
        QVERIFY(mute.start());
        QVERIFY(other.start());
        const auto scenario = scenarioOf({sendingPort(mute.address(), "1"),
                                          sendingPort(mute.address(), "2"),
                                          sendingPort(mute.address(), "3"),
                                          sendingPort(other.address(), "1")});
        QVERIFY(scenario);
        ScenarioRunner runner({{mute.address(), DroneAuth()},
                               {other.address(), DroneAuth()}});
        qint64 asked = -1;
        RunOptions options = runOptions();
        options.callTimeoutMs = kWaitMs;
        options.borrowed = {borrowed(mute, 1), borrowed(mute, 2),
                            borrowed(mute, 3)};
        options.progress = [&](const QJsonObject &) {
            if (asked >= 0)
                return;
            asked = nowMs();
            mute.change([&] {
                mute.silent["acquireLease"] = -1;
                if (atTheStop)
                    mute.silent["stopTransmit"] = -1;
            });
        };
        options.isCancelled = [&] { return atTheStop && asked >= 0; };

        const RunResult result = runner.run(*scenario, options);
        const qint64 ended = nowMs();

        QVERIFY(asked >= 0);
        QVERIFY(result.returned.isEmpty());
        QCOMPARE(mute.calls("acquireLease"), 4); // 3 adoptions and one more
        if (atTheStop) {
            QCOMPARE(result.error.code, QString("connection_lost"));
            QCOMPARE(other.stopCalls.value(0), QList<quint32>({1}));
            const qint64 took = other.stoppedAt.at(0) - asked;
            QVERIFY2(took < 2 * kWaitMs - 200,
                     qPrintable(QString::number(took)));
            QVERIFY(mute.stopCalls.isEmpty());
        } else {
            // The settle of the counters and one wait
            QCOMPARE(result.code, RunCode::Ok);
            QVERIFY2(ended - asked < 3 * kWaitMs,
                     qPrintable(QString::number(ended - asked)));
            QVERIFY(result.report.value("warnings").toString()
                        .contains("not released"));
        }
    }

    // Whoever leased the other port copied the text of the lent lease
    void ownerTextIsNotEnough()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        const auto scenario = scenarioOf({sendingPort(drone.address(), "1"),
                                          sendingPort(drone.address(), "2")});
        QVERIFY(scenario);
        ScenarioRunner runner({{drone.address(), DroneAuth()}});
        RunOptions options = runOptions();
        options.borrowed = {borrowed(drone, 1)};
        QVERIFY(!drone.lease(2).isEmpty()); // the same owner, not lent

        const RunResult result = runner.run(*scenario, options);

        QCOMPARE(result.error.code, QString("port_leased"));
        QCOMPARE(result.error.details.value("port").toString(), QString("2"));
        QCOMPARE(drone.changes, QStringList());
        QCOMPARE(returnedPorts(result), QList<quint32>({1}));
    }

    // Its expiry is what is left to stop it
    void portStillSendingIsNotGivenBack_data()
    {
        QTest::addColumn<bool>("before");
        QTest::newRow("the stop is ignored") << false;
        QTest::newRow("before the run") << true;
    }

    void portStillSendingIsNotGivenBack()
    {
        QFETCH(bool, before);
        FakeDrone drone;
        drone.txPolls = -1;
        drone.ignoresStop = true;
        if (before)
            drone.busyPorts = {1};
        QVERIFY(drone.start());
        const auto scenario = scenarioOf({sendingPort(drone.address(), "1")});
        QVERIFY(scenario);
        ScenarioRunner runner({{drone.address(), DroneAuth()}});
        RunOptions options = runOptions();
        options.timeoutMs = 1000;
        options.borrowed = {borrowed(drone, 1)};

        const RunResult result = runner.run(*scenario, options);

        QCOMPARE(result.error.code,
                 QString(before ? "port_busy" : "timeout"));
        QVERIFY(result.returned.isEmpty());
        QCOMPARE(drone.askedTtlMs, 30000u); // never given back with its own
        QVERIFY(!drone.leaseCalls.contains("release"));
        QVERIFY(drone.isLeased(1));
    }

    void lostLeaseSendsNothing_data()
    {
        QTest::addColumn<QString>("how");
        QTest::addColumn<QString>("code");
        QTest::newRow("taken away") << "taken" << "lease_expired";
        QTest::newRow("drone without leases") << "old" << "leases_unsupported";
        QTest::newRow("agent not in the scenario")
            << "stranger" << "unknown_agent";
        QTest::newRow("cancelled before") << "cancelled" << "cancelled";
    }

    void lostLeaseSendsNothing()
    {
        QFETCH(QString, how);
        QFETCH(QString, code);
        FakeDrone drone, stranger;
        drone.grantsLeases = how != "old";
        QVERIFY(drone.start());
        QVERIFY(stranger.start());
        const auto scenario = scenarioOf({sendingPort(drone.address(), "1")});
        QVERIFY(scenario);
        ScenarioRunner runner({{drone.address(), DroneAuth()},
                               {stranger.address(), DroneAuth()}});
        RunOptions options = runOptions();
        options.borrowed = {borrowed(how == "stranger" ? stranger : drone, 1),
                            borrowed(drone, 2)}; // it never gets to this one
        if (how == "taken")
            drone.breakLease(1);
        options.isCancelled = [&] { return how == "cancelled"; };

        const RunResult result = runner.run(*scenario, options);

        QCOMPARE(result.error.code, code);
        QVERIFY(result.returned.isEmpty());
        QCOMPARE(result.borrowedAsked, how == "taken" ? 1 : 0);
        QCOMPARE(drone.changes, QStringList());
        QCOMPARE(drone.calls("getPortConfig"), 0);
        QCOMPARE(stranger.connections(), 0);
        QVERIFY(!drone.leaseCalls.contains("acquire"));
    }

    void adoptedLeaseGoesBack_data()
    {
        QTest::addColumn<QString>("how");
        QTest::addColumn<QString>("code");
        QTest::newRow("finished") << "finished" << QString();
        QTest::newRow("cancelled") << "cancelled" << "cancelled";
        QTest::newRow("failed") << "failed" << "build_failed";
    }

    void adoptedLeaseGoesBack()
    {
        QFETCH(QString, how);
        QFETCH(QString, code);
        FakeDrone drone;
        if (how == "cancelled")
            drone.txPolls = -1;
        if (how == "failed")
            drone.buildError = "fake failure";
        drone.slowMs["acquireLease"] = 1000; // the term counts from before
        QVERIFY(drone.start());
        const auto scenario = scenarioOf({sendingPort(drone.address(), "1")});
        QVERIFY(scenario);
        ScenarioRunner runner({{drone.address(), DroneAuth()}});
        bool progressed = false;
        RunOptions options = runOptions();
        options.progress = [&](const QJsonObject &) { progressed = true; };
        options.isCancelled = [&] { return how == "cancelled" && progressed; };
        options.borrowed = {borrowed(drone, 1)};

        const RunResult result = runner.run(*scenario, options);

        QCOMPARE(result.error.code, code);
        QCOMPARE(result.returned.size(), 1);
        QCOMPARE(result.returned.at(0).agent, drone.address());
        QCOMPARE(result.returned.at(0).portId, 1u);
        const qint64 left = result.returned.at(0).expires.remainingTime();
        QVERIFY2(left > 20000 && left <= 29000,
                 qPrintable(QString::number(left)));
        QCOMPARE(drone.askedTtlMs, 120000u); // the last renewal
        QVERIFY(!drone.leaseCalls.contains("acquire"));
        QVERIFY(!drone.leaseCalls.contains("release"));
        QVERIFY(drone.isLeased(1));
    }

    // 49 days, as drone says: the Controller would keep it in its table
    void returnedLeaseIsNoLongerThanAsked()
    {
        FakeDrone drone;
        drone.leaseTtlMs = 0xffffffff;
        QVERIFY(drone.start());
        const auto scenario = scenarioOf({sendingPort(drone.address(), "1")});
        QVERIFY(scenario);
        ScenarioRunner runner({{drone.address(), DroneAuth()}});
        RunOptions options = runOptions();
        options.borrowed = {borrowed(drone, 1)};

        const RunResult result = runner.run(*scenario, options);

        QCOMPARE(result.error.code, QString());
        QCOMPARE(result.returned.size(), 1);
        const qint64 left = result.returned.at(0).expires.remainingTime();
        QVERIFY2(left > 100000 && left <= 120000,
                 qPrintable(QString::number(left)));
    }

    // Only the port nobody lent is asked for, and released
    void adoptedAndOwnLeases_data()
    {
        QTest::addColumn<bool>("receives");
        QTest::newRow("the lent one sends") << false;
        QTest::newRow("the lent one only receives") << true;
    }

    void adoptedAndOwnLeases()
    {
        QFETCH(bool, receives);
        FakeDrone drone;
        QVERIFY(drone.start());
        const auto scenario = scenarioOf({
            receives ? receivingPort(drone.address(), "1")
                     : sendingPort(drone.address(), "1"),
            sendingPort(drone.address(), "2")});
        QVERIFY(scenario);
        ScenarioRunner runner({{drone.address(), DroneAuth()}});
        RunOptions options = runOptions();
        options.borrowed = {borrowed(drone, 1)};

        const RunResult result = runner.run(*scenario, options);

        QCOMPARE(result.code, RunCode::Ok);
        QCOMPARE(drone.leasedPorts, QList<quint32>({2}));
        QCOMPARE(drone.leaseCalls,
                 QStringList({"renew", "acquire", "renew", "release"}));
        QCOMPARE(returnedPorts(result), QList<quint32>({1}));
        QVERIFY(drone.isLeased(1));
        QVERIFY(!drone.isLeased(2));
    }

    // The ports of the others are still ours and are stopped; that of the lost
    // one may be somebody else's
    void oneLostLeaseStillStopsTheOthers_data()
    {
        QTest::addColumn<bool>("renewalFinds");
        QTest::newRow("found before the stop") << false;
        QTest::newRow("found by a renewal") << true;
    }

    void oneLostLeaseStillStopsTheOthers()
    {
        QFETCH(bool, renewalFinds);
        FakeDrone drone;
        drone.txPolls = -1;
        drone.portIds = {1, 2, 3};
        pcapPorts(drone, drone.portIds);
        if (renewalFinds)
            drone.leaseTtlMs = 3000; // renewed each second
        QVERIFY(drone.start());
        const auto scenario = scenarioOf({sendingPort(drone.address(), "1"),
                                          sendingPort(drone.address(), "2"),
                                          sendingPort(drone.address(), "3")});
        QVERIFY(scenario);
        ScenarioRunner runner({{drone.address(), DroneAuth()}});
        bool progressed = false;
        RunOptions options = runOptions();
        options.borrowed = {borrowed(drone, 1), borrowed(drone, 3)};
        options.progress = [&](const QJsonObject &) {
            if (!progressed)
                drone.breakLease(1);
            progressed = true;
        };
        options.isCancelled = [&] { return !renewalFinds && progressed; };

        const RunResult result = runner.run(*scenario, options);

        QCOMPARE(result.code, RunCode::Refused);
        QCOMPARE(result.error.code, QString("lease_expired"));
        QVERIFY(!drone.stopCalls.isEmpty());
        for (const QList<quint32> &ports : std::as_const(drone.stopCalls))
            QCOMPARE(ports, QList<quint32>({2, 3}));
        QCOMPARE(returnedPorts(result), QList<quint32>({3}));
        QVERIFY(!drone.isLeased(2)); // its own, released
    }

    void leaseIdIsNeverReported_data()
    {
        QTest::addColumn<QString>("how");
        QTest::newRow("finished") << "finished";
        QTest::newRow("lost") << "lost";
        QTest::newRow("renewal refused") << "refused";
        QTest::newRow("not given back") << "kept";
    }

    void leaseIdIsNeverReported()
    {
        QFETCH(QString, how);
        FakeDrone drone;
        QVERIFY(drone.start());
        const auto scenario = scenarioOf({sendingPort(drone.address(), "1")});
        QVERIFY(scenario);
        ScenarioRunner runner({{drone.address(), DroneAuth()}});
        QByteArray told;
        RunOptions options = runOptions();
        options.borrowed = {borrowed(drone, 1)};
        options.progress = [&](const QJsonObject &progress) {
            told += QJsonDocument(progress).toJson();
            if (how == "lost")
                drone.breakLease(1);
            if (how == "kept")
                drone.change([&] { drone.refuseRenew = true; });
        };
        if (how == "refused")
            drone.refuseRenew = true;

        const RunResult result = runner.run(*scenario, options);

        QCOMPARE(result.code == RunCode::Ok,
                 how == "finished" || how == "kept");
        told += result.error.code.toUtf8() + result.error.message.toUtf8()
            + QJsonDocument(result.error.details).toJson()
            + QJsonDocument(result.report).toJson()
            + QJsonDocument(result.issues).toJson();
        QVERIFY2(!told.contains(FakeDrone::kFakeLeaseId), told.constData());
    }

    // One startAstf, and nothing of the streams of the port
    void astfRuns()
    {
        FakeDrone drone;
        drone.statefulPort(2);      // interleaved: a change of mode would show
        drone.astfStats[2] = connections(1000, 1000, 0);
        QVERIFY(drone.start());
        const auto scenario = scenarioOf({astfPort(drone.address(), "2")});
        QVERIFY(scenario);
        ScenarioRunner runner({{drone.address(), DroneAuth()}});
        QList<QJsonObject> seen;
        RunOptions options = runOptions();
        options.progress = [&](const QJsonObject &progress) {
            seen << progress;
        };

        const RunResult result = runner.run(*scenario, options);

        QCOMPARE(result.code, RunCode::Ok);
        QCOMPARE(drone.changes, QStringList("startAstf"));
        QVERIFY(drone.streamStatsReads.isEmpty());
        QCOMPARE(drone.astfRequests.size(), 1);
        QCOMPARE(drone.astfRequests.at(0).port_id().id(), 2u);
        QCOMPARE(drone.astfRequests.at(0).profile().SerializeAsString(),
                 scenario->ports.at(0).astf->SerializeAsString());
        QCOMPARE(drone.leasedPorts, QList<quint32>{2});
        QCOMPARE(drone.leaseCalls.last(), QString("release"));

        const QJsonObject port = firstPort(result);
        QCOMPARE(port.keys(), QStringList({"agent", "astf", "port", "role",
                                           "tx_seconds"}));
        QCOMPARE(port.value("role").toString(), QString("transmit"));
        QVERIFY(port.value("tx_seconds").toDouble() > 0);
        const QJsonObject counted{
            {"attempted", 1000}, {"established", 1000}, {"closed", 1000},
            {"errors", 0}, {"notes", ""}};
        QCOMPARE(port.value("astf").toObject(), counted);
        QVERIFY(!result.report.contains("warnings"));
        QVERIFY(!seen.isEmpty());
        QCOMPARE(seen.first().value("ports").toArray().at(0).toObject()
                     .value("astf").toObject(), counted);
    }

    // The streams of the port stay, and are no reason to refuse the run
    void portWithStreamsKeepsThem()
    {
        for (const bool replace : {false, true}) {
            FakeDrone drone;
            drone.statefulPort(1);
            drone.streamIds = {7};
            drone.trackingPorts = {1};
            QVERIFY(drone.start());
            const auto scenario =
                scenarioOf({astfPort(drone.address(), "1")});
            QVERIFY(scenario);
            ScenarioRunner runner({{drone.address(), DroneAuth()}});
            RunOptions options = runOptions();
            options.replaceStreams = replace;

            const RunResult result = runner.run(*scenario, options);

            QCOMPARE(result.code, RunCode::Ok);
            QCOMPARE(drone.changes, QStringList("startAstf"));
        }
    }

    // A drone of before, or an engine without it: nothing is changed, not even
    // the port that would send its streams
    void agentWithoutAstfRefuses()
    {
        for (const bool oldDrone : {false, true}) {
            FakeDrone drone;
            if (oldDrone) {     // it has no manifests to say it
                drone.statefulPort(2);
                drone.grantsCapabilities = false;
            }
            QVERIFY(drone.start());
            const auto scenario =
                scenarioOf({sendingPort(drone.address(), "1"),
                            astfPort(drone.address(), "2")});
            QVERIFY(scenario);
            ScenarioRunner runner({{drone.address(), DroneAuth()}});

            const RunResult result = runner.run(*scenario, runOptions());

            QCOMPARE(result.code, RunCode::Input);
            QCOMPARE(result.issues.size(), 1);
            const QJsonObject issue = result.issues.at(0).toObject();
            QCOMPARE(issue.value("code").toString(),
                     QString("unsupported_feature"));
            QCOMPARE(issue.value("field").toString(),
                     QString("ports[1].astf"));
            QCOMPARE(drone.changes, QStringList());
            QCOMPARE(drone.leaseCalls, QStringList());
        }
    }

    void cancelStopsAstf()
    {
        FakeDrone drone;
        drone.txPolls = -1;         // until it is stopped
        drone.statefulPort(1);
        drone.astfStats[1] = connections(10, 10, 0);
        QVERIFY(drone.start());
        const auto scenario = scenarioOf({astfPort(drone.address(), "1")});
        QVERIFY(scenario);
        ScenarioRunner runner({{drone.address(), DroneAuth()}});
        bool progressed = false;
        RunOptions options = runOptions();
        options.progress = [&](const QJsonObject &) { progressed = true; };
        options.isCancelled = [&] { return progressed; };

        const RunResult result = runner.run(*scenario, options);

        QCOMPARE(result.code, RunCode::Cancelled);
        QCOMPARE(drone.changes,
                 QStringList({"startAstf", "stopTransmit"}));
        QCOMPARE(drone.stopCalls, QList<QList<quint32>>{{1}});
        QCOMPARE(drone.leaseCalls.last(), QString("release"));
        QCOMPARE(firstPort(result).value("astf").toObject()
                     .value("established").toInt(), 10);
    }

    // drone keeps 'astf' until the port starts again: what it says of a port
    // that was not started is not of this run
    void astfNotStartedHasNoCounters()
    {
        FakeDrone drone;
        drone.txPolls = -1;
        drone.failuresPerStart = 0;     // of port 1, which would be warned
        drone.statefulPort(2);
        drone.astfStats[2] = connections(5, 0, 5, "of the run before");
        QVERIFY(drone.start());
        const auto scenario =
            scenarioOf({sendingPort(drone.address(), "1"),
                        astfPort(drone.address(), "2")});
        QVERIFY(scenario);
        ScenarioRunner runner({{drone.address(), DroneAuth()}});
        RunOptions options = runOptions();
        // Between one start and the next
        options.isCancelled = [&] {
            return drone.calls("startTransmit") > 0;
        };

        const RunResult result = runner.run(*scenario, options);

        QCOMPARE(result.code, RunCode::Cancelled);
        QCOMPARE(drone.calls("startAstf"), 0);
        const QJsonArray ports = result.report.value("ports").toArray();
        QCOMPARE(ports.size(), 2);
        const QJsonObject port = ports.at(1).toObject();
        QVERIFY(port.contains("astf"));
        QVERIFY(port.value("astf").isNull());
        QVERIFY(!result.report.contains("warnings"));
    }

    void failedConnectionsAreReported_data()
    {
        QTest::addColumn<bool>("told"); // drone says how they went
        QTest::addColumn<quint64>("established");
        QTest::addColumn<quint64>("errors");
        QTest::addColumn<QByteArray>("notes");
        QTest::addColumn<QString>("warning"); // after the port; empty: none

        const auto row = [](const char *name, bool told, quint64 established,
                            quint64 errors, const char *notes,
                            const char *warning) {
            QTest::newRow(name) << told << established << errors
                                << QByteArray(notes) << QString(warning);
        };
        const char *none = "no TCP connection was established";
        row("all well", true, 10, 0, "", "");
        row("errors", true, 8, 2, "2 of 10 connections were not established",
            "problems in the TCP connections: 2 of 10 connections were not "
            "established");
        row("errors without notes", true, 10, 1, "",
            "problems in the TCP connections");
        // TRex may count no error of what a firewall drops
        row("most missing, no error", true, 1, 0,
            "9 of 10 connections were not established",
            "problems in the TCP connections: 9 of 10 connections were not "
            "established");
        row("cut at the end, no error", true, 10, 0,
            "connections still open 5 s after the end were cut",
            "problems in the TCP connections: connections still open 5 s "
            "after the end were cut");
        row("none established", true, 0, 10, "refused", none);
        row("drone does not say", false, 0, 0, "", none);
    }

    // The run ends well, but a script must not take it for good
    void failedConnectionsAreReported()
    {
        QFETCH(bool, told);
        QFETCH(quint64, established);
        QFETCH(quint64, errors);
        QFETCH(QByteArray, notes);
        QFETCH(QString, warning);

        FakeDrone drone;
        drone.statefulPort(1);
        if (told)
            drone.astfStats[1] =
                connections(10, established, errors, notes.constData());
        QVERIFY(drone.start());
        const auto scenario = scenarioOf({astfPort(drone.address(), "1")});
        QVERIFY(scenario);
        ScenarioRunner runner({{drone.address(), DroneAuth()}});

        const RunResult result = runner.run(*scenario, runOptions());

        QCOMPARE(result.code, RunCode::Ok);
        QCOMPARE(firstPort(result).value("astf").isNull(), !told);
        QCOMPARE(result.report.value("warnings").toString(),
                 warning.isEmpty() ? QString()
                                   : drone.address() + " port 1: " + warning);
    }

private:
    static constexpr int kCallMs = 5000;

    static bool connectTo(DroneClient &client, const FakeDrone &drone,
                          const QByteArray &token, QString *error)
    {
        DroneAddress address;
        parseAgentAddress(drone.address(), &address.host, &address.port);
        DroneAuth auth;
        auth.token = token;
        return client.connectTo(address, auth, kCallMs, error);
    }
};

} // namespace

QTEST_GUILESS_MAIN(TestScenarioRunner)
#include "tst_scenariorunner.moc"
