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

// The jobs of ostinato-controller (controller/jobmanager.h) without HTTP,
// against FakeDrone: no traffic is sent, everything stays on 127.0.0.1

#include "agentregistry.h"
#include "jobmanager.h"
#include "leasemanager.h"
#include "store.h"

#include "auditlog.h"
#include "fakedrone.h"
#include "protocolmanager.h"
#include "rpctls.h"

#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QSqlQuery>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <QWebSocket>
#include <QWebSocketServer>

#include <memory>

extern ProtocolManager *OstProtocolManager;

namespace {

const char kToken[] = "drone-token-0123456789-abcdef";
const char kOtherToken[] = "other-token-0123456789-abcdef";
const ApiKey kOperator{"0b000001", Role::Operator, {}, 0, 0, 0};
const ApiKey kAdmin{"ad000001", Role::Admin, {}, 0, 0, 0};

QByteArray readFile(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

QByteArray sha256(const QByteArray &data)
{
    return QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex();
}

// A port that sends one Ethernet stream; 'more' goes beside "stream"
QString sending(const QString &agent, const QString &port,
                const QString &more = {})
{
    return QStringLiteral(
        R"({"agent":"%1","port":"%2","streams":[{)"
        R"("stream":{"stream_id":{"id":1},)"
        R"("core":{"is_enabled":true,"frame_len":64},)"
        R"("protocol":[{"protocol_id":{"id":100},"[OstProto.mac]":{}}]}%3}]})")
        .arg(agent, port, more);
}

// A port with TCP connections in place of streams
QString connecting(const QString &agent, const QString &port)
{
    return QStringLiteral(
        R"({"agent":"%1","port":"%2","astf":{"client_net":"16.0.0.0/24",)"
        R"("server_net":"48.0.0.0/24","connections_per_sec":100,)"
        R"("duration_sec":10,"request_bytes":100,"response_bytes":1000,)"
        R"("server_port":80}})")
        .arg(agent, port);
}

QString receiving(const QString &agent, const QString &port)
{
    return QStringLiteral(R"({"agent":"%1","port":"%2","stream_stats":true})")
        .arg(agent, port);
}

QString atPps(int pps)
{
    return QStringLiteral(R"(,"rate":{"value":%1,"unit":"pps"})").arg(pps);
}

QByteArray scenarioOf(const QStringList &ports)
{
    return QStringLiteral(
        R"({"format":"ostinato-scenario","version":1,"ports":[%1]})")
        .arg(ports.join(',')).toUtf8();
}

QString codeOf(const ApiReply &reply)
{
    return reply.body.value("error").toObject().value("code").toString();
}

QString errorCodeOf(const QJsonObject &job)
{
    return job.value("error").toObject().value("code").toString();
}

// A Store, a log, the registry and the jobs of a folder of the test
struct Rig
{
    QTemporaryDir dir;
    Store store;
    AuditLog log{1024 * 1024, 0};
    std::unique_ptr<AgentRegistry> agents;
    std::unique_ptr<LeaseManager> leases;
    std::unique_ptr<JobManager> jobs;   // goes first: it gives leases back
    JobLimits limits;
    JobCaps caps;

    QString folder() const { return dir.path() + "/data"; }
    QString jobFolder(const QString &id) const
    {
        return folder() + "/jobs/" + id;
    }

    bool start()
    {
        QString error;
        AgentTimes times;
        times.beatMs = 600000;  // one beat: the copy, and no more calls
        times.connectMs = 10000;
        times.callMs = 10000;
        if (!store.open(folder(), &error)
                || !log.open(folder() + "/audit", &error))
            return fail(error);
        agents = std::make_unique<AgentRegistry>(store, log, times);
        if (!agents->load(&error))
            return fail(error);
        LeaseCaps leaseCaps;
        leaseCaps.closeMs = 100;    // the drones are in this thread
        leases = std::make_unique<LeaseManager>(log, *agents, leaseCaps);
        return restart();
    }
    // The jobs again, as after a restart of the Controller
    bool restart()
    {
        QString error;
        jobs.reset();
        jobs = std::make_unique<JobManager>(store, log, *agents, *leases,
                                            limits, caps);
        return jobs->load(&error) || fail(error);
    }

    // A lease of the key, once drone has granted it
    QString reserve(const FakeDrone &drone, int port, int ttlSec = 60,
                    const ApiKey &key = kOperator)
    {
        const QString id = ask(drone, port, ttlSec, key);
        (void)QTest::qWaitFor(
            [&] { return lease(id).value("expires").isString(); }, 20000);
        return id;
    }
    // The same, without the wait
    QString ask(const FakeDrone &drone, int port, int ttlSec = 60,
                const ApiKey &key = kOperator)
    {
        QString agent;
        const auto all = agents->list().body.value("agents").toArray();
        for (const QJsonValue &one : all)
            if (one.toObject().value("address") == drone.address())
                agent = one.toObject().value("id").toString();
        return post(agent + ':' + QString::number(port), ttlSec, key)
            .body.value("id").toString();
    }
    ApiReply post(const QString &port, int ttlSec,
                  const ApiKey &key = kOperator)
    {
        return leases->acquire(
            port, QUrlQuery("ttl_sec=" + QString::number(ttlSec)), key);
    }
    // {}: it is not in the table
    QJsonObject lease(const QString &id)
    {
        const auto all = leases->list().body.value("leases").toArray();
        for (const QJsonValue &one : all)
            if (one.toObject().value("id") == id)
                return one.toObject();
        return {};
    }
    QString leaseState(const QString &id)
    {
        return lease(id).value("state").toString();
    }
    // Whole seconds it has left
    qint64 secondsLeft(const QString &id)
    {
        return QDateTime::currentDateTimeUtc().secsTo(QDateTime::fromString(
            lease(id).value("expires").toString(), Qt::ISODate));
    }
    static bool fail(const QString &error)
    {
        qWarning("%s", qPrintable(error));
        return false;
    }

    // Registers it and waits for the copy of its ports
    QString addAgent(const FakeDrone &drone, const char *token = nullptr,
                     const QByteArray &pin = {})
    {
        QJsonObject body{{"address", drone.address()}};
        if (token)
            body["token"] = token;
        if (!pin.isEmpty())
            body["tls_pin"] = QString::fromLatin1(pin);
        const ApiReply reply = agents->add(
            QJsonDocument(body).toJson(QJsonDocument::Compact), "test");
        const QString id = reply.body.value("id").toString();
        (void)QTest::qWaitFor([this, id] {
            return !agents->ports(id).body.value("ports").toArray().isEmpty()
                || !agents->list().body.value("agents").toArray().last()
                        .toObject().value("error").isNull();
        }, 20000);
        return id;
    }

    ApiReply create(const QByteArray &body, const QString &query = {},
                    const ApiKey &key = kOperator)
    {
        return jobs->create({{}, body, QUrlQuery(query), key, {}});
    }
    // The id of a new draft
    QString draft(const QByteArray &body)
    {
        const ApiReply reply = create(body);
        if (reply.status != 201)
            qWarning("not made: %s",
                     QJsonDocument(reply.body).toJson().constData());
        return reply.body.value("id").toString();
    }
    QJsonObject job(const QString &id) const { return jobs->show(id).body; }
    QString state(const QString &id) const
    {
        return job(id).value("state").toString();
    }
    bool reaches(const QString &id, const QString &wanted)
    {
        // 2600 streams take 14 s under ASan, and three times that on a busy PC
        const bool reached = QTest::qWaitFor(
            [&] { return state(id) == wanted; }, 120000);
        if (!reached)
            qWarning("the job is %s",
                     QJsonDocument(job(id)).toJson().constData());
        return reached;
    }

    QList<QJsonObject> events(const QString &event) const
    {
        QList<QJsonObject> entries;
        const auto lines =
            readFile(folder() + "/audit/audit-000001.jsonl").split('\n');
        for (const QByteArray &line : lines) {
            const QJsonObject entry = QJsonDocument::fromJson(line).object();
            if (entry.value("event").toString() == event)
                entries += entry;
        }
        return entries;
    }
    // Nothing more can be written in the log: it is not as it was left
    bool breakLog()
    {
        QFile file(folder() + "/audit/audit-000001.jsonl");
        return file.open(QIODevice::Append) && file.write("x") == 1;
    }
    QString sql(const QString &statement)
    {
        QSqlQuery query(store.database());
        if (!query.exec(statement))
            return "failed: " + statement;
        return query.next() ? query.value(0).toString() : QString();
    }
};

// A client that watches a job
struct Watcher
{
    QWebSocket socket;
    QList<QJsonObject> messages;
    int closeCode = 0;      // 0: still open
    QString reason;

    Watcher()
    {
        QObject::connect(&socket, &QWebSocket::textMessageReceived, &socket,
                         [this](const QString &message) {
                             messages << QJsonDocument::fromJson(
                                             message.toUtf8()).object();
                         });
        QObject::connect(&socket, &QWebSocket::disconnected, &socket, [this] {
            closeCode = socket.closeCode();
            reason = socket.closeReason();
        });
    }
    // The data of each message of a type
    QList<QJsonObject> of(const char *type) const
    {
        QList<QJsonObject> data;
        for (const QJsonObject &message : messages)
            if (message.value("type") == QLatin1String(type))
                data << message.value("data").toObject();
        return data;
    }
    QStringList states() const
    {
        QStringList states;
        const auto all = of("state");
        for (const QJsonObject &job : all)
            states << job.value("state").toString();
        return states;
    }
};

// Gives the jobs the server side of a WebSocket, as HttpApi does. It goes
// before them, as HttpApi does
struct Upgrader
{
    QTcpServer server;
    QWebSocketServer upgrader{"test", QWebSocketServer::NonSecureMode};
    QList<QPointer<QTcpSocket>> accepted;
    QString key;        // a key that is in the Store: the jobs look at it

    bool start(Rig &rig)
    {
        ApiKey made;
        QString error;
        if (!createKey(rig.store, rig.log, Role::Viewer, "test", 1, &made,
                       &error))
            return Rig::fail(error);
        key = made.id;
        QObject::connect(&server, &QTcpServer::pendingConnectionAvailable,
                         &server, [this] {
            while (QTcpSocket *socket = server.nextPendingConnection()) {
                accepted << socket;
                upgrader.handleConnection(socket);
            }
        });
        return server.listen(QHostAddress::LocalHost, 0);
    }
    QUrl url() const
    {
        return QUrl(QStringLiteral("ws://127.0.0.1:%1/")
                        .arg(server.serverPort()));
    }
    // The next one that has asked watches the job
    bool give(Rig &rig, const QString &job)
    {
        if (!QTest::qWaitFor([this] { return upgrader.hasPendingConnections(); },
                             20000))
            return false;
        std::unique_ptr<QWebSocket> socket(upgrader.nextPendingConnection());
        QTcpSocket *tcp = nullptr;
        for (const QPointer<QTcpSocket> &one : std::as_const(accepted))
            if (one && one->peerPort() == socket->peerPort())
                tcp = one;
        if (!tcp)
            return false;
        rig.jobs->listen(std::move(socket), tcp, job, key);
        return true;
    }
    bool watch(Rig &rig, Watcher &watcher, const QString &job)
    {
        watcher.socket.open(url());
        return give(rig, job);
    }
    // One that asks and never reads
    bool watch(Rig &rig, QTcpSocket &silent, const QString &job)
    {
        silent.setReadBufferSize(1);
        silent.connectToHost("127.0.0.1", server.serverPort());
        silent.write("GET / HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\n"
                     "Connection: Upgrade\r\n"
                     "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
                     "Sec-WebSocket-Version: 13\r\n\r\n");
        return give(rig, job);
    }
};

} // namespace

class TestJobManager : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        // Links the protocols: a scenario names them
        OstProtocolManager = new ProtocolManager();
    }

    void jobRunsToItsReport()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        rig.addAgent(drone);
        const QByteArray body = scenarioOf({sending(drone.address(), "1")});

        const ApiReply made = rig.create(body);
        QVERIFY2(made.status == 201,
                 QJsonDocument(made.body).toJson().constData());
        const QString id = made.body.value("id").toString();
        QCOMPARE(made.body.value("state").toString(), "draft");
        QCOMPARE(made.body.value("created_by").toString(), kOperator.id);
        QVERIFY(made.body.value("created_at").toString().endsWith('Z'));
        QVERIFY(made.body.value("started_at").isNull());
        QVERIFY(made.body.value("ended_at").isNull());
        QVERIFY(made.body.value("error").isNull());
        QCOMPARE(made.body.value("stop_requested").toBool(true), false);
        QCOMPARE(made.body.value("scenario_sha256").toString(), sha256(body));
        QCOMPARE(made.body.value("options").toObject(),
                 (QJsonObject{{"timeout_sec", 300}, {"replace_streams", false},
                              {"override_limits", false}}));
        QCOMPARE(readFile(rig.jobFolder(id) + "/scenario.json"), body);
        QVERIFY(drone.changes.isEmpty());

        QCOMPARE(rig.jobs->start(id, kOperator).status, 202);
        QVERIFY(rig.reaches(id, "completed"));
        const QJsonObject job = rig.job(id);
        QVERIFY(job.value("started_at").toString().endsWith('Z'));
        QVERIFY(job.value("ended_at").toString().endsWith('Z'));
        QVERIFY(job.value("error").isNull());

        const ApiReply report = rig.jobs->report(id);
        QCOMPARE(report.status, 200);
        const QJsonObject port =
            report.body.value("ports").toArray().at(0).toObject();
        QCOMPARE(port.value("tx_pkts").toInt(), 100);
        const QByteArray file = readFile(rig.jobFolder(id) + "/report.json");
        QCOMPARE(QJsonDocument::fromJson(file).object(), report.body);
        const QJsonArray files =
            rig.jobs->artifacts(id).body.value("artifacts").toArray();
        QCOMPARE(files.size(), 2);
        QCOMPARE(files.at(0).toObject().value("name").toString(),
                 "scenario.json");
        QCOMPARE(files.at(1).toObject(),
                 (QJsonObject{{"name", "report.json"}, {"bytes", file.size()},
                              {"sha256", QString(sha256(file))}}));

        QVERIFY(drone.leaseCalls.contains("release"));
        QCOMPARE(drone.leaseOwner, "controller job " + id.left(8));
        for (const char *event : {"job_created", "job_started", "job_ended"}) {
            const auto entries = rig.events(event);
            QCOMPARE(entries.size(), 1);
            QCOMPARE(entries.at(0).value("job").toString(), id);
            QCOMPARE(entries.at(0).value("by").toString(), kOperator.id);
            QCOMPARE(entries.at(0).value("sha256").toString(), sha256(body));
            QCOMPARE(entries.at(0).value("override_limits").toBool(true),
                     false);
            QCOMPARE(entries.at(0).value("ports").toArray(),
                     (QJsonArray{QJsonObject{{"agent", drone.address()},
                                             {"port", "1"}}}));
        }
        QCOMPARE(rig.events("job_ended").at(0).value("result").toString(),
                 "completed");
        const ApiReply again = rig.jobs->start(id, kOperator);
        QCOMPARE(again.status, 409);
        QCOMPARE(codeOf(again), "job_finished");
    }

    void twoJobsSamePortSecondGets409_data()
    {
        QTest::addColumn<QStringList>("first");
        QTest::addColumn<QStringList>("second");

        QTest::newRow("bothSend")
            << QStringList{"send 1"} << QStringList{"send 1"};
        QTest::newRow("bothReceive")
            << QStringList{"send 1", "receive 2"}
            << QStringList{"send 3", "receive 2"};
        QTest::newRow("nameAndNumber")
            << QStringList{"send eth-fake0"} << QStringList{"send 1"};
    }

    void twoJobsSamePortSecondGets409()
    {
        QFETCH(QStringList, first);
        QFETCH(QStringList, second);

        FakeDrone drone;
        drone.portIds = {1, 2, 3};
        drone.txPolls = -1;     // until it is stopped
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        rig.addAgent(drone);
        const auto scenario = [&drone](const QStringList &ports) {
            QStringList list;
            for (const QString &port : ports) {
                const QString name = port.section(' ', 1);
                list << (port.startsWith("send")
                             ? sending(drone.address(), name)
                             : receiving(drone.address(), name));
            }
            return scenarioOf(list);
        };
        const QString one = rig.draft(scenario(first));
        const QString two = rig.draft(scenario(second));

        QCOMPARE(rig.jobs->start(one, kOperator).status, 202);
        QVERIFY(rig.reaches(one, "running"));
        const ApiReply refused = rig.jobs->start(two, kOperator);
        QCOMPARE(refused.status, 409);
        QCOMPARE(codeOf(refused), "port_in_use");
        QCOMPARE(refused.body.value("error").toObject().value("job")
                     .toString(), one);
        QCOMPARE(rig.state(two), "draft");
        QCOMPARE(rig.events("job_started").size(), 1);

        QTRY_VERIFY_WITH_TIMEOUT(
            !rig.jobs->stats(one).body.value("ports").toArray().isEmpty(),
            20000);
        QCOMPARE(rig.jobs->stop(one, kOperator).status, 202);
        QVERIFY(rig.reaches(one, "cancelled"));
        QVERIFY(rig.jobs->stats(one).body.value("ports").isNull());
    }

    void leasedByOthersFailsWithTheOwner()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        rig.addAgent(drone);
        const QString id =
            rig.draft(scenarioOf({sending(drone.address(), "1")}));
        drone.change([&drone] { drone.holders[1] = "ana"; });

        QCOMPARE(rig.jobs->start(id, kOperator).status, 202);
        QVERIFY(rig.reaches(id, "failed"));
        const QJsonObject error = rig.job(id).value("error").toObject();
        QCOMPARE(error.value("code").toString(), "port_leased");
        QVERIFY(error.value("message").toString().contains("ana"));
        QCOMPARE(error.value("agent").toString(), drone.address());
        QVERIFY(drone.changes.isEmpty());
        QCOMPARE(rig.events("job_ended").size(), 1);
        QCOMPARE(rig.events("job_ended").at(0).value("result").toString(),
                 "failed");
        QCOMPARE(rig.events("job_ended").at(0).value("code").toString(),
                 "port_leased");
        QCOMPARE(rig.jobs->report(id).status, 404);
    }

    void stopTwice()
    {
        FakeDrone drone;
        drone.txPolls = -1;
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        rig.addAgent(drone);
        const QString id =
            rig.draft(scenarioOf({sending(drone.address(), "1")}));
        QCOMPARE(rig.jobs->start(id, kOperator).status, 202);
        QVERIFY(rig.reaches(id, "running"));
        QTRY_VERIFY_WITH_TIMEOUT(drone.calls("startTransmit") == 1, 20000);

        const ApiReply stopped = rig.jobs->stop(id, kAdmin);
        QCOMPARE(stopped.status, 202);
        QCOMPARE(stopped.body.value("stop_requested").toBool(), true);
        QCOMPARE(rig.jobs->stop(id, kOperator).status, 202);
        QVERIFY(rig.reaches(id, "cancelled"));
        const ApiReply after = rig.jobs->stop(id, kOperator);
        QCOMPARE(after.status, 202);
        QCOMPARE(after.body.value("state").toString(), "cancelled");
        QCOMPARE(after.body.value("stop_requested").toBool(), true);
        QCOMPARE(rig.events("job_stop_requested").size(), 1);
        QCOMPARE(rig.events("job_stop_requested").at(0).value("by")
                     .toString(), kAdmin.id);
        QCOMPARE(drone.stopCalls.size(), 1);
        // Stopped while it sent: what it sent is told
        QCOMPARE(rig.jobs->report(id).status, 200);
    }

    void stopBeforeTheStartSendsNothing()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        rig.addAgent(drone);
        const QString id =
            rig.draft(scenarioOf({sending(drone.address(), "1")}));

        const ApiReply stopped = rig.jobs->stop(id, kOperator);
        QCOMPARE(stopped.status, 202);
        QCOMPARE(stopped.body.value("state").toString(), "cancelled");
        QVERIFY(!stopped.body.value("ended_at").isNull());
        const ApiReply started = rig.jobs->start(id, kOperator);
        QCOMPARE(started.status, 409);
        QCOMPARE(codeOf(started), "job_finished");
        QVERIFY(drone.changes.isEmpty());
        QCOMPARE(rig.events("job_started").size(), 0);
    }

    void startTwice()
    {
        FakeDrone drone;
        drone.txPolls = -1;
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        rig.addAgent(drone);
        const QString id =
            rig.draft(scenarioOf({sending(drone.address(), "1")}));

        QCOMPARE(rig.jobs->start(id, kOperator).status, 202);
        const ApiReply again = rig.jobs->start(id, kOperator);
        QCOMPARE(again.status, 202);
        QCOMPARE(again.body.value("id").toString(), id);
        QTRY_VERIFY_WITH_TIMEOUT(drone.calls("startTransmit") == 1, 20000);
        QCOMPARE(rig.events("job_started").size(), 1);
        QCOMPARE(rig.jobs->stop(id, kOperator).status, 202);
        QVERIFY(rig.reaches(id, "cancelled"));
        QCOMPARE(drone.calls("startTransmit"), 1);
    }

    void droneGoneFailsTheJob()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        drone.txPolls = -1;
        drone.dropWhileTransmitting = true;
        Rig rig;
        QVERIFY(rig.start());
        rig.addAgent(drone);
        const QString id =
            rig.draft(scenarioOf({sending(drone.address(), "1")}));

        QCOMPARE(rig.jobs->start(id, kOperator).status, 202);
        QVERIFY(rig.reaches(id, "failed"));
        QCOMPARE(errorCodeOf(rig.job(id)), "connection_lost");
        QCOMPARE(rig.events("job_ended").size(), 1);
    }

    void restartMarksRunningJobsLost()
    {
        Rig rig;
        QVERIFY(rig.start());
        FakeDrone drone;
        QVERIFY(drone.start());
        rig.addAgent(drone);
        const QString id =
            rig.draft(scenarioOf({sending(drone.address(), "1")}));
        // As a Controller that died while it ran left it
        rig.sql("UPDATE jobs SET state = 'running', started = 1, "
                "started_by = '0b000001'");
        // Without the log nothing is marked, or its end would never be told
        AuditLog closed;
        JobManager silent(rig.store, closed, *rig.agents, *rig.leases);
        QString error;
        QVERIFY(!silent.load(&error));
        QVERIFY(!error.isEmpty());
        QCOMPARE(rig.sql("SELECT state FROM jobs"), "running");

        QVERIFY(rig.restart());
        QCOMPARE(rig.state(id), "lost");
        QVERIFY(!rig.job(id).value("ended_at").isNull());
        QCOMPARE(rig.events("job_ended").size(), 1);
        const QJsonObject entry = rig.events("job_ended").at(0);
        QCOMPARE(entry.value("job").toString(), id);
        QCOMPARE(entry.value("result").toString(), "lost");
        QCOMPARE(entry.value("by").toString(), kOperator.id);
        QCOMPARE(rig.jobs->start(id, kOperator).status, 409);
        QVERIFY(rig.restart());
        QCOMPARE(rig.events("job_ended").size(), 1);
    }

    void closingStopsTheTraffic()
    {
        FakeDrone drone;
        drone.txPolls = -1;
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        rig.addAgent(drone);
        const QString id =
            rig.draft(scenarioOf({sending(drone.address(), "1")}));
        const QString later =
            rig.draft(scenarioOf({sending(drone.address(), "2")}));
        QCOMPARE(rig.jobs->start(id, kOperator).status, 202);
        QTRY_VERIFY_WITH_TIMEOUT(drone.calls("startTransmit") == 1, 20000);

        rig.jobs->close();  // no event loop: it does not count on signals
        QCOMPARE(rig.state(id), "cancelled");
        QVERIFY(drone.changes.contains("stopTransmit"));
        QVERIFY(drone.leaseCalls.contains("release"));
        QCOMPARE(rig.events("job_ended").size(), 1);
        QCOMPARE(rig.jobs->report(id).status, 200);
        const ApiReply refused = rig.jobs->start(later, kOperator);
        QCOMPARE(refused.status, 503);
        QCOMPARE(codeOf(refused), "closing");
    }

    void closingDoesNotHang()
    {
        FakeDrone drone;
        drone.portIds = {1, 2, 3};
        QVERIFY(drone.start());
        Rig rig;
        rig.caps.closeMs = 2000;
        QVERIFY(rig.start());
        rig.addAgent(drone);
        QStringList ids;
        for (const char *port : {"1", "2", "3"})
            ids << rig.draft(scenarioOf({sending(drone.address(), port)}));
        const int before = drone.calls("getPortConfig");
        drone.change([&drone] { drone.silent["getPortConfig"] = -1; });
        for (const QString &id : std::as_const(ids))
            QCOMPARE(rig.jobs->start(id, kOperator).status, 202);
        QTRY_VERIFY_WITH_TIMEOUT(
            drone.calls("getPortConfig") == before + 3, 20000);

        QElapsedTimer timer;
        timer.start();
        rig.jobs->close();
        // Once for all, not once for each; a call waits 20 s
        QVERIFY2(timer.elapsed() < 5000,
                 QByteArray::number(timer.elapsed()).constData());
        for (const QString &id : std::as_const(ids))
            QCOMPARE(rig.state(id), "lost");
        const auto ended = rig.events("job_ended");
        QCOMPARE(ended.size(), 3);
        QCOMPARE(ended.at(0).value("result").toString(), "lost");
    }

    void seventeenthJobGets429()
    {
        QCOMPARE(JobCaps().running, 16);
        FakeDrone drone;
        for (quint32 id = 1; id <= 17; ++id)
            drone.portIds << id;
        QVERIFY(drone.start());
        Rig rig;
        rig.caps.closeMs = 100;
        QVERIFY(rig.start());
        rig.addAgent(drone);
        QStringList ids;
        for (int port = 1; port <= 17; ++port)
            ids << rig.draft(scenarioOf(
                {sending(drone.address(), QString::number(port))}));
        drone.change([&drone] { drone.silent["getPortConfig"] = -1; });
        for (int i = 0; i < 16; ++i)
            QCOMPARE(rig.jobs->start(ids.at(i), kOperator).status, 202);

        const ApiReply refused = rig.jobs->start(ids.at(16), kOperator);
        QCOMPARE(refused.status, 429);
        QCOMPARE(codeOf(refused), "too_many_jobs");
        QCOMPARE(rig.state(ids.at(16)), "draft");
        QCOMPARE(rig.events("job_started").size(), 16);
    }

    void refusedTokenIsNotSentAgain()
    {
        FakeDrone drone;
        drone.token = kToken;
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        rig.addAgent(drone, kOtherToken);
        QTRY_COMPARE_WITH_TIMEOUT(
            rig.agents->list().body.value("agents").toArray().at(0).toObject()
                .value("error").toObject().value("code").toString(),
            "auth_failed", 20000);
        const ApiReply made =
            rig.create(scenarioOf({sending(drone.address(), "1")}));
        QCOMPARE(made.status, 201);
        QVERIFY(!made.body.value("warnings").toArray().isEmpty());
        const qsizetype sent = drone.tokensSent().size();

        const ApiReply refused =
            rig.jobs->start(made.body.value("id").toString(), kOperator);
        QCOMPARE(refused.status, 409);
        QCOMPARE(codeOf(refused), "agent_refused_token");
        QTest::qWait(200);
        QCOMPARE(drone.tokensSent().size(), sent);
        QCOMPARE(rig.events("job_started").size(), 0);
    }

    void scenarioChangedOnDiskIsNotStarted()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        rig.addAgent(drone);
        const QByteArray body = scenarioOf({sending(drone.address(), "1")});
        const QString id = rig.draft(body);
        QFile file(rig.jobFolder(id) + "/scenario.json");
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(scenarioOf({sending(drone.address(), "2")})) > 0,
                 true);
        file.close();

        const ApiReply refused = rig.jobs->start(id, kOperator);
        QCOMPARE(refused.status, 409);
        QCOMPARE(codeOf(refused), "scenario_changed");
        QCOMPARE(rig.events("job_started").size(), 0);
        QVERIFY(drone.changes.isEmpty());
    }

    void stopWorksWithoutTheLog()
    {
        FakeDrone drone;
        drone.txPolls = -1;
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        rig.addAgent(drone);
        const QString id =
            rig.draft(scenarioOf({sending(drone.address(), "1")}));
        QCOMPARE(rig.jobs->start(id, kOperator).status, 202);
        QTRY_VERIFY_WITH_TIMEOUT(drone.calls("startTransmit") == 1, 20000);
        QVERIFY(rig.breakLog());

        QCOMPARE(rig.jobs->stop(id, kOperator).status, 202);
        QVERIFY(rig.reaches(id, "cancelled"));
        QVERIFY(drone.changes.contains("stopTransmit"));
    }

    void overrideIsLogged()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        Rig rig;
        rig.limits.maxRateMbps = 1;
        QVERIFY(rig.start());
        rig.addAgent(drone);
        const QByteArray body =
            scenarioOf({sending(drone.address(), "1", atPps(100000))});

        QCOMPARE(codeOf(rig.create(body)), "rate_over_limit");
        QCOMPARE(rig.create(body, "override_limits=true").status, 403);
        const ApiReply made =
            rig.create(body, "override_limits=true", kAdmin);
        QCOMPARE(made.status, 201);
        const QString id = made.body.value("id").toString();
        const ApiReply refused = rig.jobs->start(id, kOperator);
        QCOMPARE(refused.status, 403);
        QCOMPARE(codeOf(refused), "forbidden");
        QCOMPARE(rig.jobs->start(id, kAdmin).status, 202);
        QVERIFY(rig.reaches(id, "completed"));  // no limit for the runner
        for (const char *event : {"job_created", "job_started", "job_ended"}) {
            QCOMPARE(rig.events(event).size(), 1);
            QCOMPARE(rig.events(event).at(0).value("override_limits")
                         .toBool(), true);
            QCOMPARE(rig.events(event).at(0).value("by").toString(),
                     kAdmin.id);
        }
    }

    // How much TCP will send is not known before: with a limit of rate, the
    // one of a new installation, only an admin starts it
    void astfIsNotRateLimited()
    {
        FakeDrone drone;
        drone.statefulPort(1);
        OstProto::AstfStats counted;
        counted.set_attempted(10);
        counted.set_established(10);
        drone.astfStats[1] = counted;
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        rig.addAgent(drone);
        const QByteArray body = scenarioOf({connecting(drone.address(), "1")});

        const ApiReply refused = rig.create(body);
        QCOMPARE(refused.status, 422);
        const QJsonArray issues = refused.body.value("error").toObject()
                                      .value("issues").toArray();
        QCOMPARE(issues.size(), 1);
        const QJsonObject issue = issues.at(0).toObject();
        QCOMPARE(issue.value("code").toString(), "rate_unknown");
        QCOMPARE(issue.value("field").toString(), "ports[0].astf");
        QVERIFY(issue.value("recommendation").toString()
                    .contains("override_limits"));
        QVERIFY(issue.value("recommendation").toString().contains("admin"));
        QCOMPARE(rig.create(body, "override_limits=true").status, 403);

        const ApiReply made =
            rig.create(body, "override_limits=true", kAdmin);
        QCOMPARE(made.status, 201);
        const QString id = made.body.value("id").toString();
        QCOMPARE(rig.jobs->start(id, kAdmin).status, 202);
        QVERIFY(rig.reaches(id, "completed"));
        QCOMPARE(drone.changes, QStringList("startAstf"));
        const QJsonObject port = rig.jobs->report(id).body.value("ports")
                                     .toArray().at(0).toObject();
        QCOMPARE(port.value("astf").toObject().value("established").toInt(),
                 10);
    }

    // What a restart with lower limits finds already made
    void limitsAreCheckedAgainAtStart()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        rig.addAgent(drone);
        // 336 Mbit/s on the wire
        const QString id = rig.draft(
            scenarioOf({sending(drone.address(), "1", atPps(500000))}));

        rig.limits.maxDurationSec = 100;
        QVERIFY(rig.restart());
        const ApiReply refused = rig.jobs->start(id, kOperator);
        QCOMPARE(refused.status, 422);
        QCOMPARE(codeOf(refused), "duration_over_limit");
        QCOMPARE(rig.events("job_started").size(), 0);

        rig.limits.maxDurationSec = 3600;
        rig.limits.maxRateMbps = 100;
        QVERIFY(rig.restart());
        QCOMPARE(rig.jobs->start(id, kOperator).status, 202);
        QVERIFY(rig.reaches(id, "failed"));
        QVERIFY(rig.job(id).value("issues").toArray().at(0).toObject()
                    .value("code").toString() == "rate_over_limit");
        QVERIFY(drone.changes.isEmpty());
    }

    void listIsPagedNewestFirst()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        rig.addAgent(drone);
        QStringList made;
        for (int i = 0; i < 5; ++i)
            made.prepend(
                rig.draft(scenarioOf({sending(drone.address(), "1")})));
        const auto ids = [&rig](const QString &query) {
            QStringList list;
            const ApiReply reply = rig.jobs->list(QUrlQuery(query));
            const QJsonArray jobs = reply.body.value("jobs").toArray();
            for (const QJsonValue &job : jobs)
                list << job.toObject().value("id").toString();
            return list;
        };

        QCOMPARE(ids({}), made);
        QCOMPARE(ids("limit=2"), made.mid(0, 2));
        QCOMPARE(ids("limit=2&before=" + made.at(1)), made.mid(2, 2));
        QCOMPARE(ids("before=" + made.at(4)), QStringList());
        const QJsonObject first = rig.jobs->list({}).body.value("jobs")
                                      .toArray().at(0).toObject();
        QVERIFY(first.contains("error") && !first.contains("issues")
                && !first.contains("warnings"));
        for (const char *bad : {"limit=0", "limit=101", "limit=x", "limit="})
            QCOMPARE(rig.jobs->list(QUrlQuery(bad)).status, 400);
        QCOMPARE(rig.jobs->list(QUrlQuery("before=nothing")).status, 404);
    }

    void deleteLeavesOtherFiles()
    {
        FakeDrone drone;
        drone.txPolls = -1;
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        const QString agent = rig.addAgent(drone);
        const QByteArray body = scenarioOf({sending(drone.address(), "1")});
        const QString id = rig.draft(body);
        const QString other = rig.draft(body);
        QVERIFY(!rig.jobs->usesAgent(agent));
        QCOMPARE(rig.jobs->start(id, kOperator).status, 202);
        QVERIFY(rig.jobs->usesAgent(agent));
        QTRY_VERIFY_WITH_TIMEOUT(drone.calls("startTransmit") == 1, 20000);
        const ApiReply running = rig.jobs->remove(id, kAdmin);
        QCOMPARE(running.status, 409);
        QCOMPARE(codeOf(running), "job_running");
        QCOMPARE(rig.jobs->stop(id, kOperator).status, 202);
        QVERIFY(rig.reaches(id, "cancelled"));
        QVERIFY(!rig.jobs->usesAgent(agent));

        QFile notes(rig.jobFolder(id) + "/notes.txt");
        QVERIFY(notes.open(QIODevice::WriteOnly));
        notes.close();
        QCOMPARE(rig.jobs->remove(id, kAdmin).status, 204);
        QCOMPARE(QDir(rig.jobFolder(id)).entryList(QDir::Files),
                 QStringList{"notes.txt"});
        QCOMPARE(rig.jobs->show(id).status, 404);
        QCOMPARE(rig.jobs->remove(other, kAdmin).status, 204);
        QVERIFY(!QDir(rig.jobFolder(other)).exists());
        QCOMPARE(rig.events("job_deleted").size(), 2);
    }

    void reportThatCannotBeWrittenKeepsTheResult()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        rig.addAgent(drone);
        const QString id =
            rig.draft(scenarioOf({sending(drone.address(), "1")}));
        QVERIFY(QDir().mkdir(rig.jobFolder(id) + "/report.json"));

        QCOMPARE(rig.jobs->start(id, kOperator).status, 202);
        QVERIFY(rig.reaches(id, "completed"));
        QCOMPARE(rig.jobs->report(id).status, 404);
        QCOMPARE(rig.jobs->artifacts(id).body.value("artifacts").toArray()
                     .size(), 1);
        QVERIFY(QJsonDocument(rig.job(id).value("warnings").toArray())
                    .toJson().contains("report"));
    }

    // A summary if it does not fit in an answer, and only that if it is larger
    // than what is kept
    void largeReportHasASummary_data()
    {
        QTest::addColumn<qint64>("kept");
        QTest::addColumn<QStringList>("files");

        QTest::newRow("kept") << qint64(16 * 1024 * 1024)
            << QStringList{"scenario.json", "report.json", "summary.json"};
        QTest::newRow("too large") << qint64(1024 * 1024)
            << QStringList{"scenario.json", "summary.json"};
    }

    void largeReportHasASummary()
    {
        QFETCH(qint64, kept);
        QFETCH(QStringList, files);
        FakeDrone drone;
        drone.sequences = true;
        QStringList streams;
        for (int i = 1; i <= 2600; i++) {
            drone.statGuids << quint32(i);
            streams << QStringLiteral(
                R"({"stream":{"stream_id":{"id":%1},)"
                R"("core":{"is_enabled":true,"frame_len":64},"protocol":[)"
                R"({"protocol_id":{"id":100},"[OstProto.mac]":{}},)"
                R"({"protocol_id":{"id":105},"[OstProto.sign]":)"
                R"({"stream_guid":%1}}]}})").arg(i);
        }
        drone.latency.set_latency_samples(1000);
        drone.latency.set_latency_min(1000000);
        drone.latency.set_latency_max(2000000);
        drone.latency.set_latency_stddev(1234.5);
        QVERIFY(drone.start());
        Rig rig;
        rig.caps.reportBytes = kept;
        QVERIFY(rig.start());
        rig.addAgent(drone);
        const QString id = rig.draft(scenarioOf({QStringLiteral(
            R"({"agent":"%1","port":"1","stream_stats":true,"streams":[%2]})")
                .arg(drone.address(), streams.join(','))}));

        QCOMPARE(rig.jobs->start(id, kOperator).status, 202);
        QVERIFY(rig.reaches(id, "completed"));
        QStringList names;
        const QJsonArray artifacts =
            rig.jobs->artifacts(id).body.value("artifacts").toArray();
        for (const QJsonValue &file : artifacts)
            names << file.toObject().value("name").toString();
        QCOMPARE(names, files);
        const ApiReply report = rig.jobs->report(id);
        QCOMPARE(report.status, 200);
        const QJsonObject port =
            report.body.value("ports").toArray().at(0).toObject();
        QCOMPARE(port.value("tx_pkts").toInt(), 100);
        QVERIFY(!port.contains("stream_stats"));
        QVERIFY(report.body.value("warnings").toString().contains("left out"));
    }

    // The files of a job are counted once it has ended: many small drafts could
    // fill the disk with their reports
    void fullStorageStartsNothing()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        const QByteArray body = scenarioOf({sending(drone.address(), "1")});
        Rig rig;
        rig.limits.maxStorageBytes = 2 * body.size();
        QVERIFY(rig.start());
        rig.addAgent(drone);
        const QString one = rig.draft(body);
        const QString two = rig.draft(body);
        QCOMPARE(rig.jobs->start(one, kOperator).status, 202);
        QVERIFY(rig.reaches(one, "completed"));

        const ApiReply refused = rig.jobs->start(two, kOperator);
        QCOMPARE(refused.status, 507);
        QCOMPARE(codeOf(refused), "storage_full");
        QCOMPARE(rig.state(two), "draft");
        QCOMPARE(rig.events("job_started").size(), 1);
        QCOMPARE(rig.jobs->remove(one, kAdmin).status, 204);
        QCOMPARE(rig.jobs->start(two, kOperator).status, 202);
        QVERIFY(rig.reaches(two, "completed"));
    }

    // Between job_started and the thread: nothing is sent, and it has its end
    void databaseFailureSendsNothing()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        const QString agent = rig.addAgent(drone);
        const QString id =
            rig.draft(scenarioOf({sending(drone.address(), "1")}));
        QCOMPARE(rig.sql("CREATE TRIGGER broken BEFORE UPDATE ON jobs "
                         "BEGIN SELECT RAISE(ABORT, 'broken'); END"),
                 QString());

        const ApiReply failed = rig.jobs->start(id, kOperator);
        QCOMPARE(failed.status, 500);
        QCOMPARE(codeOf(failed), "internal");
        QVERIFY(!rig.jobs->usesAgent(agent));
        QCOMPARE(rig.state(id), "draft");
        QCOMPARE(rig.events("job_started").size(), 1);
        QCOMPARE(rig.events("job_ended").size(), 1);
        QCOMPARE(rig.events("job_ended").at(0).value("result").toString(),
                 "failed");
        QVERIFY(drone.changes.isEmpty() && drone.leaseCalls.isEmpty());

        QCOMPARE(rig.sql("DROP TRIGGER broken"), QString());
        QCOMPARE(rig.jobs->start(id, kOperator).status, 202);
        QVERIFY(rig.reaches(id, "completed"));
    }

    void endThatCannotBeStoredIsLost()
    {
        FakeDrone drone;
        drone.txPolls = -1;
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        rig.addAgent(drone);
        const QString id =
            rig.draft(scenarioOf({sending(drone.address(), "1")}));
        QCOMPARE(rig.jobs->start(id, kOperator).status, 202);
        QTRY_VERIFY_WITH_TIMEOUT(drone.calls("startTransmit") == 1, 20000);
        QCOMPARE(rig.sql("CREATE TRIGGER broken BEFORE UPDATE ON jobs "
                         "BEGIN SELECT RAISE(ABORT, 'broken'); END"),
                 QString());

        QCOMPARE(rig.jobs->stop(id, kOperator).status, 202);
        QVERIFY(rig.reaches(id, "lost"));
        QVERIFY(drone.changes.contains("stopTransmit"));
        QCOMPARE(rig.events("job_ended").size(), 1);
        QCOMPARE(rig.events("job_ended").at(0).value("result").toString(),
                 "cancelled");
        QCOMPARE(rig.jobs->start(id, kOperator).status, 409);
        QCOMPARE(rig.sql("DROP TRIGGER broken"), QString());
        QVERIFY(rig.restart());
        QCOMPARE(rig.sql("SELECT state FROM jobs"), "lost");
        // The first one has how it ended: the other one says where it is from
        QCOMPARE(rig.events("job_ended").size(), 2);
        QCOMPARE(rig.events("job_ended").at(0).value("code").toString(),
                 "cancelled");
        QCOMPARE(rig.events("job_ended").at(1).value("result").toString(),
                 "lost");
        QCOMPARE(rig.events("job_ended").at(1).value("code").toString(),
                 "found_at_start");
        QCOMPARE(rig.jobs->remove(id, kAdmin).status, 204);
    }

    // Nothing would stop its traffic if the Controller died
    void droneWithoutLeasesRunsNothing()
    {
        FakeDrone drone;
        drone.grantsLeases = false;
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        rig.addAgent(drone);
        const QString id =
            rig.draft(scenarioOf({sending(drone.address(), "1")}));

        QCOMPARE(rig.jobs->start(id, kOperator).status, 202);
        QVERIFY(rig.reaches(id, "failed"));
        QCOMPARE(errorCodeOf(rig.job(id)), "leases_unsupported");
        QVERIFY(drone.changes.isEmpty());
    }

    void optionsReachTheRunner()
    {
        FakeDrone drone;
        drone.streamIds = {5};  // the port has a stream
        drone.txPolls = -1;     // and does not stop by itself
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        rig.addAgent(drone);
        const QByteArray body = scenarioOf({sending(drone.address(), "1")});
        const QString kept = rig.draft(body);
        QCOMPARE(rig.jobs->start(kept, kOperator).status, 202);
        QVERIFY(rig.reaches(kept, "failed"));
        QCOMPARE(errorCodeOf(rig.job(kept)), "port_has_streams");

        const QString replaced =
            rig.create(body, "replace_streams=true&timeout_sec=1")
                .body.value("id").toString();
        QCOMPARE(rig.jobs->start(replaced, kOperator).status, 202);
        QVERIFY(rig.reaches(replaced, "failed"));
        QCOMPARE(errorCodeOf(rig.job(replaced)), "timeout");
        QCOMPARE(drone.deletedIds, QList<quint32>{5});
        QCOMPARE(rig.jobs->report(replaced).status, 200);
    }

    // Those of the pin, which the CLI shows, are not for the API
    void errorNamesNoFingerprint()
    {
        FakeDrone drone;
        QVERIFY(drone.start(RpcTlsMode::Required));
        QSslConfiguration tls;
        QString problem;
        QVERIFY(loadRpcTlsCertificate(OST_TLS_DIR "/test-rsa.p12", &tls,
                                      &problem));
        const QByteArray pin =
            rpcCertificateFingerprint(tls.localCertificate());
        Rig rig;
        QVERIFY(rig.start());
        const QString agent = rig.addAgent(drone, nullptr, pin);
        const QString id =
            rig.draft(scenarioOf({sending(drone.address(), "1")}));
        const QByteArray wrong = QByteArray("AB:").repeated(32).chopped(1);
        // Not a raw string: moc loses the class after one that ends in a quote
        QCOMPARE(rig.agents->change(agent, "{\"tls_pin\":\"" + wrong + "\"}",
                                    "test").status, 200);

        QCOMPARE(rig.jobs->start(id, kOperator).status, 202);
        QVERIFY(rig.reaches(id, "failed"));
        QCOMPARE(errorCodeOf(rig.job(id)), "tls_pin_mismatch");
        const QByteArray job = QJsonDocument(rig.job(id)).toJson();
        QVERIFY2(!job.contains(pin) && !job.contains(wrong), job.constData());
    }

    // --- The leases of who starts it ----------------------------------------

    void jobUsesTheLeaseOfItsStarter_data()
    {
        QTest::addColumn<QString>("second");    // what port 2 does in it
        QTest::addColumn<int>("reserved");
        QTest::addColumn<int>("asked");     // to drone: acquisitions in all
        QTest::newRow("one port") << QString() << 1 << 1;
        QTest::newRow("one of two") << "sends" << 2 << 2;
        QTest::newRow("one that only receives") << "receives" << 2 << 2;
    }

    void jobUsesTheLeaseOfItsStarter()
    {
        QFETCH(QString, second);
        QFETCH(int, reserved);
        QFETCH(int, asked);
        FakeDrone drone;
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        rig.addAgent(drone);
        QStringList ports{sending(drone.address(), "1")};
        if (second == "sends")
            ports << sending(drone.address(), "2");
        else if (second == "receives")
            ports << receiving(drone.address(), "2");
        const QString lease = rig.reserve(drone, reserved);
        QCOMPARE(rig.leaseState(lease), "active");
        const QString id = rig.draft(scenarioOf(ports));

        QCOMPARE(rig.jobs->start(id, kOperator).status, 202);
        QVERIFY(rig.reaches(id, "completed"));
        // Its own is renewed, not asked for again, and is not released
        QCOMPARE(drone.leaseCalls.count("acquire"), asked);
        QVERIFY(drone.isLeased(quint32(reserved)));
        QVERIFY(!drone.isLeased(quint32(3 - reserved)));
        QCOMPARE(rig.leaseState(lease), "active");
        QVERIFY(!rig.lease(lease).contains("job"));
        const QByteArray told = QJsonDocument(rig.job(id)).toJson()
            + QJsonDocument(rig.jobs->report(id).body).toJson()
            + readFile(rig.folder() + "/audit/audit-000001.jsonl");
        QVERIFY2(!told.contains(FakeDrone::kFakeLeaseId), told.constData());
        QCOMPARE(rig.leases->release(lease, kOperator).status, 202);
        QTRY_VERIFY_WITH_TIMEOUT(rig.lease(lease).isEmpty(), 20000);
        QVERIFY(!drone.isLeased(quint32(reserved)));
    }

    void leaseGoesBackAfterTheJob_data()
    {
        QTest::addColumn<QString>("end");
        QTest::newRow("completed") << "completed";
        QTest::newRow("stopped") << "cancelled";
        QTest::newRow("failed") << "failed";
    }

    void leaseGoesBackAfterTheJob()
    {
        QFETCH(QString, end);
        FakeDrone drone;
        drone.leaseTtlMs = 60000;   // what is asked
        if (end == "cancelled")
            drone.txPolls = -1;
        if (end == "failed")
            drone.streamIds = {5};  // the port has a stream
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        rig.addAgent(drone);
        const QString lease = rig.reserve(drone, 1);
        const QString id =
            rig.draft(scenarioOf({sending(drone.address(), "1")}));
        QTest::qWait(3000);     // what is left of it is no longer 60 s

        QCOMPARE(rig.jobs->start(id, kOperator).status, 202);
        if (end == "cancelled") {
            QTRY_VERIFY_WITH_TIMEOUT(drone.calls("startTransmit") == 1, 20000);
            QCOMPARE(rig.jobs->stop(id, kOperator).status, 202);
        }
        QVERIFY(rig.reaches(id, end));
        QCOMPARE(rig.leaseState(lease), "active");
        QVERIFY(!rig.lease(lease).contains("job"));
        QVERIFY(rig.lease(lease).value("error").isNull());
        QCOMPARE(rig.lease(lease).value("ttl_sec").toInt(), 60);
        // Its ttl_sec again, from the end of the job
        QCOMPARE(drone.askedTtlMs, 60000u);
        QVERIFY2(rig.secondsLeft(lease) >= 58,
                 QByteArray::number(rig.secondsLeft(lease)).constData());
        QVERIFY(drone.isLeased(1));
    }

    void otherKeysJobGets409_data()
    {
        QTest::addColumn<QString>("key");
        QTest::addColumn<bool>("admin");
        QTest::newRow("another operator") << "0b000002" << false;
        QTest::newRow("an admin") << kAdmin.id << true;
    }

    void otherKeysJobGets409()
    {
        QFETCH(QString, key);
        QFETCH(bool, admin);
        FakeDrone drone;
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        rig.addAgent(drone);
        const QString lease = rig.reserve(drone, 1);
        const QString id =
            rig.draft(scenarioOf({sending(drone.address(), "1")}));

        const ApiReply refused = rig.jobs->start(
            id, {key, admin ? Role::Admin : Role::Operator, {}, 0, 0, 0});
        QCOMPARE(refused.status, 409);
        QCOMPARE(codeOf(refused), "port_reserved");
        QCOMPARE(rig.state(id), "draft");
        QCOMPARE(rig.events("job_started").size(), 0);
        // Those of the reservation alone
        QCOMPARE(drone.leaseCalls, (QStringList{"acquire", "renew"}));
        QVERIFY(drone.changes.isEmpty());
        QVERIFY(!rig.lease(lease).contains("job"));
    }

    // drone let it go before the job asked for it
    void lostLeaseSendsNothing()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        rig.addAgent(drone);
        const QString lease = rig.reserve(drone, 1);
        const QString id =
            rig.draft(scenarioOf({sending(drone.address(), "1")}));
        drone.breakLease(1);

        QCOMPARE(rig.jobs->start(id, kOperator).status, 202);
        QVERIFY(rig.reaches(id, "failed"));
        QCOMPARE(errorCodeOf(rig.job(id)), "lease_expired");
        QVERIFY(drone.changes.isEmpty());
        QCOMPARE(rig.leaseState(lease), "lost");
        const QJsonObject error = rig.lease(lease).value("error").toObject();
        QCOMPARE(error.value("code").toString(), "not_returned");
        QVERIFY(error.value("message").toString().contains("30 s"));
        QVERIFY(rig.lease(lease).value("expires").isNull());
        QCOMPARE(rig.events("lease_ended").size(), 1);
        const QJsonObject entry = rig.events("lease_ended").at(0);
        QCOMPARE(entry.value("reason").toString(), "lost");
        QCOMPARE(entry.value("code").toString(), "not_returned");
    }

    void startDuringARenewalIs409_data()
    {
        QTest::addColumn<QString>("doing");
        QTest::newRow("pending") << "pending";
        QTest::newRow("renewing") << "renewing";
        QTest::newRow("releasing") << "releasing";
    }

    void startDuringARenewalIs409()
    {
        QFETCH(QString, doing);
        FakeDrone drone;
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        rig.addAgent(drone);
        const QString id =
            rig.draft(scenarioOf({sending(drone.address(), "1")}));
        if (doing == "pending") {
            drone.change([&drone] { drone.silent["acquireLease"] = -1; });
            rig.ask(drone, 1);
        } else {
            const QString lease = rig.reserve(drone, 1);
            const QString port = rig.lease(lease).value("port").toString();
            drone.change([&drone] {
                drone.slowMs["acquireLease"] = 3000;
                drone.slowMs["releaseLease"] = 3000;
            });
            if (doing == "renewing")
                QCOMPARE(rig.post(port, 60).status, 202);
            else
                QCOMPARE(rig.leases->release(lease, kOperator).status, 202);
        }

        const ApiReply refused = rig.jobs->start(id, kOperator);
        QCOMPARE(refused.status, 409);
        QCOMPARE(codeOf(refused), "lease_not_ready");
        QCOMPARE(rig.state(id), "draft");
        QCOMPARE(rig.events("job_started").size(), 0);
    }

    // The one that ends first is renewed first, before the slow drone is
    // waited for
    void shortLeaseOutlivesASlowDrone()
    {
        FakeDrone slow, drone;
        drone.leaseTtlMs = 5000;    // it ends the lease as asked
        QVERIFY(slow.start());
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        rig.addAgent(slow);
        rig.addAgent(drone);
        const QString first = rig.reserve(slow, 1);
        const QString second = rig.reserve(drone, 1, 5);
        const QString id = rig.draft(scenarioOf(
            {sending(slow.address(), "1"), sending(drone.address(), "1")}));
        QTest::qWait(1500);
        slow.change([&slow] { slow.slowMs["acquireLease"] = 4500; });

        QCOMPARE(rig.jobs->start(id, kOperator).status, 202);
        QVERIFY(rig.reaches(id, "completed"));
        QCOMPARE(rig.leaseState(first), "active");
        QCOMPARE(rig.leaseState(second), "active");
    }

    // The job fails at the first one: the second was never asked for
    void leasesNotAskedForStayActive()
    {
        FakeDrone first, second;
        QVERIFY(first.start());
        QVERIFY(second.start());
        Rig rig;
        QVERIFY(rig.start());
        rig.addAgent(first);
        rig.addAgent(second);
        const QString broken = rig.reserve(first, 1, 60);
        const QString kept = rig.reserve(second, 1, 100);
        const auto endOfKept = [&] {
            return QDateTime::fromString(
                rig.lease(kept).value("expires").toString(), Qt::ISODate);
        };
        const QDateTime before = endOfKept();
        const QString id = rig.draft(scenarioOf(
            {sending(second.address(), "1"), sending(first.address(), "1")}));
        first.breakLease(1);

        QCOMPARE(rig.jobs->start(id, kOperator).status, 202);
        QVERIFY(rig.reaches(id, "failed"));
        QCOMPARE(errorCodeOf(rig.job(id)), "lease_expired");
        QCOMPARE(rig.leaseState(broken), "lost");
        QCOMPARE(rig.leaseState(kept), "active");
        QVERIFY(!rig.lease(kept).contains("job"));
        QVERIFY(qAbs(before.secsTo(endOfKept())) <= 1);
        // Those of the reservation alone
        QCOMPARE(second.leaseCalls, (QStringList{"acquire", "renew"}));
        QCOMPARE(rig.leases->release(kept, kOperator).status, 202);
        QTRY_VERIFY_WITH_TIMEOUT(rig.lease(kept).isEmpty(), 20000);
        QVERIFY(!second.isLeased(1));
    }

    // It ends with its port on: the lease is left to drone, which stops it
    void portStillSendingIsNotGivenBack()
    {
        FakeDrone drone;
        drone.txPolls = -1;
        drone.ignoresStop = true;
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        rig.addAgent(drone);
        const QString lease = rig.reserve(drone, 1);
        const QString id =
            rig.draft(scenarioOf({sending(drone.address(), "1")}));

        QCOMPARE(rig.jobs->start(id, kOperator).status, 202);
        QTRY_VERIFY_WITH_TIMEOUT(drone.calls("startTransmit") == 1, 20000);
        QCOMPARE(rig.jobs->stop(id, kOperator).status, 202);
        QVERIFY(rig.reaches(id, "cancelled"));
        QCOMPARE(rig.leaseState(lease), "lost");
        QCOMPARE(rig.lease(lease).value("error").toObject()
                     .value("code").toString(), "not_returned");
        QVERIFY(!drone.leaseCalls.contains("release"));
    }

    void leaseInUseIsNotReleased()
    {
        FakeDrone drone;
        drone.txPolls = -1;
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        const QString agent = rig.addAgent(drone);
        const QString lease = rig.reserve(drone, 1);
        const QString port = rig.lease(lease).value("port").toString();
        const QString id =
            rig.draft(scenarioOf({sending(drone.address(), "1")}));
        QCOMPARE(rig.jobs->start(id, kOperator).status, 202);
        QTRY_VERIFY_WITH_TIMEOUT(drone.calls("startTransmit") == 1, 20000);

        const QJsonObject used = rig.lease(lease);
        QCOMPARE(used.value("state").toString(), "active");
        QCOMPARE(used.value("job").toString(), id);
        QVERIFY(used.value("expires").isNull());
        QVERIFY(rig.leases->usesAgent(agent));

        // Its own key: nothing is asked and nothing changes
        const int versions = drone.calls("checkVersion");
        const ApiReply again = rig.post(port, 5);
        QCOMPARE(again.status, 202);
        QCOMPARE(again.body.value("job").toString(), id);
        QCOMPARE(again.body.value("ttl_sec").toInt(), 60);
        QTest::qWait(500);
        QCOMPARE(drone.calls("checkVersion"), versions);
        QCOMPARE(codeOf(rig.post(port, 5, kAdmin)), "port_reserved");

        for (const ApiKey &key : {kOperator, kAdmin}) {
            const ApiReply refused = rig.leases->release(lease, key);
            QCOMPARE(refused.status, 409);
            QCOMPARE(codeOf(refused), "lease_in_use");
            QCOMPARE(refused.body.value("error").toObject().value("job")
                         .toString(), id);
        }
        QCOMPARE(rig.leaseState(lease), "active");

        QCOMPARE(rig.jobs->stop(id, kOperator).status, 202);
        QVERIFY(rig.reaches(id, "cancelled"));
        QVERIFY(!rig.lease(lease).contains("job"));
        QCOMPARE(rig.leases->release(lease, kOperator).status, 202);
        QTRY_VERIFY_WITH_TIMEOUT(rig.lease(lease).isEmpty(), 20000);
    }

    // It did not stop in time: its thread may still be using the lease
    void cutJobReturnsNothing()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        Rig rig;
        rig.caps.closeMs = 2000;
        QVERIFY(rig.start());
        rig.addAgent(drone);
        const QString lease = rig.reserve(drone, 1);
        const QString id =
            rig.draft(scenarioOf({sending(drone.address(), "1")}));
        const int before = drone.calls("getPortConfig");
        drone.change([&drone] { drone.silent["getPortConfig"] = -1; });
        QCOMPARE(rig.jobs->start(id, kOperator).status, 202);
        QTRY_VERIFY_WITH_TIMEOUT(
            drone.calls("getPortConfig") == before + 1, 20000);

        rig.jobs->close();
        QCOMPARE(rig.state(id), "lost");
        QCOMPARE(rig.leaseState(lease), "lost");
        QCOMPARE(rig.lease(lease).value("error").toObject()
                     .value("code").toString(), "not_returned");
        QCOMPARE(rig.events("lease_ended").size(), 1);
    }

    void expiredLeaseIsNotUsed()
    {
        FakeDrone drone;
        drone.leaseTtlMs = 5000;
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        rig.addAgent(drone);
        const QString lease = rig.reserve(drone, 1, 5);
        const QString id =
            rig.draft(scenarioOf({sending(drone.address(), "1")}));
        QTest::qSleep(5500);    // no event loop: only the start sweeps

        QCOMPARE(rig.jobs->start(id, kOperator).status, 202);
        QVERIFY(rig.reaches(id, "completed"));
        QCOMPARE(drone.leaseCalls.count("acquire"), 2);  // one of its own
        QCOMPARE(rig.leaseState(lease), "lost");
        QCOMPARE(rig.lease(lease).value("error").toObject()
                     .value("code").toString(), "lease_expired");
    }

    // --- Live events -------------------------------------------------------

    void statesInOrder()
    {
        FakeDrone drone;
        drone.txPolls = 10;     // it is seen to run
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        rig.addAgent(drone);
        const QString id =
            rig.draft(scenarioOf({sending(drone.address(), "1")}));
        Upgrader upgrader;
        QVERIFY(upgrader.start(rig));
        Watcher watcher;
        QVERIFY(upgrader.watch(rig, watcher, id));
        QTRY_COMPARE_WITH_TIMEOUT(watcher.messages.size(), 1, 20000);
        QCOMPARE(watcher.messages.first().value("type").toString(), "state");
        QVERIFY(watcher.messages.first().value("time").toString()
                    .endsWith('Z'));
        QCOMPARE(watcher.of("state").first(), rig.job(id));

        QCOMPARE(rig.jobs->start(id, kOperator).status, 202);
        QTRY_COMPARE_WITH_TIMEOUT(watcher.closeCode, 1000, 120000);
        QCOMPARE(watcher.reason, "ended");
        const QStringList order{"draft", "validating", "reserving",
                                "preparing", "running", "stopping",
                                "completed"};
        const QStringList states = watcher.states();
        QCOMPARE(states.first(), "draft");
        QCOMPARE(states.last(), "completed");
        QVERIFY2(states.contains("running"), qPrintable(states.join(' ')));
        const auto all = watcher.of("state");
        for (qsizetype i = 1; i < all.size(); ++i) {
            QVERIFY(all.at(i) != all.at(i - 1));
            QVERIFY2(order.indexOf(states.at(i))
                         >= order.indexOf(states.at(i - 1)),
                     qPrintable(states.join(' ')));
        }
        QCOMPARE(all.last(), rig.job(id));
        QVERIFY(!all.last().value("ended_at").isNull());
    }

    void statsWhileItSends()
    {
        FakeDrone drone;
        drone.txPolls = -1;
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        rig.addAgent(drone);
        const QString id =
            rig.draft(scenarioOf({sending(drone.address(), "1")}));
        Upgrader upgrader;
        QVERIFY(upgrader.start(rig));
        Watcher watcher;
        QVERIFY(upgrader.watch(rig, watcher, id));
        QCOMPARE(rig.jobs->start(id, kOperator).status, 202);

        QTRY_VERIFY_WITH_TIMEOUT(watcher.of("stats").size() >= 3, 60000);
        QStringList times;
        for (const QJsonObject &message : std::as_const(watcher.messages)) {
            if (message.value("type") != "stats")
                continue;
            const QString time = message.value("time").toString();
            QVERIFY(time.endsWith('Z'));
            QVERIFY(!times.contains(time));
            times << time;
        }
        const QJsonObject port = watcher.of("stats").last().value("ports")
                                     .toArray().at(0).toObject();
        QCOMPARE(port.value("tx_pkts").toInt(), 100);

        QCOMPARE(rig.jobs->stop(id, kOperator).status, 202);
        QTRY_COMPARE_WITH_TIMEOUT(watcher.closeCode, 1000, 120000);
        QCOMPARE(watcher.states().last(), "cancelled");
        QCOMPARE(watcher.of("state").last(), rig.job(id));
    }

    // Also when the job says nothing: it waits for a drone
    void stopIsToldAtOnce()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        rig.addAgent(drone);
        const QString id =
            rig.draft(scenarioOf({sending(drone.address(), "1")}));
        const int before = drone.calls("getPortConfig");
        drone.change([&drone] { drone.silent["getPortConfig"] = -1; });
        Upgrader upgrader;
        QVERIFY(upgrader.start(rig));
        Watcher watcher;
        QCOMPARE(rig.jobs->start(id, kOperator).status, 202);
        QTRY_COMPARE_WITH_TIMEOUT(
            drone.calls("getPortConfig"), before + 1, 20000);
        QVERIFY(upgrader.watch(rig, watcher, id));
        QTRY_COMPARE_WITH_TIMEOUT(watcher.messages.size(), 1, 20000);

        QCOMPARE(rig.jobs->stop(id, kOperator).status, 202);
        QTRY_VERIFY_WITH_TIMEOUT(watcher.messages.size() >= 2, 20000);
        const QJsonObject told = watcher.of("state").at(1);
        QCOMPARE(told.value("state").toString(), "validating");
        QCOMPARE(told.value("stop_requested").toBool(), true);
        QTRY_COMPARE_WITH_TIMEOUT(watcher.closeCode, 1000, 120000);
    }

    void lateListenerGetsTheEnd()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        rig.addAgent(drone);
        const QString id =
            rig.draft(scenarioOf({sending(drone.address(), "1")}));
        QCOMPARE(rig.jobs->start(id, kOperator).status, 202);
        QVERIFY(rig.reaches(id, "completed"));

        Upgrader upgrader;
        QVERIFY(upgrader.start(rig));
        Watcher watcher;
        QVERIFY(upgrader.watch(rig, watcher, id));
        QTRY_COMPARE_WITH_TIMEOUT(watcher.closeCode, 1000, 20000);
        QCOMPARE(watcher.reason, "ended");
        QCOMPARE(watcher.messages.size(), 1);
        QCOMPARE(watcher.of("state").first(), rig.job(id));
    }

    void reconnectTellsTheStateNow()
    {
        FakeDrone drone;
        drone.txPolls = -1;
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        rig.addAgent(drone);
        const QString id =
            rig.draft(scenarioOf({sending(drone.address(), "1")}));
        QCOMPARE(rig.jobs->start(id, kOperator).status, 202);
        Upgrader upgrader;
        QVERIFY(upgrader.start(rig));
        {
            Watcher first;
            QVERIFY(upgrader.watch(rig, first, id));
            QTRY_VERIFY_WITH_TIMEOUT(!first.of("stats").isEmpty(), 60000);
        }
        QVERIFY(rig.reaches(id, "running"));

        Watcher again;
        QVERIFY(upgrader.watch(rig, again, id));
        QTRY_VERIFY_WITH_TIMEOUT(again.messages.size() >= 2, 20000);
        QCOMPARE(again.states().first(), "running");
        QCOMPARE(again.messages.at(1).value("type").toString(), "stats");
        // The last ones there were, not the next ones
        QVERIFY(again.messages.at(1).value("time").toString()
                <= again.messages.at(0).value("time").toString());
        QCOMPARE(rig.jobs->stop(id, kOperator).status, 202);
        QVERIFY(rig.reaches(id, "cancelled"));
    }

    void deletedDraftCloses()
    {
        Rig rig;
        QVERIFY(rig.start());
        FakeDrone drone;
        QVERIFY(drone.start());
        rig.addAgent(drone);
        const QByteArray body = scenarioOf({sending(drone.address(), "1")});
        const QString deleted = rig.draft(body);
        const QString stopped = rig.draft(body);
        Upgrader upgrader;
        QVERIFY(upgrader.start(rig));
        Watcher first, second;
        QVERIFY(upgrader.watch(rig, first, deleted));
        QVERIFY(upgrader.watch(rig, second, stopped));

        QCOMPARE(rig.jobs->remove(deleted, kOperator).status, 204);
        QTRY_COMPARE_WITH_TIMEOUT(first.closeCode, 1000, 20000);
        QCOMPARE(first.reason, "deleted");
        QCOMPARE(first.states(), QStringList{"draft"});
        QCOMPARE(second.closeCode, 0);

        QCOMPARE(rig.jobs->stop(stopped, kOperator).status, 202);
        QTRY_COMPARE_WITH_TIMEOUT(second.closeCode, 1000, 20000);
        QCOMPARE(second.reason, "ended");
        QCOMPARE(second.states(), (QStringList{"draft", "cancelled"}));
    }

    // The thread of a job waits for nobody: not for who does not read, nor for
    // the loop of the main one, which close() does not run
    void readerNeverBlocksTheJob()
    {
        FakeDrone drone;
        drone.txPolls = 10;
        QVERIFY(drone.start());
        Rig rig;
        rig.caps.closeMs = 30000;
        QVERIFY(rig.start());
        rig.addAgent(drone);
        const QByteArray body = scenarioOf({sending(drone.address(), "1")});
        const QString completes = rig.draft(body);
        const QString stopped = rig.draft(body);
        const QString closed = rig.draft(body);
        Upgrader upgrader;
        QVERIFY(upgrader.start(rig));

        QTcpSocket one, two, three;
        QVERIFY(upgrader.watch(rig, one, completes));
        QCOMPARE(rig.jobs->start(completes, kOperator).status, 202);
        QVERIFY(rig.reaches(completes, "completed"));

        drone.change([&drone] { drone.txPolls = -1; });
        QVERIFY(upgrader.watch(rig, two, stopped));
        QCOMPARE(rig.jobs->start(stopped, kOperator).status, 202);
        QVERIFY(rig.reaches(stopped, "running"));
        QCOMPARE(rig.jobs->stop(stopped, kOperator).status, 202);
        QVERIFY(rig.reaches(stopped, "cancelled"));

        QVERIFY(upgrader.watch(rig, three, closed));
        QCOMPARE(rig.jobs->start(closed, kOperator).status, 202);
        QTRY_VERIFY_WITH_TIMEOUT(drone.calls("startTransmit") == 3, 20000);
        rig.jobs->close();
        QCOMPARE(rig.state(closed), "cancelled");
    }

    void noRoomNoListener()
    {
        Rig rig;
        rig.caps.events.listeners = 1;
        QVERIFY(rig.start());
        FakeDrone drone;
        QVERIFY(drone.start());
        rig.addAgent(drone);
        const QString id =
            rig.draft(scenarioOf({sending(drone.address(), "1")}));
        Upgrader upgrader;
        QVERIFY(upgrader.start(rig));

        const ApiReply unknown = rig.jobs->canListen("nothing");
        QCOMPARE(unknown.status, 404);
        QCOMPARE(codeOf(unknown), "not_found");
        QCOMPARE(rig.jobs->canListen(id).status, 200);
        Watcher first;
        QVERIFY(upgrader.watch(rig, first, id));
        const ApiReply full = rig.jobs->canListen(id);
        QCOMPARE(full.status, 429);
        QCOMPARE(codeOf(full), "too_many_listeners");

        // Accepted before there was no room, or before the job was deleted
        Watcher second;
        QVERIFY(upgrader.watch(rig, second, id));
        QTRY_VERIFY_WITH_TIMEOUT(second.closeCode != 0, 20000);
        QVERIFY(second.messages.isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(first.messages.size(), 1, 20000);
        QCOMPARE(first.closeCode, 0);
    }

    void closingTellsTheListeners()
    {
        FakeDrone drone;
        drone.txPolls = -1;
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        rig.addAgent(drone);
        const QString id =
            rig.draft(scenarioOf({sending(drone.address(), "1")}));
        const QString later =
            rig.draft(scenarioOf({sending(drone.address(), "2")}));
        Upgrader upgrader;
        QVERIFY(upgrader.start(rig));
        Watcher running, draft;
        QVERIFY(upgrader.watch(rig, running, id));
        QVERIFY(upgrader.watch(rig, draft, later));
        QCOMPARE(rig.jobs->start(id, kOperator).status, 202);
        QTRY_VERIFY_WITH_TIMEOUT(drone.calls("startTransmit") == 1, 20000);

        rig.jobs->close();
        QTRY_COMPARE_WITH_TIMEOUT(running.closeCode, 1000, 20000);
        QCOMPARE(running.reason, "ended");
        QCOMPARE(running.states().last(), "cancelled");
        QCOMPARE(running.of("state").last(), rig.job(id));
        QTRY_COMPARE_WITH_TIMEOUT(draft.closeCode, 1001, 20000);
        QCOMPARE(draft.reason, "closing");
    }
};

QTEST_GUILESS_MAIN(TestJobManager)
#include "tst_jobmanager.moc"
