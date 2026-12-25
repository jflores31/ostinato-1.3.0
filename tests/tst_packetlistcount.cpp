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

// burstPacketSplit(), appendTtagMarkers() and the T-Tag helpers
// (server/packetlistcount.h): the packet counts of a stream sent in bursts in
// 64 bits, and the T-Tag marker positions and repeat factor of the packet
// list of drone.
#include "packetlistcount.h"

#include <QRandomGenerator>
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

    void ttagIntervalPerPacket();
    void ttagIntervalBursts_data();
    void ttagIntervalBursts();
    void ttagMarkersAtBurstStarts();
    void streamDuration_data();
    void streamDuration();
    void streamDurationNoOverflow();
    void ttagRepeatPasses_data();
    void ttagRepeatPasses();

    void interleavedSchedule();
    void interleavedGapSplit();
    void interleavedSkippedKeepsSchedule();
    void interleavedStop();
    void interleavedZeroMinGap();
    void interleavedDueAcrossSecond();
    void interleavedRatesOverTenSeconds();
    void interleavedPlanAsToday_data();
    void interleavedPlanAsToday();
    void streamThatSendsNothingIsLeftOut();
    void defaultPlanUnchanged_data() { interleavedPlanAsToday_data(); }
    void defaultPlanUnchanged();
    void usualPlanDeviation();
    void exactPlanCountsAsTheWalk();
    void exactPlan_data();
    void exactPlan();
};

namespace {

// One visit of forEachInterleavedPacket(): (stream, index, sec.nsec) and the
// scheduled time of the burst
struct Visit {
    int stream;
    quint64 index;
    quint64 sec, nsec;
    quint64 burstSec, burstNsec;
};

InterleavedStream perPacket(quint64 ipg)
{
    InterleavedStream s;
    s.ipg1 = s.ipg2 = ipg;
    return s;
}

// The deviation from its rate of what the walk of a turn takes from a stream
double walkedDeviationPct(const InterleavedRate &rate,
                          const InterleavedPlan &plan, int stream)
{
    quint64 packets = 0;
    forEachInterleavedPacket(plan.streams, plan.minGap,
        plan.durationNs / 1000000000, plan.durationNs % 1000000000,
        [&](int i, quint64, quint64, quint64, quint64, quint64) {
            if (i == stream)
                packets++;
            return InterleavedVisit::Added;
        });
    const double sends =
        double(packets) / double(plan.streams.at(stream).burstSize);
    return std::abs(sends * 1e9 / double(plan.durationNs) / rate.rate - 1)
        * 100;
}

} // namespace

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

void TestPacketListCount::ttagIntervalPerPacket()
{
    QCOMPARE(ttagMarkerInterval(5e9, 1000000, 1), 5000.0);
}

void TestPacketListCount::ttagIntervalBursts_data()
{
    QTest::addColumn<double>("intervalNs");
    QTest::addColumn<quint64>("loopDelayNs");
    QTest::addColumn<quint64>("groupSize");
    QTest::addColumn<double>("expected");

    QTest::newRow("5 bursts") << 5e9 << quint64(1000000000) << quint64(10)
                              << 50.0;
    QTest::newRow("1.67 bursts counts one")
        << 5e9 << quint64(3000000000) << quint64(10) << 10.0;
    QTest::newRow("at least one burst")
        << 5e9 << quint64(7000000000) << quint64(10) << 10.0;
    QTest::newRow("group of 0 counts as 1")
        << 5e9 << quint64(1000000000) << quint64(0) << 5.0;
}

void TestPacketListCount::ttagIntervalBursts()
{
    QFETCH(double, intervalNs);
    QFETCH(quint64, loopDelayNs);
    QFETCH(quint64, groupSize);
    QFETCH(double, expected);

    QCOMPARE(ttagMarkerInterval(intervalNs, loopDelayNs, groupSize), expected);
}

void TestPacketListCount::ttagMarkersAtBurstStarts()
{
    QList<uint> m;

    QVERIFY(appendTtagMarkers(&m, 0, 200, ttagMarkerInterval(5e9, 1e9, 10)));

    QCOMPARE(m, (QList<uint>{0, 50, 100, 150}));
    for (uint pos : m)
        QCOMPARE(pos % 10, 0u);
}

