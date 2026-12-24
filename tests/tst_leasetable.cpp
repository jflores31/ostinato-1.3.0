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

// Unit tests for the port reservations of drone (server/leasetable.*). The
// clock is a variable of the test: only manyThreads takes real time.

#include "leasetable.h"

#include <QElapsedTimer>
#include <QThread>
#include <QtTest>

#include <algorithm>
#include <atomic>
#include <memory>
#include <vector>

using Access = LeaseTable::Access;
using Ports = QList<int>;

namespace {

Ports sorted(Ports ports)
{
    std::sort(ports.begin(), ports.end());
    return ports;
}

// The ports of all the broken leases
Ports portsOf(const QList<LeaseTable::Broken> &broken)
{
    Ports ports;
    for (const LeaseTable::Broken &lease : broken)
        ports += lease.ports;
    return ports;
}

Ports sorted(const QList<LeaseTable::Broken> &broken)
{
    return sorted(portsOf(broken));
}

} // namespace

class TestLeaseTable : public QObject
{
    Q_OBJECT

private:
    std::atomic<qint64> now_{0};
    std::function<qint64()> clock() { return [this]() { return now_.load(); }; }

private slots:
    void init() { now_ = 1000; }

    void allOrNothing()
    {
        LeaseTable t(clock());
        const auto a = t.acquire({1}, "ana", 10000, 1);
        QCOMPARE(a.code, QString());
        QCOMPARE(a.ports, Ports{1});
        QCOMPARE(a.ttlMs, 10000);
        QCOMPARE(a.id.size(), 16);

        const auto b = t.acquire({0, 1, 2}, "bob", 10000, 2);
        QCOMPARE(b.code, QString("port_leased"));
        QCOMPARE(b.error, QString("Port 1: leased by \"ana\""));
        QVERIFY(b.id.isEmpty());
        QVERIFY(b.ports.isEmpty());
        QCOMPARE(t.access(0, 2), Access::Free);
        QCOMPARE(t.access(2, 2), Access::Free);
        QCOMPARE(t.access(1, 1), Access::Owner);
        QCOMPARE(t.access(1, 2), Access::Leased);

        // The owner may take a second lease of other ports, not of these
        QCOMPARE(t.acquire({2}, "ana", 10000, 1).code, QString());
        QCOMPARE(t.acquire({1}, "ana", 10000, 1).code, QString("port_leased"));
    }

    // For the audit log of drone: the name as the table keeps it
    void grantAndReleaseTellTheOwner()
    {
        LeaseTable t(clock());
        const auto a = t.acquire({1, 2}, "an\na", 10000, 1);
        QCOMPARE(a.owner, QString("ana"));
        QCOMPARE(t.renew(a.id, 10000, 1).owner, QString("ana"));
        QCOMPARE(t.acquire({1}, "bob", 10000, 2).owner, QString());

        LeaseTable::Broken released{"nobody", {9}};
        QVERIFY(!t.release(QByteArray(16, '\0'), &released));
        QCOMPARE(released.owner, QString("nobody"));
        QVERIFY(t.release(a.id, &released));
        QCOMPARE(released.owner, QString("ana"));
        QCOMPARE(released.ports, (Ports{1, 2}));

        const auto b = t.acquire({1}, "", 10000, 2);
        QCOMPARE(b.owner, QString("unnamed"));
        QVERIFY(t.release(b.id));   // nothing asked about it
    }

    void badRequestRefused()
    {
        LeaseTable t(clock());
        const auto none = t.acquire({}, "ana", 10000, 1);
        QCOMPARE(none.code, QString("invalid_request"));
        QVERIFY(!none.error.isEmpty());

        const auto negative = t.acquire({0, -1}, "ana", 10000, 1);
        QCOMPARE(negative.code, QString("invalid_request"));
        QCOMPARE(t.access(0, 1), Access::Free);
    }

    void duplicatePortsCountOnce()
    {
        LeaseTable t(clock());
        const auto a = t.acquire({3, 1, 3, 1, 1}, "ana", 10000, 1);
        QCOMPARE(a.code, QString());
        QCOMPARE(a.ports, (Ports{3, 1}));
        QCOMPARE(sorted(t.takeAway({1, 1, 3})), (Ports{1, 3}));
    }

