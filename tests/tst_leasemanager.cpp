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

// The port leases of ostinato-controller (controller/leasemanager.h) without
// HTTP, against FakeDrone: everything stays on 127.0.0.1

#include "agentregistry.h"
#include "leasemanager.h"
#include "store.h"

#include "auditlog.h"
#include "fakedrone.h"
#include "protocolmanager.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSemaphore>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

extern ProtocolManager *OstProtocolManager;

namespace {

const char kToken[] = "drone-token-0123456789-abcdef";
const char kOtherToken[] = "other-token-0123456789-abcdef";
const ApiKey kOperator{"0b000001", Role::Operator, {}, 0, 0, 0};
const ApiKey kOther{"0b000002", Role::Operator, {}, 0, 0, 0};
const ApiKey kAdmin{"ad000001", Role::Admin, {}, 0, 0, 0};

QString codeOf(const ApiReply &reply)
{
    return reply.body.value("error").toObject().value("code").toString();
}

QString errorOf(const QJsonObject &lease)
{
    return lease.value("error").toObject().value("code").toString();
}

// From now to when the lease says it expires
qint64 secondsLeft(const QJsonObject &lease)
{
    return QDateTime::currentDateTimeUtc().secsTo(QDateTime::fromString(
        lease.value("expires").toString(), Qt::ISODate));
}

// A FakeDrone whose connections are accepted while the test thread waits
class DroneApart : public QThread
{
public:
    DroneApart()
    {
        start();
        ready_.acquire();
    }
    ~DroneApart() override
    {
        quit();
        wait();
    }
    FakeDrone *drone = nullptr;

protected:
    void run() override
    {
        FakeDrone own;
        if (own.start())
            drone = &own;
        ready_.release();
        exec();
    }

private:
    QSemaphore ready_;
};

// A Store, a log, the registry and the leases of a folder of the test
struct Rig
{
    QTemporaryDir dir;
    Store store;
    AuditLog log{1024 * 1024, 0};
    std::unique_ptr<AgentRegistry> agents;
    std::unique_ptr<LeaseManager> leases;
    LeaseCaps caps;

    Rig()
    {
        // At its end it does not wait for a drone in this thread
        caps.closeMs = 100;
    }

    QString folder() const { return dir.path() + "/data"; }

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
        leases = std::make_unique<LeaseManager>(log, *agents, caps);
        return true;
    }
    static bool fail(const QString &error)
    {
        qWarning("%s", qPrintable(error));
        return false;
    }