void TestPacketListCount::streamDuration_data()
{
    QTest::addColumn<quint64>("pktCount");
    QTest::addColumn<quint64>("loopDelayNs");
    QTest::addColumn<quint64>("groupSize");
    QTest::addColumn<double>("expected");

    QTest::newRow("bursts") << quint64(200) << quint64(1000000000)
                            << quint64(10) << 2e10;
    QTest::newRow("per packet") << quint64(200) << quint64(1000000)
                                << quint64(1) << 2e8;
    QTest::newRow("last burst rounds up")
        << quint64(25) << quint64(1000000000) << quint64(10) << 3e9;
    QTest::newRow("group of 0 counts as 1")
        << quint64(200) << quint64(1000000000) << quint64(0) << 2e11;
}

void TestPacketListCount::streamDuration()
{
    QFETCH(quint64, pktCount);
    QFETCH(quint64, loopDelayNs);
    QFETCH(quint64, groupSize);
    QFETCH(double, expected);

    QCOMPARE(streamDurationNs(pktCount, loopDelayNs, groupSize), expected);
}

void TestPacketListCount::streamDurationNoOverflow()
{
    // (2^32-1)^2 packets, 1e9 ns each: about 1.8e28, not exact but finite
    const double d = streamDurationNs(18446744065119617025ULL, 1000000000, 1);

    QVERIFY(std::isfinite(d));
    QVERIFY(d > 1e28);
}

void TestPacketListCount::ttagRepeatPasses_data()
{
    QTest::addColumn<double>("intervalNs");
    QTest::addColumn<double>("durationNs");
    QTest::addColumn<uint>("expected");

    QTest::newRow("long stream") << 5e9 << 2e10 << 1u;
    QTest::newRow("short stream") << 5e9 << 1e9 << 5u;
    QTest::newRow("1.25 passes") << 5e9 << 4e9 << 1u;
    QTest::newRow("zero duration") << 5e9 << 0.0 << 1u;
    QTest::newRow("NaN duration")
        << 5e9 << std::numeric_limits<double>::quiet_NaN() << 1u;
    QTest::newRow("tiny duration clamps") << 5e9 << 1e-3 << 4294967295u;
}

void TestPacketListCount::ttagRepeatPasses()
{
    QFETCH(double, intervalNs);
    QFETCH(double, durationNs);
    QFETCH(uint, expected);

    QCOMPARE(::ttagRepeatPasses(intervalNs, durationNs), expected);
}

// Two streams sent per packet every 300 and 500 ns, stepping 100 ns for 1000 ns
void TestPacketListCount::interleavedSchedule()
{
    const QList<InterleavedStream> streams = {perPacket(300), perPacket(500)};
    QList<Visit> visits;

    const bool done = forEachInterleavedPacket(streams, 100, 0, 1000,
            [&](int i, quint64 index, quint64 sec, quint64 nsec,
                quint64 bSec, quint64 bNsec) {
                visits.append({i, index, sec, nsec, bSec, bNsec});
                return InterleavedVisit::Added;
            });

    QVERIFY(done);
    const int stream[] = {0, 1, 0, 1, 0, 0};
    const quint64 index[] = {0, 0, 1, 1, 2, 3};
    const quint64 nsec[] = {0, 0, 300, 500, 600, 900};
    QCOMPARE(visits.size(), 6);
    for (int k = 0; k < 6; k++) {
        QCOMPARE(visits.at(k).stream, stream[k]);
        QCOMPARE(visits.at(k).index, index[k]);
        QCOMPARE(visits.at(k).sec, quint64(0));
        QCOMPARE(visits.at(k).nsec, nsec[k]);
        QCOMPARE(visits.at(k).burstSec, quint64(0));
        QCOMPARE(visits.at(k).burstNsec, nsec[k]);
    }
}