    void ttlClamped()
    {
        LeaseTable t(clock());
        QCOMPARE(t.acquire({0}, "a", 1, 1).ttlMs, LeaseTable::kMinTtlMs);
        QCOMPARE(t.acquire({1}, "a", -7, 1).ttlMs, LeaseTable::kDefaultTtlMs);
        QCOMPARE(t.acquire({2}, "a", 0, 1).ttlMs, LeaseTable::kDefaultTtlMs);
        const auto a = t.acquire({3}, "a", 100000000, 1);
        QCOMPARE(a.ttlMs, LeaseTable::kMaxTtlMs);
        QCOMPARE(t.renew(a.id, 6000, 1).ttlMs, 6000);
        QCOMPARE(t.holder(3)->ttlMs, 6000);
        QCOMPARE(t.renew(a.id, 1, 1).ttlMs, LeaseTable::kMinTtlMs);
        QCOMPARE(t.renew(a.id, 0, 1).ttlMs, LeaseTable::kDefaultTtlMs);
    }

    void ownerIsCleaned_data()
    {
        QTest::addColumn<QString>("given");
        QTest::addColumn<QString>("kept");

        QTest::newRow("plain") << "ostinato-cli: job 1"
                               << "ostinato-cli: job 1";
        QTest::newRow("empty") << QString() << "unnamed";
        QTest::newRow("control")
            << QString::fromUtf8("a\r\n\tb\x1b[2J\xc2\x85" "c") << "ab[2Jc";
        // U+202E right to left override, U+200B zero width space
        QTest::newRow("format")
            << QString::fromUtf8("a\xe2\x80\xae" "b\xe2\x80\x8b") << "ab";
        // U+2028 line and U+2029 paragraph separators
        QTest::newRow("separators")
            << QString::fromUtf8("a\xe2\x80\xa8" "b\xe2\x80\xa9" "c") << "abc";
        // U+E0041, a format character outside the BMP
        QTest::newRow("format, surrogate pair")
            << QString::fromUtf8("a\xf3\xa0\x81\x81" "b") << "ab";
        QTest::newRow("only removed")
            << QString::fromUtf8("\n\xe2\x80\xae") << "unnamed";
        QTest::newRow("64") << QString(64, 'x') << QString(64, 'x');
        QTest::newRow("65") << QString(65, 'x') << QString(64, 'x');
        QTest::newRow("removed ones do not count")
            << QString("\n") + QString(64, 'x') << QString(64, 'x');
        // U+1F600: the cut does not leave half of it
        const QString face = QString::fromUtf8("\xf0\x9f\x98\x80");
        QTest::newRow("surrogate pair at the cut")
            << QString(63, 'x') + face + "y" << QString(63, 'x') + face;
    }

    void ownerIsCleaned()
    {
        QFETCH(QString, given);
        QFETCH(QString, kept);

        LeaseTable t(clock());
        QCOMPARE(t.acquire({1}, given, 10000, 1).code, QString());
        QVERIFY(t.holder(1).has_value());
        QCOMPARE(t.holder(1)->owner, kept);
    }

    void anyCallOfTheOwnerRenews()
    {
        LeaseTable t(clock());
        t.acquire({1}, "ana", 10000, 1);

        now_ += 8000;
        t.callStarted(2);   // another one: it renews nothing of connection 1
        t.callEnded(2);
        t.callStarted(1);
        t.callEnded(1);

        now_ += 9999;
        QVERIFY(t.takeExpired().isEmpty());
        now_ += 1;
        QCOMPARE(portsOf(t.takeExpired()),Ports{1});
    }

    void callInProgressDoesNotExpire()
    {
        LeaseTable t(clock());
        t.acquire({1}, "ana", 10000, 1);

        t.callStarted(1);
        t.callStarted(1);   // calls of a connection may overlap
        now_ += 60000;
        QVERIFY(t.takeExpired().isEmpty());
        t.callEnded(1);
        now_ += 60000;
        QVERIFY(t.takeExpired().isEmpty());
        QCOMPARE(t.access(1, 1), Access::Owner);
        t.callEnded(1);

        // The term starts again when the last one ends
        now_ += 9999;
        QVERIFY(t.takeExpired().isEmpty());
        now_ += 1;
        QCOMPARE(portsOf(t.takeExpired()),Ports{1});

        // An end without a start does not count as one call less
        t.stopped({1});
        t.acquire({1}, "ana", 10000, 1);
        t.callEnded(1);
        t.callStarted(1);
        now_ += 60000;
        QVERIFY(t.takeExpired().isEmpty());
    }

