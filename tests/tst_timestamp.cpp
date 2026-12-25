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

// Time differences used by drone's TX loop (server/timestamp.h): 64-bit
// durations (a 2200 s transmission reports 2200 s), no division by zero, no
// absurd value when end is before start, long inter-packet delays split in
// chunks that fit an unsigned long. Also the 2 s+ latency of StreamTiming.
#include "streamtiming.h"
#include "timestamp.h"

#include <QtTest>

class TestTimestamp : public QObject
{
    Q_OBJECT

private slots:
    void windowsLongDurations_data();
    void windowsLongDurations();
    void windowsEndBeforeStartIsZero();
    void windowsZeroFrequencyIsZero();
    void linuxClockIsMonotonic();
    void linuxDurations();
    void timevalDiff_data();
    void timevalDiff();
    void udelayChunked_data();
    void udelayChunked();
    void udelayChunkedMakesUpForOversleep();
    void delayAbove2147s();
    void streamTimingLatencyAbove2s();
};

namespace {

QList<unsigned long> gDelays;
std::atomic<bool> gStop;
int gStopAt = -1; // the call that stops

void recordDelay(unsigned long usecs)
{
    gDelays.append(usecs);
    if (gDelays.size() == gStopAt)
        gStop = true;
}

// The first call sleeps far longer than asked
void oversleepOnce(unsigned long usecs)
{
    if (gDelays.isEmpty())
        QThread::msleep(270);
    gDelays.append(usecs);
}

} // namespace

void TestTimestamp::windowsLongDurations_data()
{
#ifdef Q_OS_WIN32
    QTest::addColumn<quint64>("freq");
    QTest::addColumn<qint64>("ticks");
    QTest::addColumn<qint64>("expected");

    QTest::newRow("1s@10MHz") << quint64(10000000) << qint64(10000000)
        << qint64(1000000);
    QTest::newRow("2200s@10MHz") << quint64(10000000) << qint64(22000000000LL)
        << qint64(2200000000LL);
    QTest::newRow("30days@10MHz") << quint64(10000000)
        << qint64(25920000000000LL) << qint64(2592000000000LL);
    QTest::newRow("5000s+1000ticks@3579545Hz") << quint64(3579545)
        << qint64(3579545LL*5000 + 1000) << qint64(5000000279LL);
#endif
}

void TestTimestamp::windowsLongDurations()
{
#ifdef Q_OS_WIN32
    QFETCH(quint64, freq);
    QFETCH(qint64, ticks);
    QFETCH(qint64, expected);

    gTicksFreq = freq;
    TimeStamp start, end;
    start.QuadPart = 1000000007;
    end.QuadPart = start.QuadPart + ticks;

    qint64 diff = udiffTimeStamp(&start, &end);
    QCOMPARE(diff, expected);
#else
    QSKIP("Windows only");
#endif
}

void TestTimestamp::windowsEndBeforeStartIsZero()
{
#ifdef Q_OS_WIN32
    gTicksFreq = 10000000;
    TimeStamp start, end;
    start.QuadPart = 5000000;
    end.QuadPart = 4000000;

    qint64 diff = udiffTimeStamp(&start, &end);
    QCOMPARE(diff, qint64(0));
#else
    QSKIP("Windows only");
#endif
}

void TestTimestamp::windowsZeroFrequencyIsZero()
{
#ifdef Q_OS_WIN32
    gTicksFreq = 0;
    TimeStamp start, end;
    start.QuadPart = 1000;
    end.QuadPart = 1100;

    qint64 diff = udiffTimeStamp(&start, &end);
    QCOMPARE(diff, qint64(0));
#else
    QSKIP("Windows only");
#endif
}

void TestTimestamp::linuxClockIsMonotonic()
{
#ifdef Q_OS_LINUX
    // Between two readings of CLOCK_MONOTONIC, which the clock of the system
    // is far from
    struct timespec before, after;
    TimeStamp stamp;
    clock_gettime(CLOCK_MONOTONIC, &before);
    getTimeStamp(&stamp);
    clock_gettime(CLOCK_MONOTONIC, &after);

    const TimeStamp zero{};
    const auto usec = [](const struct timespec &t) {
        return qint64(t.tv_sec) * 1000000 + t.tv_nsec / 1000;
    };
    QVERIFY(udiffTimeStamp(&zero, &stamp) >= usec(before));
    QVERIFY(udiffTimeStamp(&zero, &stamp) <= usec(after));
#else
    QSKIP("Linux only");
#endif
}

void TestTimestamp::linuxDurations()
{
#ifdef Q_OS_LINUX
    TimeStamp a, b;
    a.tv_sec = 10; a.tv_nsec = 0;
    b.tv_sec = 9; b.tv_nsec = 500000000;
    QCOMPARE(udiffTimeStamp(&a, &b), qint64(0));

    a.tv_sec = 0; a.tv_nsec = 0;
    b.tv_sec = 5000; b.tv_nsec = 0;
    QCOMPARE(udiffTimeStamp(&a, &b), qint64(5000000000LL));

    // Borrows a second; the nanoseconds below a microsecond are cut
    a.tv_sec = 1; a.tv_nsec = 900000000;
    b.tv_sec = 3; b.tv_nsec = 100000999;
    QCOMPARE(udiffTimeStamp(&a, &b), qint64(1200000));
#else
    QSKIP("Linux only");
#endif
}