void TestPacketListCount::interleavedGapSplit()
{
    {
        // Per packet: the gap after packet 0 is ipg1 (1 < np1), then ipg2
        InterleavedStream s;
        s.ipg1 = 400;
        s.ipg2 = 300;
        s.np1 = 2;
        QList<quint64> times;

        forEachInterleavedPacket({s}, 100, 0, 1200,
                [&](int, quint64, quint64, quint64 nsec, quint64, quint64) {
                    times.append(nsec);
                    return InterleavedVisit::Added;
                });

        QCOMPARE(times, (QList<quint64>{0, 400, 700, 1000}));
    }
    {
        // Bursts of 2: the gap after burst 0 is ibg1 (1 < nb1), then ibg2
        InterleavedStream s;
        s.burstSize = 2;
        s.ibg1 = 500;
        s.ibg2 = 400;
        s.nb1 = 2;
        QList<quint64> index, times, burstTimes;

        forEachInterleavedPacket({s}, 100, 0, 1400,
                [&](int, quint64 i, quint64, quint64 nsec, quint64,
                    quint64 bNsec) {
                    index.append(i);
                    times.append(nsec);
                    burstTimes.append(bNsec);
                    return InterleavedVisit::Added;
                });

        QCOMPARE(index, (QList<quint64>{0, 1, 2, 3, 4, 5, 6, 7}));
        QCOMPARE(times, (QList<quint64>{0, 0, 500, 500, 900, 900, 1300, 1300}));
        QCOMPARE(burstTimes, times);
    }
}

// A skipped packet does not stall its stream: same visits, same times
void TestPacketListCount::interleavedSkippedKeepsSchedule()
{
    const QList<InterleavedStream> streams = {perPacket(300), perPacket(500)};
    QList<Visit> visits;
    int added = 0;

    const bool done = forEachInterleavedPacket(streams, 100, 0, 1000,
            [&](int i, quint64 index, quint64 sec, quint64 nsec,
                quint64 bSec, quint64 bNsec) {
                visits.append({i, index, sec, nsec, bSec, bNsec});
                if (i == 0 && index == 1)
                    return InterleavedVisit::Skipped;
                added++;
                return InterleavedVisit::Added;
            });

    QVERIFY(done);
    const int stream[] = {0, 1, 0, 1, 0, 0};
    const quint64 index[] = {0, 0, 1, 1, 2, 3};
    const quint64 nsec[] = {0, 0, 300, 500, 600, 900};
    QCOMPARE(visits.size(), 6);
    for (int k = 0; k < 6; k++) {
        QCOMPARE(visits.at(k).stream, stream[k]);
        QCOMPARE(visits.at(k).index, index[k]);
        QCOMPARE(visits.at(k).nsec, nsec[k]);
    }
    QCOMPARE(added, 5);
}

void TestPacketListCount::interleavedStop()
{
    const QList<InterleavedStream> streams = {perPacket(300), perPacket(500)};
    int visits = 0;

    const bool done = forEachInterleavedPacket(streams, 100, 0, 1000,
            [&](int, quint64, quint64, quint64, quint64, quint64) {
                visits++;
                return visits == 3 ? InterleavedVisit::Stop
                                   : InterleavedVisit::Added;
            });

    QVERIFY(!done);
    QCOMPARE(visits, 3);
}

void TestPacketListCount::interleavedZeroMinGap()
{
    QList<quint64> times;

    const bool done = forEachInterleavedPacket({perPacket(1)}, 0, 0, 3,
            [&](int, quint64, quint64, quint64 nsec, quint64, quint64) {
                times.append(nsec);
                return InterleavedVisit::Added;
            });

    QVERIFY(done);
    QCOMPARE(times, (QList<quint64>{0, 1, 2}));
}

// A burst scheduled past a second boundary is due once the step reaches it,
// even if the step's nanoseconds are lower than the scheduled ones
void TestPacketListCount::interleavedDueAcrossSecond()
{
    QList<Visit> visits;

    const bool done = forEachInterleavedPacket({perPacket(700'000'000)},
            500'000'000, 3, 0,
            [&](int i, quint64 index, quint64 sec, quint64 nsec,
                quint64 bSec, quint64 bNsec) {
                visits.append({i, index, sec, nsec, bSec, bNsec});
                return InterleavedVisit::Added;
            });

    QVERIFY(done);
    const quint64 index[] = {0, 1, 2, 3};
    const quint64 sec[] = {0, 1, 1, 2};
    const quint64 nsec[] = {0, 0, 500'000'000, 500'000'000};
    const quint64 bSec[] = {0, 0, 1, 2};
    const quint64 bNsec[] = {0, 700'000'000, 400'000'000, 100'000'000};
    QCOMPARE(visits.size(), 4);
    for (int k = 0; k < 4; k++) {
        QCOMPARE(visits.at(k).index, index[k]);
        QCOMPARE(visits.at(k).sec, sec[k]);
        QCOMPARE(visits.at(k).nsec, nsec[k]);
        QCOMPARE(visits.at(k).burstSec, bSec[k]);
        QCOMPARE(visits.at(k).burstNsec, bNsec[k]);
    }
}