    // Overdue and not collected yet: still alive, for everybody
    void overdueLeaseIsAliveUntilTaken()
    {
        LeaseTable t(clock());
        const auto a = t.acquire({1}, "ana", 10000, 1);
        now_ += 60000;

        QCOMPARE(t.access(1, 1), Access::Owner);
        QCOMPARE(t.access(1, 2), Access::Leased);
        QCOMPARE(t.acquire({1}, "bob", 10000, 2).code, QString("port_leased"));
        QVERIFY(t.holder(1).has_value());

        QCOMPARE(t.renew(a.id, 10000, 1).code, QString());
        QVERIFY(t.takeExpired().isEmpty());

        now_ += 60000;
        t.callStarted(1);
        QVERIFY(t.takeExpired().isEmpty());
        t.callEnded(1);
        QVERIFY(t.takeExpired().isEmpty());
    }

    void renewFromOtherConnection()
    {
        LeaseTable t(clock());
        const auto a = t.acquire({1, 2}, "ana", 10000, 1);

        now_ += 8000;
        const auto r = t.renew(a.id, 10000, 2);
        QCOMPARE(r.code, QString());
        QCOMPARE(r.id, a.id);
        QCOMPARE(r.ports, (Ports{1, 2}));
        QCOMPARE(t.access(1, 2), Access::Owner);
        QCOMPARE(t.access(1, 1), Access::Leased);

        now_ += 9999;
        QVERIFY(t.takeExpired().isEmpty());
        now_ += 1;
        QCOMPARE(sorted(t.takeExpired()), (Ports{1, 2}));
        // Lost for the one that had it at the end
        QCOMPARE(t.access(1, 2), Access::Lost);
        QCOMPARE(t.access(1, 1), Access::Leased);

        // A renewal ends what that connection had lost of those ports
        t.stopped({1, 2});
        const auto b = t.acquire({1}, "bob", 10000, 3);
        QCOMPARE(t.renew(b.id, 10000, 2).code, QString());
        QVERIFY(t.release(b.id));
        QCOMPARE(t.access(1, 2), Access::Free);
        QCOMPARE(t.access(2, 2), Access::Lost);
    }

    void wrongIdRefused()
    {
        LeaseTable t(clock());
        const auto a = t.acquire({1}, "ana", 10000, 1);
        const auto b = t.acquire({2}, "ana", 10000, 1);
        const auto c = t.acquire({3}, "ana", 300000, 1);
        QVERIFY(a.id != b.id && b.id != c.id && a.id != c.id);

        const auto unknown = t.renew(QByteArray(16, '\0'), 10000, 1);
        QCOMPARE(unknown.code, QString("lease_expired"));
        QVERIFY(!unknown.error.isEmpty());
        QVERIFY(unknown.id.isEmpty());
        QVERIFY(unknown.ports.isEmpty());
        QVERIFY(!t.release(QByteArray(16, '\0')));
        QVERIFY(!t.release(QByteArray()));

        QVERIFY(t.release(a.id));
        now_ += 60000;
        t.takeExpired();    // b
        for (const QByteArray &id : {a.id, b.id}) {
            const auto g = t.renew(id, 10000, 1);
            QCOMPARE(g.code, unknown.code);
            QCOMPARE(g.error, unknown.error);
            QVERIFY(!t.release(id));
        }
        QCOMPARE(t.access(3, 1), Access::Owner);
    }

    void lostUntilAcquiredAgain()
    {
        LeaseTable t(clock());
        t.acquire({1, 2}, "ana", 10000, 1);
        now_ += 10000;
        QCOMPARE(sorted(t.takeExpired()), (Ports{1, 2}));
        t.stopped({1, 2});

        QCOMPARE(t.access(1, 1), Access::Lost);
        QCOMPARE(t.access(1, 2), Access::Free);
        // Still lost while another one holds it
        const auto b = t.acquire({1}, "bob", 10000, 2);
        QCOMPARE(t.access(1, 1), Access::Lost);
        QCOMPARE(t.access(1, 2), Access::Owner);
        t.release(b.id);
        QCOMPARE(t.access(1, 1), Access::Lost);

        // A lease given up before confirming it changes nothing
        t.release(t.acquire({1, 3}, "ana", 10000, 1).id);
        QCOMPARE(t.access(1, 1), Access::Lost);
        QCOMPARE(t.access(3, 1), Access::Free);

        const auto a = t.acquire({1}, "ana", 10000, 1);
        QCOMPARE(a.code, QString());
        QCOMPARE(t.access(1, 1), Access::Owner);
        t.confirm(a.id);
        QCOMPARE(t.access(1, 1), Access::Owner);
        t.release(a.id);
        QCOMPARE(t.access(1, 1), Access::Free);
        QCOMPARE(t.access(2, 1), Access::Lost);     // only that port
    }