    // Registers it and waits for the copy of its ports
    QString addAgent(const FakeDrone &drone, const char *token = nullptr)
    {
        QJsonObject body{{"address", drone.address()}};
        if (token)
            body["token"] = token;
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

    static QString port(const QString &agent, int number)
    {
        return agent + ':' + QString::number(number);
    }

    ApiReply post(const QString &port, const QString &query = {},
                  const ApiKey &key = kOperator)
    {
        return leases->acquire(port, QUrlQuery(query), key);
    }
    // The id of the lease asked for
    QString ask(const QString &port, const QString &query = {},
                const ApiKey &key = kOperator)
    {
        const ApiReply reply = post(port, query, key);
        if (reply.status != 202)
            qWarning("not asked: %s",
                     QJsonDocument(reply.body).toJson().constData());
        return reply.body.value("id").toString();
    }
    QJsonArray all()
    {
        return leases->list().body.value("leases").toArray();
    }
    QJsonObject lease(const QString &id)
    {
        const QJsonArray list = all();
        for (const QJsonValue &value : list)
            if (value.toObject().value("id").toString() == id)
                return value.toObject();
        return {};
    }
    // Empty once it is gone
    QString state(const QString &id)
    {
        return lease(id).value("state").toString();
    }
    bool reaches(const QString &id, const QString &wanted)
    {
        const bool reached = QTest::qWaitFor(
            [&] { return state(id) == wanted; }, 30000);
        if (!reached)
            qWarning("the lease is %s",
                     QJsonDocument(lease(id)).toJson().constData());
        return reached;
    }
    // One that is active
    QString active(const QString &port, const QString &query = {},
                   const ApiKey &key = kOperator)
    {
        const QString id = ask(port, query, key);
        return reaches(id, "active") ? id : QString();
    }

    QList<QJsonObject> events(const QString &event) const
    {
        QFile file(folder() + "/audit/audit-000001.jsonl");
        QList<QJsonObject> entries;
        if (!file.open(QIODevice::ReadOnly))
            return entries;
        const auto lines = file.readAll().split('\n');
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
};

} // namespace

class TestLeaseManager : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        // Links the protocols: the registry names them
        OstProtocolManager = new ProtocolManager();
    }

    void leaseIsAskedAndReleased()
    {
        FakeDrone drone;
        drone.leaseTtlMs = 60000;
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        const QString agent = rig.addAgent(drone);

        const ApiReply made = rig.post(Rig::port(agent, 1));
        QVERIFY2(made.status == 202,
                 QJsonDocument(made.body).toJson().constData());
        const QString id = made.body.value("id").toString();
        QVERIFY(!id.isEmpty());
        QCOMPARE(made.body.value("port").toString(), Rig::port(agent, 1));
        QCOMPARE(made.body.value("by").toString(), kOperator.id);
        QCOMPARE(made.body.value("state").toString(), "pending");
        QCOMPARE(made.body.value("ttl_sec").toInt(), 60);
        QVERIFY(made.body.value("expires").isNull());
        QVERIFY(made.body.value("error").isNull());
        QVERIFY(rig.leases->usesAgent(agent));

        QVERIFY(rig.reaches(id, "active"));
        const QJsonObject lease = rig.lease(id);
        QVERIFY(lease.value("expires").toString().endsWith('Z'));
        QVERIFY2(secondsLeft(lease) > 40 && secondsLeft(lease) <= 60,
                 QByteArray::number(secondsLeft(lease)).constData());
        QVERIFY(lease.value("error").isNull());
        QVERIFY(drone.isLeased(1));
        drone.change([&] {
            QCOMPARE(drone.leaseCalls, (QStringList{"acquire", "renew"}));
            QCOMPARE(drone.askedTtlMs, 60000u);
            QCOMPARE(drone.leaseOwner, "controller lease " + id.left(8));
        });
        QVERIFY(rig.leases->usesAgent(agent));
        const auto asked = rig.events("lease_requested");
        QCOMPARE(asked.size(), 1);
        QCOMPARE(asked.at(0).value("by").toString(), kOperator.id);
        QCOMPARE(asked.at(0).value("lease").toString(), id);
        QCOMPARE(asked.at(0).value("port").toString(), Rig::port(agent, 1));
        QCOMPARE(asked.at(0).value("ttl_sec").toInt(), 60);
        QCOMPARE(rig.events("lease_ended").size(), 0);

        const ApiReply released = rig.leases->release(id, kOperator);
        QCOMPARE(released.status, 202);
        QCOMPARE(released.body.value("state").toString(), "releasing");
        QVERIFY(!rig.leases->usesAgent(agent));
        QVERIFY(rig.reaches(id, ""));
        QVERIFY(!drone.isLeased(1));
        drone.change([&] { QCOMPARE(drone.leaseCalls.last(), "release"); });
        const auto ended = rig.events("lease_ended");
        QCOMPARE(ended.size(), 1);
        QCOMPARE(ended.at(0).value("lease").toString(), id);
        QCOMPARE(ended.at(0).value("by").toString(), kOperator.id);
        QCOMPARE(ended.at(0).value("released_by").toString(), kOperator.id);
        QCOMPARE(ended.at(0).value("reason").toString(), "released");
        QCOMPARE(rig.leases->release(id, kOperator).status, 404);
    }

    void sameKeyRenews()
    {
        FakeDrone drone;
        drone.leaseTtlMs = 300000;
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        const QString agent = rig.addAgent(drone);
        drone.change([&drone] { drone.slowMs["acquireLease"] = 300; });
        const QString id = rig.ask(Rig::port(agent, 1), "ttl_sec=30");

        // Asked while the first is not answered: it is done after it
        const ApiReply pending = rig.post(Rig::port(agent, 1), "ttl_sec=120");
        QCOMPARE(pending.status, 202);
        QCOMPARE(pending.body.value("id").toString(), id);
        QCOMPARE(pending.body.value("ttl_sec").toInt(), 120);
        QTRY_COMPARE_WITH_TIMEOUT(drone.calls("acquireLease"), 3, 20000);
        QVERIFY(rig.reaches(id, "active"));
        QTRY_VERIFY_WITH_TIMEOUT(secondsLeft(rig.lease(id)) > 100, 20000);
        drone.change([&] { QCOMPARE(drone.askedTtlMs, 120000u); });

        const ApiReply again = rig.post(Rig::port(agent, 1), "ttl_sec=300");
        QCOMPARE(again.status, 202);
        QCOMPARE(again.body.value("id").toString(), id);
        QCOMPARE(again.body.value("state").toString(), "active");
        QTRY_VERIFY_WITH_TIMEOUT(secondsLeft(rig.lease(id)) > 200, 20000);
        QCOMPARE(drone.calls("acquireLease"), 4);
        QCOMPARE(rig.all().size(), 1);
        QCOMPARE(rig.events("lease_requested").size(), 1);
        QCOMPARE(rig.events("lease_ended").size(), 0);
    }

    void otherKeyGets409()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        const QString agent = rig.addAgent(drone);
        drone.change([&drone] { drone.slowMs["acquireLease"] = 300; });
        const QString id = rig.ask(Rig::port(agent, 1));

        for (const ApiKey &key : {kOther, kAdmin}) {
            const ApiReply refused = rig.post(Rig::port(agent, 1), {}, key);
            QCOMPARE(refused.status, 409);
            QCOMPARE(codeOf(refused), "port_reserved");
        }
        QVERIFY(rig.reaches(id, "active"));
        QCOMPARE(codeOf(rig.post(Rig::port(agent, 1), {}, kOther)),
                 "port_reserved");
        QCOMPARE(drone.calls("acquireLease"), 2);
        // The other port of it is free
        QCOMPARE(rig.post(Rig::port(agent, 2), {}, kOther).status, 202);
    }

    void otherOperatorCannotRelease()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        const QString agent = rig.addAgent(drone);
        const QString id = rig.active(Rig::port(agent, 1));
        QVERIFY(!id.isEmpty());

        const ApiReply refused = rig.leases->release(id, kOther);
        QCOMPARE(refused.status, 403);
        QCOMPARE(codeOf(refused), "forbidden");
        QCOMPARE(rig.state(id), "active");
        QVERIFY(drone.isLeased(1));
        QCOMPARE(rig.events("lease_ended").size(), 0);
        QCOMPARE(rig.leases->release(id, kOperator).status, 202);
        QVERIFY(rig.reaches(id, ""));
    }

    void adminReleases()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        const QString agent = rig.addAgent(drone);
        const QString id = rig.active(Rig::port(agent, 1));

        QCOMPARE(rig.leases->release(id, kAdmin).status, 202);
        QVERIFY(rig.reaches(id, ""));
        QVERIFY(!drone.isLeased(1));
        const auto ended = rig.events("lease_ended");
        QCOMPARE(ended.size(), 1);
        QCOMPARE(ended.at(0).value("by").toString(), kOperator.id);
        QCOMPARE(ended.at(0).value("released_by").toString(), kAdmin.id);
    }

    void refusedByDroneSaysWhy_data()
    {
        QTest::addColumn<QString>("code");

        for (const char *code : {"port_leased", "leases_unsupported",
                                 "unreachable", "incompatible"})
            QTest::newRow(code) << QString::fromLatin1(code);
    }

    void refusedByDroneSaysWhy()
    {
        QFETCH(QString, code);
        FakeDrone drone;
        drone.grantsLeases = code != "leases_unsupported";
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        const QString agent = rig.addAgent(drone);
        if (code == "port_leased")
            drone.change([&drone] { drone.holders[1] = "ana"; });
        else if (code == "incompatible")
            drone.change([&drone] { drone.otherVersion = true; });
        else if (code == "unreachable")
            drone.close();

        const QString id = rig.ask(Rig::port(agent, 1));
        QVERIFY(rig.reaches(id, "failed"));
        const QJsonObject lease = rig.lease(id);
        QCOMPARE(errorOf(lease), code);
        const QString message =
            lease.value("error").toObject().value("message").toString();
        QVERIFY(!message.isEmpty());
        QVERIFY2(code != "port_leased" || message.contains("ana"),
                 qPrintable(message));
        QVERIFY(lease.value("expires").isNull());
        QVERIFY(!rig.leases->usesAgent(agent));
        const auto ended = rig.events("lease_ended");
        QCOMPARE(ended.size(), 1);
        QCOMPARE(ended.at(0).value("reason").toString(), "failed");
        QCOMPARE(ended.at(0).value("code").toString(), code);

        // Asked for again, it takes the place of the one that failed
        const QString again = rig.ask(Rig::port(agent, 1));
        QVERIFY(again != id);
        QCOMPARE(rig.all().size(), 1);
        QVERIFY(rig.reaches(again, "failed"));
        // And one that failed holds nothing
        QCOMPARE(rig.post(Rig::port(agent, 1), {}, kOther).status, 202);
        QCOMPARE(rig.all().size(), 2);
    }

    void forgottenLeaseEnds()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        const QString agent = rig.addAgent(drone);
        const QString id = rig.active(Rig::port(agent, 1), "ttl_sec=5");
        QElapsedTimer timer;
        timer.start();

        QVERIFY(rig.reaches(id, "lost"));
        QVERIFY2(timer.elapsed() > 3000,
                 QByteArray::number(timer.elapsed()).constData());
        QCOMPARE(errorOf(rig.lease(id)), "lease_expired");
        QVERIFY(rig.lease(id).value("expires").isNull());
        QVERIFY(!rig.leases->usesAgent(agent));
        QCOMPARE(rig.events("lease_ended").size(), 1);
        QCOMPARE(rig.events("lease_ended").at(0).value("reason").toString(),
                 "lost");
        QCOMPARE(rig.events("lease_ended").at(0).value("code").toString(),
                 "lease_expired");

        // One that drone broke is found at its next renewal
        const QString broken = rig.active(Rig::port(agent, 2));
        drone.breakLease(2);
        QCOMPARE(rig.post(Rig::port(agent, 2)).status, 202);
        QVERIFY(rig.reaches(broken, "lost"));
        QCOMPARE(errorOf(rig.lease(broken)), "lease_expired");
        QCOMPARE(rig.events("lease_ended").size(), 2);

        const QString anew = rig.ask(Rig::port(agent, 2));
        QVERIFY(anew != broken);
        QCOMPARE(rig.state(broken), "");
        QVERIFY(rig.reaches(anew, "active"));

        // And one that drone broke before it is released is gone, as lost
        drone.breakLease(2);
        QCOMPARE(rig.leases->release(anew, kOperator).status, 202);
        QVERIFY(rig.reaches(anew, ""));
        QCOMPARE(rig.events("lease_ended").size(), 3);
        QCOMPARE(rig.events("lease_ended").at(2).value("reason").toString(),
                 "lost");
        QCOMPARE(rig.events("lease_ended").at(2).value("code").toString(),
                 "lease_expired");
    }

    void failedRenewalKeepsItUntilItExpires()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        const QString agent = rig.addAgent(drone);
        const QString id = rig.active(Rig::port(agent, 1), "ttl_sec=10");
        drone.close();

        QCOMPARE(rig.post(Rig::port(agent, 1), "ttl_sec=10").status, 202);
        QTRY_COMPARE_WITH_TIMEOUT(errorOf(rig.lease(id)), "unreachable",
                                  20000);
        QCOMPARE(rig.state(id), "active");
        QVERIFY(secondsLeft(rig.lease(id)) <= 10);
        QCOMPARE(rig.events("lease_ended").size(), 0);
        QVERIFY(rig.reaches(id, "lost"));
        QCOMPARE(rig.events("lease_ended").size(), 1);
    }

    // From 300 s to 5, with no answer: drone may have taken it
    void unansweredShorterRenewalEndsFirst()
    {
        FakeDrone drone;
        drone.leaseTtlMs = 300000;
        QVERIFY(drone.start());
        Rig rig;
        rig.caps.callMs = 2000;
        QVERIFY(rig.start());
        const QString agent = rig.addAgent(drone);
        const QString id = rig.active(Rig::port(agent, 1), "ttl_sec=300");
        QVERIFY(secondsLeft(rig.lease(id)) > 200);
        drone.change([&drone] { drone.silent["acquireLease"] = 1; });

        QCOMPARE(rig.post(Rig::port(agent, 1), "ttl_sec=5").status, 202);
        QTRY_COMPARE_WITH_TIMEOUT(errorOf(rig.lease(id)), "connection_lost",
                                  20000);
        QCOMPARE(rig.state(id), "active");
        QVERIFY2(secondsLeft(rig.lease(id)) <= 5,
                 QByteArray::number(secondsLeft(rig.lease(id))).constData());
        QVERIFY(rig.reaches(id, "lost"));
    }

    // Nobody knows its lease_id: so it is taken for 30 s, not for ttl_sec
    void lostAnswerHoldsThePortBriefly()
    {
        FakeDrone drone;
        drone.lostLeaseReplies = 1;
        QVERIFY(drone.start());
        Rig rig;
        rig.caps.callMs = 2000;
        QVERIFY(rig.start());
        const QString agent = rig.addAgent(drone);

        const QString id = rig.ask(Rig::port(agent, 1), "ttl_sec=300");
        QVERIFY(rig.reaches(id, "failed"));
        const QJsonObject error = rig.lease(id).value("error").toObject();
        QCOMPARE(error.value("code").toString(), "connection_lost");
        QVERIFY2(error.value("message").toString().contains("30 s"),
                 qPrintable(error.value("message").toString()));
        QVERIFY(drone.isLeased(1));
        drone.change([&] {
            QCOMPARE(drone.askedTtlMs, 30000u);
            QCOMPARE(drone.leaseCalls, QStringList{"acquire"});
        });
    }

    void releaseWhilePending_data()
    {
        QTest::addColumn<bool>("granted");

        QTest::newRow("granted") << true;
        QTest::newRow("refused") << false;
    }

    void releaseWhilePending()
    {
        QFETCH(bool, granted);
        FakeDrone drone;
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        const QString agent = rig.addAgent(drone);
        drone.change([&] {
            drone.slowMs["acquireLease"] = 500;
            if (!granted)
                drone.holders[1] = "ana";
        });
        const QString id = rig.ask(Rig::port(agent, 1));
        QCOMPARE(rig.state(id), "pending");

        const ApiReply released = rig.leases->release(id, kOperator);
        QCOMPARE(released.status, 202);
        QCOMPARE(released.body.value("state").toString(), "releasing");
        QCOMPARE(codeOf(rig.post(Rig::port(agent, 1))), "lease_not_ready");
        QCOMPARE(codeOf(rig.post(Rig::port(agent, 1), {}, kOther)),
                 "port_reserved");
        QVERIFY(rig.reaches(id, ""));
        QVERIFY(!drone.isLeased(1));
        drone.change([&] {
            QCOMPARE(drone.leaseCalls,
                     granted ? (QStringList{"acquire", "renew", "release"})
                             : QStringList{"acquire"});
        });
        const auto ended = rig.events("lease_ended");
        QCOMPARE(ended.size(), 1);
        QCOMPARE(ended.at(0).value("reason").toString(),
                 granted ? "released" : "failed");
        QCOMPARE(ended.at(0).value("released_by").toString(), kOperator.id);
    }

    // drone may hold the port for 30 s, and somebody has to know why
    void releaseWhilePendingUnanswered()
    {
        FakeDrone drone;
        drone.lostLeaseReplies = 1;
        QVERIFY(drone.start());
        Rig rig;
        rig.caps.callMs = 2000;
        QVERIFY(rig.start());
        const QString agent = rig.addAgent(drone);
        const QString id = rig.ask(Rig::port(agent, 1));
        QCOMPARE(rig.leases->release(id, kOperator).status, 202);

        QTRY_VERIFY_WITH_TIMEOUT(rig.state(id) != "releasing", 20000);
        QCOMPARE(rig.state(id), "failed");
        QVERIFY(rig.lease(id).value("error").toObject().value("message")
                    .toString().contains("30 s"));
        QVERIFY(drone.isLeased(1));
        const auto ended = rig.events("lease_ended");
        QCOMPARE(ended.size(), 1);
        QCOMPARE(ended.at(0).value("released_by").toString(), kOperator.id);
    }

    void releaseUnansweredStaysVisible()
    {
        FakeDrone drone;
        drone.leaseTtlMs = 300000;
        QVERIFY(drone.start());
        Rig rig;
        rig.caps.callMs = 2000;
        QVERIFY(rig.start());
        const QString agent = rig.addAgent(drone);
        const QString id = rig.active(Rig::port(agent, 1), "ttl_sec=300");
        drone.change([&drone] { drone.silent["releaseLease"] = 1; });

        QCOMPARE(rig.leases->release(id, kOperator).status, 202);
        QTRY_COMPARE_WITH_TIMEOUT(errorOf(rig.lease(id)), "connection_lost",
                                  20000);
        QCOMPARE(rig.state(id), "releasing");
        QVERIFY(secondsLeft(rig.lease(id)) > 200);
        QVERIFY(drone.isLeased(1));
        QCOMPARE(codeOf(rig.post(Rig::port(agent, 1))), "lease_not_ready");
        QCOMPARE(codeOf(rig.post(Rig::port(agent, 1), {}, kOther)),
                 "port_reserved");
        QCOMPARE(rig.events("lease_ended").size(), 0);
        // Asked again, it is tried again
        QCOMPARE(rig.leases->release(id, kOperator).status, 202);
        QVERIFY(rig.reaches(id, ""));
        QVERIFY(!drone.isLeased(1));
        QCOMPARE(rig.events("lease_ended").size(), 1);

        // One that cannot be released goes when it expires
        const QString other = rig.active(Rig::port(agent, 2), "ttl_sec=10");
        drone.close();
        QCOMPARE(rig.leases->release(other, kOperator).status, 202);
        QTRY_COMPARE_WITH_TIMEOUT(errorOf(rig.lease(other)), "unreachable",
                                  20000);
        QCOMPARE(rig.state(other), "releasing");
        QVERIFY(rig.reaches(other, ""));
        const auto ended = rig.events("lease_ended");
        QCOMPARE(ended.size(), 2);
        QCOMPARE(ended.at(1).value("reason").toString(), "lost");
        QCOMPARE(ended.at(1).value("code").toString(), "unreachable");
    }

    void refusedTokenIsNotSentAgain()
    {
        FakeDrone drone;
        drone.token = kToken;
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        const QString agent = rig.addAgent(drone, kToken);
        const QString id = rig.active(Rig::port(agent, 1), "ttl_sec=300");
        const auto change = [&](const char *token) {
            return rig.agents->change(agent,
                QJsonDocument(QJsonObject{{"token", token}}).toJson(),
                "test").status;
        };
        const auto agentError = [&rig] {
            return rig.agents->list().body.value("agents").toArray().at(0)
                .toObject().value("error").toObject().value("code").toString();
        };
        QCOMPARE(change(kOtherToken), 200);
        QTRY_COMPARE_WITH_TIMEOUT(agentError(), "auth_failed", 20000);
        const qsizetype sent = drone.tokensSent().size();

        const ApiReply refused = rig.post(Rig::port(agent, 1));
        QCOMPARE(refused.status, 409);
        QCOMPARE(codeOf(refused), "agent_refused_token");
        const ApiReply released = rig.leases->release(id, kOperator);
        QCOMPARE(released.status, 202);
        QCOMPARE(released.body.value("state").toString(), "releasing");
        QCOMPARE(errorOf(released.body), "agent_refused_token");
        QTest::qWait(200);
        QCOMPARE(drone.tokensSent().size(), sent);

        // Each request takes the token the agent has then
        QCOMPARE(change(kToken), 200);
        QTRY_COMPARE_WITH_TIMEOUT(agentError(), "", 20000);
        QCOMPARE(rig.leases->release(id, kOperator).status, 202);
        QVERIFY(rig.reaches(id, ""));
        QVERIFY(!drone.isLeased(1));

        // Refused from the first time, that is said, and not that its ports are
        // not known: as the start of a job
        FakeDrone strict;
        strict.token = kToken;
        QVERIFY(strict.start());
        const QString never = rig.addAgent(strict, kOtherToken);
        QCOMPARE(codeOf(rig.post(Rig::port(never, 1))), "agent_refused_token");
    }

    void refusedBeforeAsking_data()
    {
        QTest::addColumn<QString>("port");  // %1: the agent
        QTest::addColumn<QString>("query");
        QTest::addColumn<int>("status");
        QTest::addColumn<QString>("code");

        for (const char *query : {"ttl_sec=4", "ttl_sec=301", "ttl_sec=abc",
                                  "ttl_sec=", "ttl_sec=-5", "ttl_sec=%2B30",
                                  "ttl_sec=30&ttl_sec=30", "owner=me"})
            QTest::newRow(query) << "%1:1" << QString::fromLatin1(query) << 400
                                 << "bad_request";
        QTest::newRow("no such agent") << "nobody:1" << QString() << 404
                                       << "not_found";
        QTest::newRow("no such port") << "%1:99" << QString() << 404
                                      << "not_found";
        QTest::newRow("never heard of") << "%2:1" << QString() << 409
                                        << "agent_not_ready";
    }

    void refusedBeforeAsking()
    {
        QFETCH(QString, port);
        QFETCH(QString, query);
        QFETCH(int, status);
        QFETCH(QString, code);
        FakeDrone drone, gone;
        QVERIFY(drone.start() && gone.start());
        const QString goneAt = gone.address();
        gone.close();
        Rig rig;
        QVERIFY(rig.start());
        const QString agent = rig.addAgent(drone);
        // Nothing is known of its ports: its beat has not ended
        const QString silent = rig.agents->add(
            QJsonDocument(QJsonObject{{"address", goneAt}}).toJson(), "test")
            .body.value("id").toString();
        QVERIFY(!silent.isEmpty());

        const ApiReply refused = rig.post(
            port.replace("%1", agent).replace("%2", silent), query);
        QCOMPARE(refused.status, status);
        QCOMPARE(codeOf(refused), code);
        QVERIFY(rig.all().isEmpty());
        QCOMPARE(rig.events("lease_requested").size(), 0);
        QCOMPARE(drone.calls("acquireLease"), 0);
    }

    void portIdOfAnotherShapeIs404_data()
    {
        QTest::addColumn<QString>("port");  // %1: the agent

        for (const char *port : {"", "%1", "%1:", ":1", "%1:01", "%1:00",
                                 "%1:-1", "%1:+1", "%1:1 ", "%1:1x", "%1:1:",
                                 "%1:4294967296", "%1:99999999999999999999",
                                 "%1:eth-fake0"})
            QTest::newRow(*port ? port : "empty") << QString::fromLatin1(port);
    }

    void portIdOfAnotherShapeIs404()
    {
        QFETCH(QString, port);
        FakeDrone drone;
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        const QString agent = rig.addAgent(drone);

        // Its ttl is not even looked at
        const ApiReply refused =
            rig.post(port.replace("%1", agent), "ttl_sec=1");
        QCOMPARE(refused.status, 404);
        QCOMPARE(codeOf(refused), "not_found");
        QVERIFY(rig.all().isEmpty());
    }

    void auditFailureAsksNothing()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        Rig rig;
        QVERIFY(rig.start());
        const QString agent = rig.addAgent(drone);
        const QString id = rig.active(Rig::port(agent, 2));
        const int asked = drone.calls("checkVersion");
        QVERIFY(rig.breakLog());

        const ApiReply refused = rig.post(Rig::port(agent, 1));
        QCOMPARE(refused.status, 503);
        QCOMPARE(codeOf(refused), "audit_unavailable");
        QTest::qWait(300);
        QCOMPARE(drone.calls("checkVersion"), asked);
        QCOMPARE(rig.all().size(), 1);
        QVERIFY(!drone.isLeased(1));
        // Letting go is not refused
        QCOMPARE(rig.leases->release(id, kOperator).status, 202);
        QVERIFY(rig.reaches(id, ""));
        QVERIFY(!drone.isLeased(2));
    }

    void muteDroneDoesNotDelayTheApi()
    {
        FakeDrone drone;
        for (quint32 id = 1; id <= 17; ++id)
            drone.portIds << id;
        QVERIFY(drone.start());
        Rig rig;
        rig.caps.perDrone = 16;     // the cap of them all is the one met here
        QVERIFY(rig.start());
        const QString agent = rig.addAgent(drone);
        drone.change([&drone] { drone.silent["checkVersion"] = -1; });

        QElapsedTimer timer;
        timer.start();
        QStringList ids;
        for (int port = 1; port <= 16; ++port)
            ids << rig.ask(Rig::port(agent, port));
        const ApiReply refused = rig.post(Rig::port(agent, 17));
        QCOMPARE(refused.status, 429);
        QCOMPARE(codeOf(refused), "too_many_leases");
        QVERIFY(refused.retryAfterSec >= 1);
        QCOMPARE(rig.leases->release(ids.first(), kOperator).status, 202);
        QCOMPARE(rig.all().size(), 16);
        // Less than one of them waits for its drone
        QVERIFY2(timer.elapsed() < 4000,
                 QByteArray::number(timer.elapsed()).constData());
    }

    void muteDroneLeavesTurnsForTheOthers_data()
    {
        QTest::addColumn<QString>("what");
        for (const char *what : {"renew", "release", "close"})
            QTest::newRow(what) << QString::fromLatin1(what);
    }

    // A mute drone takes its turns and no more
    void muteDroneLeavesTurnsForTheOthers()
    {
        QFETCH(QString, what);
        FakeDrone mute;
        mute.leaseTtlMs = 300000;
        mute.portIds = {1, 2, 3};
        QVERIFY(mute.start());
        DroneApart other;   // it answers while close() holds this thread
        QVERIFY(other.drone);
        Rig rig;
        rig.caps.requests = 3;
        rig.caps.perDrone = 2;
        rig.caps.connectMs = 8000;  // how long the mute one keeps a turn
        rig.caps.closeMs = 3000;
        QVERIFY(rig.start());
        const QString silent = rig.addAgent(mute);
        const QString answering = rig.addAgent(*other.drone);
        QStringList stuck;
        for (int port = 1; port <= 3; ++port)
            stuck << rig.active(Rig::port(silent, port));
        const QString good = rig.active(Rig::port(answering, 1));
        QVERIFY(!stuck.contains(QString()) && !good.isEmpty());
        mute.change([&mute] { mute.silent["checkVersion"] = -1; });

        QElapsedTimer timer;
        timer.start();
        if (what == "renew") {
            QCOMPARE(rig.post(Rig::port(silent, 1)).status, 202);
            QCOMPARE(rig.post(Rig::port(silent, 2)).status, 202);
            const ApiReply third = rig.post(Rig::port(silent, 3));
            QCOMPARE(third.status, 429);
            QCOMPARE(codeOf(third), "too_many_leases");
            const int asked = other.drone->calls("acquireLease");
            QCOMPARE(rig.post(Rig::port(answering, 1)).status, 202);
            QTRY_COMPARE_WITH_TIMEOUT(other.drone->calls("acquireLease"),
                                      asked + 1, 20000);
        } else if (what == "release") {
            for (const QString &id : std::as_const(stuck))
                QCOMPARE(rig.leases->release(id, kOperator).status, 202);
            QCOMPARE(rig.leases->release(good, kOperator).status, 202);
            QVERIFY(rig.reaches(good, ""));
        } else {
            rig.leases->close(rig.caps.closeMs);
            const auto ended = rig.events("lease_ended");
            QCOMPARE(ended.size(), 4);
            for (const QJsonObject &entry : ended)
                QCOMPARE(entry.value("reason").toString(),
                         entry.value("lease") == good ? "released" : "lost");
            return;
        }
        // While the mute one still has its turns
        QVERIFY2(timer.elapsed() < 4000,
                 QByteArray::number(timer.elapsed()).constData());
    }

    void capsOfLeases_data()
    {
        QTest::addColumn<QString>("what");

        for (const char *what : {"full", "requests", "per drone", "per minute",
                                 "ended leave room", "ended are not kept"})
            QTest::newRow(what) << QString::fromLatin1(what);
    }

    void capsOfLeases()
    {
        QCOMPARE(LeaseCaps().leases, 256);
        QCOMPARE(LeaseCaps().requests, 16);
        QCOMPARE(LeaseCaps().perDrone, 4);
        QCOMPARE(LeaseCaps().perMinute, 60);
        QCOMPARE(LeaseCaps().keptMs, 300000);
        QFETCH(QString, what);
        FakeDrone drone;
        drone.portIds = {1, 2, 3, 4};
        drone.leaseTtlMs = 300000;
        QVERIFY(drone.start());
        Rig rig;
        if (what == "full" || what == "ended leave room")
            rig.caps.leases = 2;
        if (what == "requests")
            rig.caps.requests = 2;
        if (what == "per drone")
            rig.caps.perDrone = 2;
        if (what == "requests" || what == "per drone")
            rig.caps.callMs = 3000;
        if (what == "per minute")
            rig.caps.perMinute = 2;
        if (what == "ended are not kept")
            rig.caps.keptMs = 1000;
        QVERIFY(rig.start());
        const QString agent = rig.addAgent(drone);
        const auto port = [&agent](int number) {
            return Rig::port(agent, number);
        };
        const auto tooMany = [&rig](const ApiReply &reply) {
            return reply.status == 429 && codeOf(reply) == "too_many_leases"
                && reply.retryAfterSec >= 1 && reply.retryAfterSec <= 60;
        };

        if (what == "full") {
            QVERIFY(!rig.active(port(1)).isEmpty());
            QVERIFY(!rig.active(port(2), {}, kOther).isEmpty());
            QVERIFY(tooMany(rig.post(port(3))));
            QCOMPARE(rig.post(port(1)).status, 202);
            QCOMPARE(rig.events("lease_requested").size(), 2);
        } else if (what == "requests" || what == "per drone") {
            const QString held = rig.active(port(1));
            drone.change([&drone] { drone.silent["checkVersion"] = -1; });
            const int asked = drone.calls("checkVersion");
            QCOMPARE(rig.post(port(2)).status, 202);
            QCOMPARE(rig.post(port(3)).status, 202);
            QTRY_COMPARE_WITH_TIMEOUT(drone.calls("checkVersion"), asked + 2,
                                      20000);
            drone.change([&drone] { drone.silent.clear(); });
            const ApiReply one = rig.post(port(4));
            QVERIFY(tooMany(one));
            QCOMPARE(one.body.value("error").toObject().value("message")
                         .toString().contains("that drone"),
                     what == "per drone");
            QVERIFY(tooMany(rig.post(port(1))));
            // One with its request in progress takes no other
            QCOMPARE(rig.post(port(2)).status, 202);
            // And letting go waits its turn
            const ApiReply released = rig.leases->release(held, kOperator);
            QCOMPARE(released.status, 202);
            QCOMPARE(released.body.value("state").toString(), "releasing");
            drone.change([&] {
                QVERIFY(!drone.leaseCalls.contains("release"));
            });
            QVERIFY(rig.reaches(held, ""));
            QVERIFY(!drone.isLeased(1));
        } else if (what == "per minute") {
            const QString first = rig.active(port(1));
            QVERIFY(!rig.active(port(2)).isEmpty());
            QVERIFY(tooMany(rig.post(port(3))));
            QCOMPARE(rig.post(port(1)).status, 202);    // a renewal is free
            QCOMPARE(rig.post(port(3), {}, kOther).status, 202);
            QCOMPARE(rig.leases->release(first, kOperator).status, 202);
            QVERIFY(rig.reaches(first, ""));
            QVERIFY(tooMany(rig.post(port(1))));
            QCOMPARE(rig.events("lease_requested").size(), 3);
        } else if (what == "ended leave room") {
            drone.change([&drone] {
                drone.holders[1] = "ana";
                drone.holders[2] = "bea";
            });
            const QString first = rig.ask(port(1));
            QVERIFY(rig.reaches(first, "failed"));
            const QString second = rig.ask(port(2));
            QVERIFY(rig.reaches(second, "failed"));
            QCOMPARE(rig.post(port(3)).status, 202);
            QCOMPARE(rig.state(first), "");     // the oldest one
            QCOMPARE(rig.state(second), "failed");
            QCOMPARE(rig.all().size(), 2);
        } else {
            drone.change([&drone] { drone.holders[1] = "ana"; });
            const QString id = rig.ask(port(1));
            QVERIFY(rig.reaches(id, "failed"));
            QVERIFY(rig.reaches(id, ""));
        }
    }

    // The most of each: 256, with long texts of drone that JSON writes long
    void fullTableFitsInAnAnswer()
    {
        FakeDrone drone;
        for (quint32 id = 1; id <= 64; ++id)
            drone.portIds << id;
        QVERIFY(drone.start());
        Rig rig;
        rig.caps.perDrone = 16;     // one drone for all, 16 at a time
        QVERIFY(rig.start());
        const QString agent = rig.addAgent(drone);
        drone.change([&drone] {
            for (quint32 id = 1; id <= 64; ++id)
                drone.holders[id] = QString(300, QChar(1));
        });
        const auto idle = [&] {
            const QJsonArray list = rig.all();
            for (const QJsonValue &lease : list)
                if (lease.toObject().value("state").toString() == "pending")
                    return false;
            return drone.connections() == 0;
        };
        for (int i = 0; i < 260; ++i) {
            const ApiKey key{"0c00000" + QString::number(i / 52),
                             Role::Operator, {}, 0, 0, 0};
            QCOMPARE(rig.post(Rig::port(agent, i % 52 + 1), {}, key).status,
                     202);
            if (i % 16 == 15)
                QTRY_VERIFY_WITH_TIMEOUT(idle(), 60000);
        }
        QTRY_VERIFY_WITH_TIMEOUT(idle(), 60000);
        const ApiReply reply = rig.leases->list();
        QCOMPARE(reply.body.value("leases").toArray().size(), 256);
        const qsizetype size = QJsonDocument(reply.body)
                                   .toJson(QJsonDocument::Compact).size();
        QVERIFY2(size > 256 * 1024 && size <= kMaxAnswerBytes,
                 QByteArray::number(size).constData());
    }

    void closingReleasesThem_data()
    {
        QTest::addColumn<QString>("drone");
        QTest::addColumn<int>("ms");

        QTest::newRow("answering") << "answers" << 30000;
        QTest::newRow("mute") << "mute" << 2000;
        QTest::newRow("no time left") << "answers" << 0;
    }

    // Neither those that wait behind it nor those that were asked with it
    void muteDroneDoesNotKeepTheOthers()
    {
        DroneApart silent, apart;
        QVERIFY(silent.drone && apart.drone);
        apart.drone->change([&apart] { apart.drone->portIds = {1, 2, 3}; });
        Rig rig;
        rig.caps.requests = 2;
        QVERIFY(rig.start());
        const QString mute = rig.addAgent(*silent.drone);
        const QString agent = rig.addAgent(*apart.drone);
        const QString first = rig.active(Rig::port(mute, 1));
        QVERIFY(!first.isEmpty());
        for (int port = 1; port <= 3; ++port)
            QVERIFY(!rig.active(Rig::port(agent, port)).isEmpty());
        silent.drone->change([&silent] {
            silent.drone->silent["releaseLease"] = -1;
        });

        rig.leases->close(4000);    // a release of the mute one waits 5 s

        const auto ended = rig.events("lease_ended");
        QCOMPARE(ended.size(), 4);
        for (const QJsonObject &entry : ended)
            QCOMPARE(entry.value("reason").toString(),
                     entry.value("lease").toString() == first ? "lost"
                                                              : "released");
        for (quint32 port = 1; port <= 3; ++port)
            QVERIFY(!apart.drone->isLeased(port));
    }

    void closingReleasesThem()
    {
        QFETCH(QString, drone);
        QFETCH(int, ms);
        const bool released = drone == "answers" && ms > 0;
        DroneApart apart;
        QVERIFY(apart.drone);
        FakeDrone &fake = *apart.drone;
        fake.change([&fake] { fake.portIds = {1, 2, 3}; });
        Rig rig;
        QVERIFY(rig.start());
        const QString agent = rig.addAgent(fake);
        const QString first = rig.active(Rig::port(agent, 1));
        const QString second = rig.active(Rig::port(agent, 2), {}, kOther);
        QVERIFY(!first.isEmpty() && !second.isEmpty());
        QString third;
        if (released) {     // one that has no answer yet
            fake.change([&fake] { fake.slowMs["acquireLease"] = 300; });
            third = rig.ask(Rig::port(agent, 3));
        } else if (drone == "mute") {
            fake.change([&fake] { fake.silent["releaseLease"] = -1; });
        }

        QElapsedTimer timer;
        timer.start();
        rig.leases->close(ms);      // no event loop: it does not count on one
        // Once for all; a release of the mute one waits 5 s
        QVERIFY2(timer.elapsed() < (released ? 20000 : 4000),
                 QByteArray::number(timer.elapsed()).constData());
        QVERIFY(rig.all().isEmpty());
        const auto ended = rig.events("lease_ended");
        QCOMPARE(ended.size(), released ? 3 : 2);
        for (const QJsonObject &entry : ended) {
            QCOMPARE(entry.value("reason").toString(),
                     released ? "released" : "lost");
            QCOMPARE(entry.value("code").toString(),
                     released ? "" : "closing");
        }
        for (quint32 port : {1u, 2u})
            QCOMPARE(fake.isLeased(port), !released);
        if (released)
            QVERIFY(!fake.isLeased(3));
        const ApiReply refused = rig.post(Rig::port(agent, 1));
        QCOMPARE(refused.status, 503);
        QCOMPARE(codeOf(refused), "closing");
        QCOMPARE(rig.leases->release(first, kOperator).status, 404);
    }
};

QTEST_GUILESS_MAIN(TestLeaseManager)
#include "tst_leasemanager.moc"