// 10 and 3 packets/s for 10 s: 100 and 30 packets (not 100 and 3)
void TestPacketListCount::interleavedRatesOverTenSeconds()
{
    QList<Visit> fast, slow;

    const bool done = forEachInterleavedPacket(
            {perPacket(100'000'000), perPacket(333'333'333)},
            100'000'000, 10, 0,
            [&](int i, quint64 index, quint64 sec, quint64 nsec,
                quint64 bSec, quint64 bNsec) {
                (i == 0 ? fast : slow).append(
                        {i, index, sec, nsec, bSec, bNsec});
                return InterleavedVisit::Added;
            });

    QVERIFY(done);
    QCOMPARE(fast.size(), 100);
    QCOMPARE(slow.size(), 30);

    const quint64 sec[] = {0, 0, 0, 1, 1};
    const quint64 nsec[] = {0, 400'000'000, 700'000'000, 0, 400'000'000};
    for (int k = 0; k < 5; k++) {
        QCOMPARE(slow.at(k).sec, sec[k]);
        QCOMPARE(slow.at(k).nsec, nsec[k]);
    }
    QCOMPARE(slow.last().sec, quint64(9));
    QCOMPARE(slow.last().nsec, quint64(700'000'000));
    QCOMPARE(slow.at(3).burstSec, quint64(0));
    QCOMPARE(slow.at(3).burstNsec, quint64(999'999'999));
}

// What updatePacketListInterleaved() computed for these rates
void TestPacketListCount::interleavedPlanAsToday_data()
{
    QTest::addColumn<QList<InterleavedRate>>("rates");
    QTest::addColumn<quint64>("minGap");
    QTest::addColumn<quint64>("durationNs");
    // burstSize, ipg1, ipg2, np1, ibg1, ibg2, nb1
    QTest::addColumn<QList<InterleavedStream>>("streams");

    const InterleavedStream idle;
    const quint64 huge = Q_UINT64_C(1000000000000000000);
    const double inf = std::numeric_limits<double>::infinity();
    const double nan = std::numeric_limits<double>::quiet_NaN();

    QTest::newRow("1000, 7 and 5 pps")
        << QList<InterleavedRate>{{false, 1000}, {false, 7}, {false, 5}}
        << quint64(1000000) << quint64(200000000)
        << QList<InterleavedStream>{
               {1, 1000000, 1000000, 0, 0, 0, 0},
               {1, 142857143, 142857142, 6, 0, 0, 0},
               {1, 200000000, 200000000, 0, 0, 0, 0}};
    QTest::newRow("300 pps")
        << QList<InterleavedRate>{{false, 300}}
        << quint64(3333333) << quint64(333333300)
        << QList<InterleavedStream>{{1, 3333334, 3333333, 100, 0, 0, 0}};
    QTest::newRow("bursts and packets")
        << QList<InterleavedRate>{{true, 10, 5}, {false, 100}}
        << quint64(10000000) << quint64(1000000000)
        << QList<InterleavedStream>{
               {5, 0, 0, 0, 100000000, 100000000, 0},
               {1, 10000000, 10000000, 0, 0, 0, 0}};
    QTest::newRow("top speed")
        << QList<InterleavedRate>{{false, 0}, {false, 0}}
        << quint64(1) << quint64(100)
        << QList<InterleavedStream>{idle, idle};
    QTest::newRow("not a rate")
        << QList<InterleavedRate>{{false, inf}, {false, nan}, {false, -1}}
        << quint64(1) << quint64(100)
        << QList<InterleavedStream>{idle, idle, idle};
    // 100 steps of 10^18 ns do not fit in 64 bits
    QTest::newRow("gap over 10^18 ns")
        << QList<InterleavedRate>{{false, 1e-12}}
        << huge << huge
        << QList<InterleavedStream>{{1, huge, huge, 0, 0, 0, 0}};
}

