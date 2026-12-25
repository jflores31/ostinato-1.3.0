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