    void takenAwayBeforeConfirmingIsLost()
    {
        LeaseTable t(clock());
        const auto a = t.acquire({1}, "ana", 10000, 1);
        t.takeAway({1});
        t.stopped({1});
        t.confirm(a.id);
        QCOMPARE(t.access(1, 1), Access::Lost);
    }

    void closedConnectionLosesNothing()
    {
        LeaseTable t(clock());
        const auto a = t.acquire({1}, "ana", 10000, 1);
        t.connectionClosed(1);
        // The lease goes on, and it is nobody's: not even of the "not known"
        QCOMPARE(t.access(1, 1), Access::Leased);
        QCOMPARE(t.access(1, 0), Access::Leased);
        QCOMPARE(t.holder(1)->owner, QString("ana"));
        now_ += 10000;
        QCOMPARE(portsOf(t.takeExpired()),Ports{1});
        QCOMPARE(t.access(1, 1), Access::Leased);   // being stopped, not lost
        t.stopped({1});
        QCOMPARE(t.access(1, 1), Access::Free);
        QCOMPARE(t.renew(a.id, 10000, 2).code, QString("lease_expired"));

        // What it had lost is forgotten
        t.acquire({2}, "bob", 10000, 2);
        now_ += 10000;
        t.takeExpired();
        t.stopped({2});
        QCOMPARE(t.access(2, 2), Access::Lost);
        t.connectionClosed(2);
        QCOMPARE(t.access(2, 2), Access::Free);

        // A lease that moved with renew() stays with the new connection
        const auto c = t.acquire({3}, "cleo", 10000, 3);
        t.renew(c.id, 10000, 4);
        t.connectionClosed(3);
        QCOMPARE(t.access(3, 4), Access::Owner);
        now_ += 10000;
        QCOMPARE(portsOf(t.takeExpired()),Ports{3});
        QCOMPARE(t.access(3, 4), Access::Lost);

        // The calls of a closed connection protect nothing
        t.callStarted(5);
        t.acquire({4}, "eva", 10000, 5);
        t.connectionClosed(5);
        now_ += 10000;
        QCOMPARE(portsOf(t.takeExpired()),Ports{4});
    }

    void stoppingPortIsNobodys_data()
    {
        QTest::addColumn<bool>("away");
        QTest::newRow("expired") << false;
        QTest::newRow("taken away") << true;
    }

    void stoppingPortIsNobodys()
    {
        QFETCH(bool, away);

        LeaseTable t(clock());
        const auto a = t.acquire({1}, "ana", 10000, 1);
        now_ += 10000;
        QCOMPARE(portsOf(away ? t.takeAway({1}) : t.takeExpired()), Ports{1});

        QCOMPARE(t.access(1, 1), Access::Lost);
        QCOMPARE(t.access(1, 2), Access::Leased);
        QCOMPARE(t.access(1, 0), Access::Leased);
        QVERIFY(!t.holder(1).has_value());
        const auto b = t.acquire({0, 1}, "bob", 10000, 2);
        QCOMPARE(b.code, QString("port_leased"));
        QCOMPARE(t.access(0, 2), Access::Free);
        QCOMPARE(t.acquire({1}, "ana", 10000, 1).code, QString("port_leased"));
        QCOMPARE(t.renew(a.id, 10000, 1).code, QString("lease_expired"));

        t.stopped({1});
        QCOMPARE(t.access(1, 2), Access::Free);
        QCOMPARE(t.acquire({1}, "bob", 10000, 2).code, QString());
    }

    void releaseLeavesNothingLost()
    {
        LeaseTable t(clock());
        const auto a = t.acquire({1}, "ana", 10000, 1);
        QVERIFY(t.release(a.id));
        QCOMPARE(t.access(1, 1), Access::Free);
        QCOMPARE(t.access(1, 2), Access::Free);
        QVERIFY(!t.holder(1).has_value());
        QVERIFY(!t.release(a.id));
        now_ += 60000;
        QVERIFY(t.takeExpired().isEmpty());
        QCOMPARE(t.acquire({1}, "bob", 10000, 2).code, QString());
    }