void TestPacketListCount::interleavedPlanAsToday()
{
    QFETCH(QList<InterleavedRate>, rates);
    QFETCH(quint64, minGap);
    QFETCH(quint64, durationNs);
    QFETCH(QList<InterleavedStream>, streams);

    const InterleavedPlan plan = interleavedPlan(rates);
    QCOMPARE(plan.minGap, minGap);
    QCOMPARE(plan.durationNs, durationNs);
    QCOMPARE(plan.streams.size(), streams.size());
    for (qsizetype i = 0; i < streams.size(); i++) {
        const InterleavedStream &got = plan.streams.at(i);
        const InterleavedStream &want = streams.at(i);
        QCOMPARE(got.burstSize, want.burstSize);
        QCOMPARE(got.ipg1, want.ipg1);
        QCOMPARE(got.ipg2, want.ipg2);
        QCOMPARE(got.np1, want.np1);
        QCOMPARE(got.ibg1, want.ibg1);
        QCOMPARE(got.ibg2, want.ibg2);
        QCOMPARE(got.nb1, want.nb1);
    }
}

// Bursts of no packet set neither the step nor the turn, and are never visited
void TestPacketListCount::streamThatSendsNothingIsLeftOut()
{
    const InterleavedPlan alone = interleavedPlan({{false, 10}});
    const InterleavedPlan plan =
        interleavedPlan({{true, 1e6, 0}, {false, 10}});

    QCOMPARE(plan.minGap, alone.minGap);
    QCOMPARE(plan.durationNs, alone.durationNs);
    QCOMPARE(plan.streams.size(), 2);
    QCOMPARE(plan.streams.at(0).burstSize, quint64(0));

    int visits[] = {0, 0};
    const auto count = [&](int i, quint64, quint64, quint64, quint64,
                           quint64) {
        visits[i]++;
        return InterleavedVisit::Added;
    };
    QVERIFY(forEachInterleavedPacket(plan.streams, plan.minGap,
        plan.durationNs / 1000000000, plan.durationNs % 1000000000, count));
    QCOMPARE(visits[0], 0);
    QCOMPARE(visits[1], 100);

    // With no stream that sends, the walk ends and visits none
    const InterleavedPlan none =
        interleavedPlan({{true, 1e6, 0}, {false, 0, 0}});
    visits[1] = 0;
    QVERIFY(forEachInterleavedPacket(none.streams, none.minGap,
        none.durationNs / 1000000000, none.durationNs % 1000000000, count));
    QCOMPARE(visits[0] + visits[1], 0);
}

void TestPacketListCount::defaultPlanUnchanged()
{
    QFETCH(QList<InterleavedRate>, rates);
    QFETCH(quint64, minGap);
    QFETCH(quint64, durationNs);

    const InterleavedPlan plan = interleavedPlan(rates, false);
    QCOMPARE(plan.minGap, minGap);
    QCOMPARE(plan.durationNs, durationNs);
    // With no stream that has a rate, exact rates change nothing
    if (qstrcmp(QTest::currentDataTag(), "top speed") == 0
            || qstrcmp(QTest::currentDataTag(), "not a rate") == 0) {
        const InterleavedPlan exact = interleavedPlan(rates, true);
        QCOMPARE(exact.minGap, minGap);
        QCOMPARE(exact.durationNs, durationNs);
    }
}

void TestPacketListCount::usualPlanDeviation()
{
    const QList<InterleavedRate> rates{{false, 1000}, {false, 7}, {false, 5}};
    const double pct =
        interleavedDeviationPct(rates, interleavedPlan(rates));
    QVERIFY2(std::abs(pct - 42.8571) < 1e-4, qPrintable(QString::number(pct)));
}

// The closed count against the walk, which is what drone builds
void TestPacketListCount::exactPlanCountsAsTheWalk()
{
    QRandomGenerator random(500);
    for (int c = 0; c < 200; c++) {
        QList<InterleavedRate> rates;
        const int n = 1 + random.bounded(4);
        for (int i = 0; i < n; i++) {
            InterleavedRate r;
            r.bursts = random.bounded(4) == 0;
            if (r.bursts)
                r.burstSize = 1 + random.bounded(8);
            r.rate = 2 * std::pow(1000.0, random.generateDouble());
            if (random.bounded(10) == 0)
                r.rate = 0; // top speed
            else if (random.bounded(20) == 0)
                r.rate = 2e9; // no whole ns in its gap
            rates.append(r);
        }
        const InterleavedPlan plan = interleavedPlan(rates, c % 2);

        for (int i = 0; i < n; i++) {
            if (rates.at(i).rate == 0)
                continue;
            InterleavedPlan alone = plan; // the step and the turn of them all
            alone.streams = {plan.streams.at(i)};
            const double counted =
                interleavedDeviationPct({rates.at(i)}, alone);
            const double walked = walkedDeviationPct(rates.at(i), plan, i);
            QVERIFY2(std::abs(counted - walked) < 1e-9,
                     qPrintable(QStringLiteral("case %1 stream %2: %3, not %4")
                                    .arg(c).arg(i).arg(counted).arg(walked)));
        }
    }
}

