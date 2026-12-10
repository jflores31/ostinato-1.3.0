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

// Memory limit of the packet list of a port: buffer of a packet sequence,
// reservations against the limit and the PacketList/MaxMemory setting
// (server/packetlistmemory.h)
#include "packetlistmemory.h"

#include <QtTest>

#include <limits>

constexpr quint64 kMiB = 1024 * 1024;
constexpr quint64 kGiB = 1024 * kMiB;

class TestPacketListMemory : public QObject
{
    Q_OBJECT

private slots:
    void sequenceBufferSize_data();
    void sequenceBufferSize();

    void reserveWithinLimit();
    void reserveNoLimit();
    void reserveNeverOverflows();
    void releaseAndClear();

    void limitFromSetting_data();
    void limitFromSetting();

    void physicalMemoryKnown();
};

void TestPacketListMemory::sequenceBufferSize_data()
{
    constexpr quint64 kMax = (std::numeric_limits<quint64>::max)();

    QTest::addColumn<quint64>("packets");
    QTest::addColumn<quint64>("perPacketBytes");
    QTest::addColumn<quint64>("expected");

    QTest::newRow("1 packet") << quint64(1) << quint64(16416)
                              << quint64(16416);
    QTest::newRow("63 packets") << quint64(63) << quint64(16416)
                                << quint64(1034208);
    QTest::newRow("64 packets") << quint64(64) << quint64(16416)
                                << quint64(1048576);
    QTest::newRow("0 packets") << quint64(0) << quint64(16416)
                               << quint64(1048576);
    QTest::newRow("UINT64_MAX packets") << kMax << quint64(16416)
                                        << quint64(1048576);
    QTest::newRow("0 bytes") << quint64(5) << quint64(0) << quint64(1048576);
    QTest::newRow("UINT64_MAX bytes") << quint64(2) << kMax
                                      << quint64(1048576);
}

void TestPacketListMemory::sequenceBufferSize()
{
    QFETCH(quint64, packets);
    QFETCH(quint64, perPacketBytes);
    QFETCH(quint64, expected);

    QCOMPARE(packetSequenceBufferSize(packets, perPacketBytes), expected);
}

void TestPacketListMemory::reserveWithinLimit()
{
    PacketListMemory mem;
    mem.setLimit(3 * kMiB);

    QVERIFY(mem.reserve(kMiB));
    QVERIFY(mem.reserve(kMiB));
    QVERIFY(mem.reserve(kMiB));
    QCOMPARE(mem.used(), 3 * kMiB);
    QVERIFY(!mem.limitReached());

    QVERIFY(!mem.reserve(kMiB));
    QCOMPARE(mem.used(), 3 * kMiB);
    QVERIFY(mem.limitReached());
}

void TestPacketListMemory::reserveNoLimit()
{
    constexpr quint64 kMax = (std::numeric_limits<quint64>::max)();
    PacketListMemory mem;
    mem.setLimit(0);

    QVERIFY(mem.reserve(kMax));
    QVERIFY(mem.reserve(1));
    QCOMPARE(mem.used(), kMax);
    QVERIFY(!mem.limitReached());
}

void TestPacketListMemory::reserveNeverOverflows()
{
    constexpr quint64 kMax = (std::numeric_limits<quint64>::max)();
    PacketListMemory mem;
    mem.setLimit(10);

    QVERIFY(!mem.reserve(kMax));
    QCOMPARE(mem.used(), quint64(0));

    QVERIFY(mem.reserve(10));
    QVERIFY(!mem.reserve(1));
}

void TestPacketListMemory::releaseAndClear()
{
    PacketListMemory mem;
    mem.setLimit(10);

    QVERIFY(mem.reserve(6));
    mem.release(4);
    QCOMPARE(mem.used(), quint64(2));

    mem.release(5);
    QCOMPARE(mem.used(), quint64(0));

    QVERIFY(!mem.reserve(20));
    QVERIFY(mem.limitReached());

    mem.clear();
    QCOMPARE(mem.used(), quint64(0));
    QVERIFY(!mem.limitReached());
    QCOMPARE(mem.limit(), quint64(10));
}

void TestPacketListMemory::limitFromSetting_data()
{
    QTest::addColumn<QVariant>("value");
    QTest::addColumn<quint64>("physical");
    QTest::addColumn<bool>("valid");
    QTest::addColumn<quint64>("expected");

    QTest::newRow("missing") << QVariant() << 16 * kGiB << true << 8 * kGiB;
    QTest::newRow("512") << QVariant("512") << 16 * kGiB << true
                         << 512 * kMiB;
    QTest::newRow("integer 256") << QVariant(256) << 16 * kGiB << true
                                 << 256 * kMiB;
    QTest::newRow("0 is no limit") << QVariant("0") << 16 * kGiB << true
                                   << quint64(0);
    QTest::newRow("abc") << QVariant("abc") << 16 * kGiB << false
                         << 8 * kGiB;
    QTest::newRow("-1") << QVariant("-1") << 16 * kGiB << false << 8 * kGiB;
    QTest::newRow("empty") << QVariant("") << 16 * kGiB << false << 8 * kGiB;
    QTest::newRow("1.5") << QVariant("1.5") << 16 * kGiB << false
                         << 8 * kGiB;
    QTest::newRow("largest whole MiB")
        << QVariant("17592186044415") << 16 * kGiB << true
        << (quint64(17592186044415ULL) << 20);
    QTest::newRow("one MiB above the largest")
        << QVariant("17592186044416") << 16 * kGiB << false << 8 * kGiB;
    QTest::newRow("missing, physical unknown") << QVariant() << quint64(0)
                                               << true << quint64(0);
    QTest::newRow("abc, physical unknown") << QVariant("abc") << quint64(0)
                                           << false << quint64(0);
}

void TestPacketListMemory::limitFromSetting()
{
    QFETCH(QVariant, value);
    QFETCH(quint64, physical);
    QFETCH(bool, valid);
    QFETCH(quint64, expected);

    bool settingValid = !valid;

    QCOMPARE(packetListMemoryLimit(value, physical, &settingValid), expected);
    QCOMPARE(settingValid, valid);
}

void TestPacketListMemory::physicalMemoryKnown()
{
    QVERIFY(physicalMemoryBytes() > 0);
}

QTEST_GUILESS_MAIN(TestPacketListMemory)
#include "tst_packetlistmemory.moc"
