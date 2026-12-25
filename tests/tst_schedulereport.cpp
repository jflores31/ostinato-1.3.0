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

// interleavedScheduleReport() (server/schedulereport.h): the packets, rates
// and gaps that the turn of an interleaved port gives to each stream

#include "schedulereport.h"

#include <QElapsedTimer>
#include <QRandomGenerator>
#include <QtTest>

#include <cmath>

class TestScheduleReport : public QObject
{
    Q_OBJECT

private slots:
    void equalRatesAreFair();
    void ratiosFollowRates();
    void orderIsReproducible();
    void reportsTheRepeatedTurn();
    void burstsCountTheirPackets();
    void topSpeedHasNoDeviation();
    void saturatedPortFlagsStarvation();
    void longTurnsAreRefused();
    void exactRates_data();
    void exactRates();
};

namespace {

InterleavedRate pps(double rate)
{
    return {false, rate};
}

InterleavedRate bursts(double rate, quint64 size)
{
    return {true, rate, size};
}

bool near(double value, double expected, double tolerance)
{
    return std::abs(value - expected) <= tolerance;
}

} // namespace

void TestScheduleReport::equalRatesAreFair()
{
    const auto report = interleavedScheduleReport({pps(1000), pps(1000)});
    QVERIFY(report);
    QCOMPARE(report->streams.size(), 2);
    for (const StreamShare &share : report->streams) {
        QCOMPARE(share.packets, quint64(100));
        QCOMPARE(share.targetPps, 1000.0);
        QVERIFY(share.deviationPct);
        QVERIFY(std::abs(*share.deviationPct) < 1);
        QVERIFY(!share.starved);
    }
    QVERIFY(report->fairness > 0.999);
    QCOMPARE(report->lineLoadPct, 0.0);
    QCOMPARE(report->orderHash, Q_UINT64_C(0x0ad129ac11b52b65));
}

void TestScheduleReport::ratiosFollowRates()
{
    const auto report = interleavedScheduleReport({pps(1000), pps(100)});
    QVERIFY(report);
    QCOMPARE(report->streams.size(), 2);
    QCOMPARE(report->streams.at(0).packets, quint64(100));
    QCOMPARE(report->streams.at(1).packets, quint64(10));
    QCOMPARE(report->streams.at(0).maxGapNs, quint64(1000000));
    QCOMPARE(report->streams.at(1).maxGapNs, quint64(10000000));
    QCOMPARE(report->turnNs, quint64(100000000));
    QCOMPARE(report->orderHash, Q_UINT64_C(0xab30c354d4a44395));
}

void TestScheduleReport::orderIsReproducible()
{
    const auto first = interleavedScheduleReport({pps(1000), pps(100)});
    const auto again = interleavedScheduleReport({pps(1000), pps(100)});
    const auto swapped = interleavedScheduleReport({pps(100), pps(1000)});
    QVERIFY(first && again && swapped);
    QCOMPARE(again->orderHash, first->orderHash);
    QVERIFY(swapped->orderHash != first->orderHash);
}

// drone builds one turn and repeats it: 7 pps come out as 10
void TestScheduleReport::reportsTheRepeatedTurn()
{
    const auto report =
        interleavedScheduleReport({pps(1000), pps(7), pps(5)});
    QVERIFY(report);
    QCOMPARE(report->turnNs, quint64(200000000));
    QCOMPARE(report->streams.size(), 3);
    QCOMPARE(report->streams.at(0).packets, quint64(200));
    QCOMPARE(report->streams.at(1).packets, quint64(2));
    QCOMPARE(report->streams.at(2).packets, quint64(1));
    const StreamShare &seven = report->streams.at(1);
    QCOMPARE(seven.scheduledPps, 10.0);
    QVERIFY(seven.deviationPct);
    QVERIFY(near(*seven.deviationPct, 42.8571, 1e-4));
    QCOMPARE(seven.maxGapNs, quint64(143000000));
    QVERIFY(!seven.starved);
    QVERIFY(near(report->fairness, 0.969697, 1e-6));
    QCOMPARE(report->orderHash, Q_UINT64_C(0x87b542f55cdb9ea7));
}

void TestScheduleReport::burstsCountTheirPackets()
{
    const auto report = interleavedScheduleReport({bursts(10, 5), pps(100)});
    QVERIFY(report);
    QCOMPARE(report->streams.size(), 2);
    const StreamShare &inBursts = report->streams.at(0);
    QCOMPARE(inBursts.targetPps, 50.0);
    QCOMPARE(inBursts.scheduledPps, 50.0);
    QCOMPARE(inBursts.maxGapNs, quint64(100000000));
    QVERIFY(!inBursts.starved);
    QCOMPARE(report->streams.at(1).scheduledPps, 100.0);
    QCOMPARE(report->streams.at(1).maxGapNs, quint64(10000000));
}