void TestPacketListCount::exactPlan_data()
{
    QTest::addColumn<QList<InterleavedRate>>("rates");
    // The longest gap, at least 1000 ns; 0: exact rates change nothing
    QTest::addColumn<quint64>("longestNs");
    QTest::addColumn<bool>("within"); // 1 % of every rate

    QTest::newRow("1000, 7 and 5 pps")
        << QList<InterleavedRate>{{false, 1000}, {false, 7}, {false, 5}}
        << quint64(200000000) << true;
    QTest::newRow("1009, 503 and 7 pps")
        << QList<InterleavedRate>{{false, 1009}, {false, 503}, {false, 7}}
        << quint64(142857143) << true;
    QTest::newRow("1000 and 0.1 pps")
        << QList<InterleavedRate>{{false, 1000}, {false, 0.1}}
        << quint64(10000000000) << true;
    QTest::newRow("bursts of 5 and packets")
        << QList<InterleavedRate>{{true, 30, 5}, {false, 7}}
        << quint64(142857143) << true;
    // Its usual turn is 100 gaps: one packet would lose its rate
    QTest::newRow("one stream of 148809 pps")
        << QList<InterleavedRate>{{false, 1e9 / 6720}}
        << quint64(6720) << true;
    // Its gap is of 6.72 ns, sent as whole ns
    QTest::newRow("148809523 pps")
        << QList<InterleavedRate>{{false, 148809523}}
        << quint64(1000) << false;
    QTest::newRow("1e-9 pps")
        << QList<InterleavedRate>{{false, 1e-9}}
        << quint64(1000000000000000000) << true;
    QTest::newRow("only top speed")
        << QList<InterleavedRate>{{false, 0}, {false, 0}}
        << quint64(0) << true;
    QTest::newRow("a stream that sends nothing")
        << QList<InterleavedRate>{{true, 1e6, 0}, {false, 10}}
        << quint64(100000000) << true;
}

void TestPacketListCount::exactPlan()
{
    QFETCH(QList<InterleavedRate>, rates);
    QFETCH(quint64, longestNs);
    QFETCH(bool, within);

    const InterleavedPlan usual = interleavedPlan(rates);
    const InterleavedPlan plan = interleavedPlan(rates, true);
    QCOMPARE(plan.minGap, usual.minGap);
    const double pct = interleavedDeviationPct(rates, plan);
    if (longestNs == 0) {
        QCOMPARE(plan.durationNs, usual.durationNs);
        QCOMPARE(pct, 0.0);
        return;
    }

    // 1 to 100 whole longest gaps, and no shorter than the usual turn
    QCOMPARE(plan.durationNs % longestNs, quint64(0));
    const quint64 k = plan.durationNs / longestNs;
    QVERIFY2(k >= 1 && k <= 100, qPrintable(QString::number(k)));
    QVERIFY(plan.durationNs >= usual.durationNs);
    QVERIFY2((pct <= 1) == within, qPrintable(QString::number(pct)));
    // The smallest one within 1 %, or else the closest one
    const quint64 last = within ? k - 1 : 100;
    for (quint64 other = 1; other <= last; other++) {
        InterleavedPlan turn = plan;
        turn.durationNs = other * longestNs;
        if (turn.durationNs < usual.durationNs)
            continue;
        const double its = interleavedDeviationPct(rates, turn);
        QVERIFY2(within ? its > 1 : its >= pct,
                 qPrintable(QStringLiteral("%1 gaps: %2").arg(other).arg(its)));
    }
}

QTEST_APPLESS_MAIN(TestPacketListCount)

#include "tst_packetlistcount.moc"
