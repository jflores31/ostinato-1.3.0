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

// burstPacketSplit() and appendTtagMarkers() (server/packetlistcount.h): the
// packet counts of a stream sent in bursts in 64 bits, and the T-Tag marker
// positions of the packet list of drone.
#include "packetlistcount.h"

#include <QtTest>

#include <cmath>
#include <limits>

class TestPacketListCount : public QObject
{
    Q_OBJECT

private slots:
    void burstSplit_data();
    void burstSplit();

    void ttagMarkersEveryInterval();
    void ttagMarkersIntervalBelowOne();
    void ttagMarkersInfiniteInterval();
    void ttagMarkersAbove32Bits();
    void ttagMarkersCapped();
};

void TestPacketListCount::burstSplit_data()
{
    QTest::addColumn<quint64>("setSize");
    QTest::addColumn<quint32>("burstSize");
    QTest::addColumn<quint32>("numBursts");
    QTest::addColumn<quint64>("n");
    QTest::addColumn<quint64>("x");
    QTest::addColumn<quint64>("y");

    // 10^10 packets: the product does not fit in 32 bits
    QTest::newRow("10^10 packets")
        << quint64(100000) << quint32(100000) << quint32(100000)
        << quint64(100000) << quint64(100000) << quint64(0);
    QTest::newRow("2^32-1 squared")
        << quint64(4294967295) << quint32(4294967295) << quint32(4294967295)
        << quint64(4294967295) << quint64(4294967295) << quint64(0);
    QTest::newRow("set repeats, then a rest")
        << quint64(30) << quint32(10) << quint32(7)
        << quint64(2) << quint64(30) << quint64(10);
    QTest::newRow("less than one set")
        << quint64(30) << quint32(10) << quint32(2)
        << quint64(0) << quint64(0) << quint64(20);
    QTest::newRow("one packet")
        << quint64(1) << quint32(1) << quint32(1)
        << quint64(1) << quint64(1) << quint64(0);
}

void TestPacketListCount::burstSplit()
{
    QFETCH(quint64, setSize);
    QFETCH(quint32, burstSize);
    QFETCH(quint32, numBursts);
    QFETCH(quint64, n);
    QFETCH(quint64, x);
    QFETCH(quint64, y);

    const PacketSetSplit s = burstPacketSplit(setSize, burstSize, numBursts);

    QCOMPARE(s.n, n);
    QCOMPARE(s.x, x);
    QCOMPARE(s.y, y);
    QCOMPARE(s.n * s.x + s.y, quint64(burstSize) * numBursts);
}

void TestPacketListCount::ttagMarkersEveryInterval()
{
    QList<uint> m;

    QVERIFY(appendTtagMarkers(&m, 100, 25, 10));

    QCOMPARE(m, (QList<uint>{100, 110, 120}));
}

void TestPacketListCount::ttagMarkersIntervalBelowOne()
{
    const double intervals[] = {0.5, 0.0,
                                std::numeric_limits<double>::quiet_NaN()};
    for (double interval : intervals) {
        QList<uint> m;

        QVERIFY(appendTtagMarkers(&m, 7, 3, interval));

        QCOMPARE(m, (QList<uint>{7, 8, 9}));
    }
}

void TestPacketListCount::ttagMarkersInfiniteInterval()
{
    QList<uint> m;

    QVERIFY(appendTtagMarkers(&m, 5, 10,
                              std::numeric_limits<double>::infinity()));

    QCOMPARE(m, (QList<uint>{5}));
}

void TestPacketListCount::ttagMarkersAbove32Bits()
{
    QList<uint> m;

    QVERIFY(appendTtagMarkers(&m, 4000000000ULL, 3000000000ULL, 1e9));

    QCOMPARE(m.size(), 3);
    // The positions wrap at 2^32; the TX thread only uses the differences
    QCOMPARE(uint(m.at(1) - m.at(0)), 1000000000u);
    QCOMPARE(uint(m.at(2) - m.at(1)), 1000000000u);
}

void TestPacketListCount::ttagMarkersCapped()
{
    {
        QList<uint> m(kMaxTtagMarkers - 1, 0);

        QVERIFY(!appendTtagMarkers(&m, 0, 10, 1));

        QCOMPARE(m.size(), kMaxTtagMarkers);
    }
    {
        QList<uint> m;

        QVERIFY(!appendTtagMarkers(&m, 0, 18446744065119617025ULL, 1));

        QCOMPARE(m.size(), kMaxTtagMarkers);
    }
}

QTEST_APPLESS_MAIN(TestPacketListCount)

#include "tst_packetlistcount.moc"