void TestTimestamp::timevalDiff_data()
{
    QTest::addColumn<long>("startSec");
    QTest::addColumn<long>("startUsec");
    QTest::addColumn<long>("endSec");
    QTest::addColumn<long>("endUsec");
    QTest::addColumn<qint64>("expected");

    QTest::newRow("5000s") << 0L << 0L << 5000L << 0L << qint64(5000000000LL);
    QTest::newRow("borrow") << 100L << 900000L << 101L << 100000L
        << qint64(200000);
    QTest::newRow("backwards") << 200L << 0L << 100L << 0L
        << qint64(-100000000LL);
    QTest::newRow("maxLongSec") << 0L << 0L << 2147483647L << 999999L
        << qint64(2147483647999999LL);
}

void TestTimestamp::timevalDiff()
{
    QFETCH(long, startSec);
    QFETCH(long, startUsec);
    QFETCH(long, endSec);
    QFETCH(long, endUsec);
    QFETCH(qint64, expected);

    struct timeval start, end;
    start.tv_sec = startSec; start.tv_usec = startUsec;
    end.tv_sec = endSec; end.tv_usec = endUsec;

    QCOMPARE(udiffTimeval(start, end), expected);
}

void TestTimestamp::udelayChunked_data()
{
    QTest::addColumn<qint64>("usecs");
    QTest::addColumn<int>("stopAt");    // call; 0: before the first one
    QTest::addColumn<QList<unsigned long>>("expected");

    QTest::newRow("zero") << qint64(0) << -1 << QList<unsigned long>();
    QTest::newRow("negative") << qint64(-5) << -1 << QList<unsigned long>();
    QTest::newRow("1000") << qint64(1000) << -1
        << QList<unsigned long>{1000};
    QTest::newRow("a chunk") << qint64(100000) << -1
        << QList<unsigned long>{100000};
    QTest::newRow("a chunk and 1") << qint64(100001) << -1
        << QList<unsigned long>{100000, 1};
    QTest::newRow("two and a half") << qint64(250000) << -1
        << QList<unsigned long>{100000, 100000, 50000};
    QTest::newRow("stopped before") << qint64(1000) << 0
        << QList<unsigned long>();
    QTest::newRow("stopped half way") << qint64(5000000000LL) << 2
        << QList<unsigned long>{100000, 100000};
}

void TestTimestamp::udelayChunked()
{
    QFETCH(qint64, usecs);
    QFETCH(int, stopAt);
    QFETCH(QList<unsigned long>, expected);

    gDelays.clear();
    gStopAt = stopAt;
    gStop = stopAt == 0;
    ::udelayChunked(recordDelay, usecs, gStop);
    QCOMPARE(gDelays, expected);
}

// What a chunk oversleeps is not waited again: a wait that ends on its own
// does not grow with the number of its chunks
void TestTimestamp::udelayChunkedMakesUpForOversleep()
{
#ifdef Q_OS_WIN32
    LARGE_INTEGER freq;
    QVERIFY(QueryPerformanceFrequency(&freq));
    gTicksFreq = freq.QuadPart;
#endif
    gDelays.clear();
    const std::atomic<bool> stop{false};
    ::udelayChunked(oversleepOnce, 1000000, stop);

    qint64 asked = 0;
    for (unsigned long usecs : std::as_const(gDelays))
        asked += usecs;
    // 270 ms slept in the first one, of which 100 ms were asked
    QVERIFY2(asked <= 850000, qPrintable(QString::number(asked)));
}

// Regression: a delay above 2147 s (2^31 usecs) does not overflow, even where
// a long is 32 bits
void TestTimestamp::delayAbove2147s()
{
    QCOMPARE(usecFromSecNsec(3000, 500000000), qint64(3000500000LL));
    QCOMPARE(usecFromSecNsec(0, 999), qint64(0));

    struct timeval tv;
    tv.tv_sec = 3000;
    tv.tv_usec = 250;
    QCOMPARE(usecFromTimeval(tv), qint64(3000000250LL));
}

// Regression: latencies above 2 s do not overflow (time_t is 64 bits)
void TestTimestamp::streamTimingLatencyAbove2s()
{
    StreamTiming *st = StreamTiming::instance();
    st->clear(1);

    struct timespec tx0 = {100, 500000000}, rx0 = {104, 250000000};
    struct timespec tx1 = {200, 0}, rx1 = {201, 0};
    QVERIFY(st->recordTxTime(1, 5, 0, tx0));
    QVERIFY(st->recordRxTime(1, 5, 0, rx0));
    QVERIFY(st->recordTxTime(1, 5, 1, tx1));
    QVERIFY(st->recordRxTime(1, 5, 1, rx1));

    const LatencySummary s = st->stats(1, 5);
    QCOMPARE(s.meanNs, 2375000000.0);
    QCOMPARE(s.ipdvMeanAbsNs, 2750000000.0);
}

QTEST_GUILESS_MAIN(TestTimestamp)
#include "tst_timestamp.moc"