void TestScheduleReport::topSpeedHasNoDeviation()
{
    const auto report = interleavedScheduleReport({pps(0), pps(1000)});
    QVERIFY(report);
    QCOMPARE(report->streams.size(), 2);
    QCOMPARE(report->streams.at(0).targetPps, 0.0);
    QCOMPARE(report->streams.at(0).scheduledPps, 1000.0);
    QVERIFY(!report->streams.at(0).deviationPct);
    QVERIFY(!report->streams.at(0).starved);
    QCOMPARE(report->streams.at(1).scheduledPps, 1000.0);
    QVERIFY(report->streams.at(1).deviationPct);
    QCOMPARE(report->fairness, 1.0);
}

void TestScheduleReport::saturatedPortFlagsStarvation()
{
    // 64 byte frames at 100 Mbps: the turn is 7.392 times longer
    auto report = interleavedScheduleReport({pps(1e6), pps(1e5)},
                                            {6720, 6720});
    QVERIFY(report);
    QVERIFY(near(report->lineLoadPct, 739.2, 1e-9));
    QCOMPARE(report->turnNs, quint64(739200));
    QCOMPARE(report->streams.size(), 2);
    QVERIFY(near(report->streams.at(0).scheduledPps, 135281, 1));
    QVERIFY(near(report->streams.at(1).scheduledPps, 13528.1, 0.1));
    for (const StreamShare &share : report->streams) {
        QVERIFY(share.deviationPct);
        QVERIFY(near(*share.deviationPct, -86.4719, 1e-4));
        QVERIFY(share.starved);
    }

    // At 1 Gbps the port is slower, but no stream is starved
    report = interleavedScheduleReport({pps(1e6), pps(1e6)}, {672, 672});
    QVERIFY(report);
    QVERIFY(near(report->lineLoadPct, 134.4, 1e-9));
    for (const StreamShare &share : report->streams) {
        QVERIFY(near(share.scheduledPps, 744048, 1));
        QVERIFY(!share.starved);
    }
}

void TestScheduleReport::longTurnsAreRefused()
{
    QVERIFY(interleavedScheduleReport({pps(1000)}));

    QElapsedTimer timer;
    timer.start();
    // 10^10 steps
    QVERIFY(!interleavedScheduleReport({pps(1e6), pps(0.0001)}));
    // Bursts of no packet take no part: the report of the other stream is
    // the one it has on its own
    const auto alone = interleavedScheduleReport({pps(0.0001)});
    const auto beside =
        interleavedScheduleReport({bursts(1e6, 0), pps(0.0001)});
    QVERIFY(alone && beside);
    QCOMPARE(beside->turnNs, alone->turnNs);
    QCOMPARE(beside->streams.at(0).packets, quint64(0));
    QCOMPARE(beside->streams.at(0).targetPps, 0.0);
    const StreamShare &other = beside->streams.at(1);
    QCOMPARE(other.packets, alone->streams.at(0).packets);
    QCOMPARE(other.scheduledPps, alone->streams.at(0).scheduledPps);
    QCOMPARE(other.maxGapNs, alone->streams.at(0).maxGapNs);
    // 10^6 steps, each one over 2000 streams
    QList<InterleavedRate> many(2000, pps(1));
    many[0] = pps(1e6);
    QVERIFY(!interleavedScheduleReport(many));
    QVERIFY(timer.elapsed() < 5000);
    // 100 steps of 200000 packets
    QVERIFY(!interleavedScheduleReport({bursts(0, 200000)}));
}

void TestScheduleReport::exactRates_data()
{
    QTest::addColumn<QList<InterleavedRate>>("rates");

    QTest::newRow("1000, 7 and 5 pps")
        << QList<InterleavedRate>{pps(1000), pps(7), pps(5)};
    QRandomGenerator random(500);
    for (int c = 0; c < 20; c++) {
        QList<InterleavedRate> rates;
        const int n = 1 + random.bounded(8);
        for (int i = 0; i < n; i++)
            rates.append(pps(std::pow(10000.0, random.generateDouble())));
        QTest::addRow("random %d", c) << rates;
    }
}

void TestScheduleReport::exactRates()
{
    QFETCH(QList<InterleavedRate>, rates);

    const auto report = interleavedScheduleReport(rates, {}, true);
    QVERIFY(report);
    QCOMPARE(report->streams.size(), rates.size());
    for (qsizetype i = 0; i < rates.size(); i++) {
        const StreamShare &share = report->streams.at(i);
        QVERIFY(share.deviationPct);
        QVERIFY2(std::abs(*share.deviationPct) <= 1,
                 qPrintable(QStringLiteral("%1 pps: %2%")
                                .arg(rates.at(i).rate)
                                .arg(*share.deviationPct)));
    }
    if (qstrcmp(QTest::currentDataTag(), "1000, 7 and 5 pps") == 0) {
        QCOMPARE(report->turnNs, quint64(1000000000));
        QCOMPARE(report->streams.at(0).scheduledPps, 1000.0);
        QCOMPARE(report->streams.at(1).scheduledPps, 7.0);
        QCOMPARE(report->streams.at(2).scheduledPps, 5.0);
    }
}

QTEST_APPLESS_MAIN(TestScheduleReport)

#include "tst_schedulereport.moc"