    void takeAwayBreaksTheWholeLease()
    {
        LeaseTable t(clock());
        t.acquire({1, 2, 3}, "ana", 10000, 1);
        t.acquire({4, 5}, "bob", 10000, 2);
        const auto c = t.acquire({6}, "cleo", 10000, 3);

        QVERIFY(t.takeAway({0, 9}).isEmpty());
        QCOMPARE(sorted(t.takeAway({2, 3, 4, 0})), (Ports{1, 2, 3, 4, 5}));
        QCOMPARE(t.access(1, 1), Access::Lost);
        QCOMPARE(t.access(5, 2), Access::Lost);
        QCOMPARE(t.access(6, 3), Access::Owner);
        QCOMPARE(t.access(0, 1), Access::Free);
        // Being stopped already: it is not given twice
        QVERIFY(t.takeAway({1, 4}).isEmpty());
        QVERIFY(t.release(c.id));
    }

    void takeExpiredOnce()
    {
        LeaseTable t(clock());
        t.acquire({1}, "ana", 10000, 1);
        t.acquire({2}, "bob", 20000, 2);
        QVERIFY(t.takeExpired().isEmpty());
        now_ += 10000;
        QCOMPARE(portsOf(t.takeExpired()),Ports{1});
        QVERIFY(t.takeExpired().isEmpty());
        now_ += 10000;
        QCOMPARE(portsOf(t.takeExpired()),Ports{2});
        QVERIFY(t.takeExpired().isEmpty());
    }

    // One by one, each with the owner drone names when it stops its ports
    void brokenLeasesKeepTheirOwner()
    {
        LeaseTable t(clock());
        t.acquire({2, 1}, "ana", 10000, 1);
        t.acquire({3}, "bob", 20000, 2);
        t.acquire({4}, "cleo", 30000, 3);

        const auto away = t.takeAway({3, 1});
        QCOMPARE(away.size(), 2);
        QCOMPARE(away.at(0).owner, QString("bob"));
        QCOMPARE(away.at(0).ports, Ports{3});
        QCOMPARE(away.at(1).owner, QString("ana"));
        QCOMPARE(away.at(1).ports, (Ports{2, 1}));

        now_ += 30000;
        const auto expired = t.takeExpired();
        QCOMPARE(expired.size(), 1);
        QCOMPARE(expired.at(0).owner, QString("cleo"));
        QCOMPARE(expired.at(0).ports, Ports{4});
    }

    // 8 threads, a connection each, over the same ports: what one acquired is
    // only ever its own, or lost. For the sanitizers too
    void manyThreads()
    {
        LeaseTable t(clock());
        std::atomic<int> granted{0}, taken{0}, wrong{0};

        std::vector<std::unique_ptr<QThread>> threads;
        for (quint64 connection = 1; connection <= 8; connection++) {
            threads.emplace_back(QThread::create([&, connection]() {
                QElapsedTimer run;
                run.start();
                for (int i = 0; run.elapsed() < 2000; i++) {
                    const int port = int((i + connection) % 4);
                    const auto g = t.acquire({port, (port + 1) % 4}, "x",
                                             5000, connection);
                    if (g.code.isEmpty()) {
                        granted++;
                        t.callStarted(connection);
                        const Access mine = t.access(port, connection);
                        if (mine != Access::Owner && mine != Access::Lost)
                            wrong++;
                        t.holder(port);
                        t.renew(g.id, 5000, connection);
                        t.callEnded(connection);
                    }
                    now_ += 7;
                    QList<int> stop;
                    if (i % 11 == 0)
                        stop = portsOf(t.takeAway({port}));
                    else if (i % 5 == 0)
                        stop = portsOf(t.takeExpired());
                    taken += int(stop.size());
                    t.stopped(stop);
                    if (g.code.isEmpty() && i % 3 == 0)
                        t.release(g.id);    // the rest expire
                    if (i % 97 == 0)
                        t.connectionClosed(connection);
                }
            }));
            threads.back()->start();
        }
        for (auto &thread : threads)
            QVERIFY(thread->wait(30000));

        QCOMPARE(wrong.load(), 0);
        QVERIFY(granted.load() > 0);
        QVERIFY(taken.load() > 0);

        // Nothing is left stuck
        for (quint64 connection = 1; connection <= 8; connection++)
            t.connectionClosed(connection);
        now_ += LeaseTable::kMaxTtlMs;
        t.stopped(portsOf(t.takeExpired()));
        QCOMPARE(t.acquire({0, 1, 2, 3}, "y", 5000, 9).code, QString());
    }
};

QTEST_GUILESS_MAIN(TestLeaseTable)
#include "tst_leasetable.moc"
