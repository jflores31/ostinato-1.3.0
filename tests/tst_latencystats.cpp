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

// The histogram of latency and IPDV of drone (server/latencystats.h) against
// the samples themselves

#include "latencystats.h"

#include <QRandomGenerator>
#include <QtTest>

#include <algorithm>
#include <cmath>
#include <limits>

namespace {

LatencyStats statsOf(const QList<qint64> &delays)
{
    LatencyStats stats;
    for (qint64 delay : delays)
        stats.add(delay);
    return stats;
}

// The sample number ceil(n * num / den), negative ones as 0
quint64 exactPercentile(QList<qint64> delays, qint64 num, qint64 den)
{
    std::sort(delays.begin(), delays.end());
    const qint64 rank = (delays.size() * num + den - 1) / den;
    return quint64(qMax(delays.at(rank - 1), qint64(0)));
}

// Within the 0.8 % of a bucket; exact below 128 ns
bool near(std::optional<quint64> got, quint64 want)
{
    if (!got)
        return false;
    if (want < 128)
        return *got == want;
    return std::abs(double(*got) - double(want)) <= 0.008 * double(want);
}

} // namespace

class TestLatencyStats : public QObject
{
    Q_OBJECT

private slots:
    void knownDatasetQuantiles()
    {
        LatencyStats stats;
        for (qint64 us = 1; us <= 10000; us++)
            stats.add(us * 1000);
        const LatencySummary s = stats.summary();

        QCOMPARE(s.samples, quint64(10000));
        QCOMPARE(s.minNs, qint64(1000));
        QCOMPARE(s.maxNs, qint64(10000000));
        QCOMPARE(s.meanNs, 5000500.0);
        QVERIFY2(std::abs(s.stddevNs - 2886896.0) < 1,
                 qPrintable(QString::number(s.stddevNs, 'f')));
        QVERIFY(near(s.p50Ns, 5000000));
        QVERIFY(near(s.p95Ns, 9500000));
        QVERIFY(near(s.p99Ns, 9900000));
        QVERIFY(near(s.p999Ns, 9990000));
        QCOMPARE(s.pairs, quint64(9999));
        QCOMPARE(s.ipdvMinNs, qint64(1000));
        QCOMPARE(s.ipdvMaxNs, qint64(1000));
        QCOMPARE(s.ipdvMeanAbsNs, 1000.0);
        // Never above the largest
        QVERIFY(near(s.ipdvP99AbsNs, 1000));
        QVERIFY(*s.ipdvP99AbsNs <= 1000);
    }

    void fewSamplesNoPercentile_data()
    {
        QTest::addColumn<int>("samples");
        for (int n : {1, 2, 19, 20, 99, 100, 101, 999, 1000})
            QTest::addRow("%d", n) << n;
    }
    void fewSamplesNoPercentile()
    {
        QFETCH(int, samples);
        const LatencySummary s =
            statsOf(QList<qint64>(samples, 5000)).summary();

        QCOMPARE(s.samples, quint64(samples));
        QCOMPARE(s.p50Ns.has_value(), samples >= 2);
        QCOMPARE(s.p95Ns.has_value(), samples >= 20);
        QCOMPARE(s.p99Ns.has_value(), samples >= 100);
        QCOMPARE(s.p999Ns.has_value(), samples >= 1000);
        // Of the pairs, one less than the samples
        QCOMPARE(s.ipdvP99AbsNs.has_value(), samples >= 101);
        // The middle of the bucket does not leave [min, max]
        if (s.p50Ns)
            QCOMPARE(*s.p50Ns, quint64(5000));
    }

    void emptyAndSingle()
    {
        for (int n = 0; n < 2; n++) {
            const LatencySummary s = statsOf(QList<qint64>(n, 7000)).summary();
            QCOMPARE(s.samples, quint64(n));
            QCOMPARE(s.minNs, qint64(n * 7000));
            QCOMPARE(s.maxNs, qint64(n * 7000));
            QCOMPARE(s.meanNs, n * 7000.0);
            QCOMPARE(s.stddevNs, 0.0);
            QCOMPARE(s.pairs, quint64(0));
            QCOMPARE(s.ipdvMinNs, qint64(0));
            QCOMPARE(s.ipdvMaxNs, qint64(0));
            QCOMPARE(s.ipdvMeanAbsNs, 0.0);
            QVERIFY(!s.p50Ns && !s.p95Ns && !s.p99Ns && !s.p999Ns);
            QVERIFY(!s.ipdvP99AbsNs);
        }
    }

    void ipdvSigned()
    {
        const LatencySummary s = statsOf({10, 15, 12}).summary();

        QCOMPARE(s.pairs, quint64(2));
        QCOMPARE(s.ipdvMinNs, qint64(-3));
        QCOMPARE(s.ipdvMaxNs, qint64(5));
        QCOMPARE(s.ipdvMeanAbsNs, 4.0);
    }

    void negativeAndHugeDelays()
    {
        LatencySummary s = statsOf({-3000, -3000}).summary();
        QCOMPARE(s.minNs, qint64(-3000));
        QCOMPARE(s.maxNs, qint64(-3000));
        QCOMPARE(s.meanNs, -3000.0);
        QCOMPARE(*s.p50Ns, quint64(0));

        const qint64 limit = (qint64(1) << 62) - 1;
        s = statsOf({qint64(1) << 62, -(qint64(1) << 62),
                     std::numeric_limits<qint64>::max(),
                     std::numeric_limits<qint64>::min()}).summary();
        QCOMPARE(s.minNs, -limit);
        QCOMPARE(s.maxNs, limit);
        QCOMPARE(s.meanNs, 0.0);
        QVERIFY(std::isfinite(s.stddevNs) && s.stddevNs > 0);
        QCOMPARE(s.ipdvMinNs, -2 * limit);
        QCOMPARE(s.ipdvMaxNs, 2 * limit);
        QCOMPARE(s.ipdvMeanAbsNs, double(2 * limit));
        QCOMPARE(*s.p50Ns, quint64(0));
    }

    void randomAgainstSort()
    {
        QRandomGenerator random(406);
        for (int series = 0; series < 500; series++) {
            const int sizes[] = {1, 2, 19, 20, 99, 100, 999, 1000, 3000};
            const int n = sizes[random.bounded(9)];
            const int bits = random.bounded(4, 41);
            QList<qint64> delays;
            double sum = 0, sumAbs = 0;
            qint64 ipdvMin = 0, ipdvMax = 0;
            for (int i = 0; i < n; i++) {
                const qint64 d =
                    qint64(random.generate64() >> random.bounded(64 - bits, 64));
                if (i) {
                    const qint64 ipdv = d - delays.last();
                    ipdvMin = i == 1 ? ipdv : qMin(ipdvMin, ipdv);
                    ipdvMax = i == 1 ? ipdv : qMax(ipdvMax, ipdv);
                    sumAbs += double(qAbs(ipdv));
                }
                delays.append(d);
                sum += double(d);
            }

            const LatencySummary s = statsOf(delays).summary();

            QCOMPARE(s.minNs, *std::min_element(delays.cbegin(), delays.cend()));
            QCOMPARE(s.maxNs, *std::max_element(delays.cbegin(), delays.cend()));
            QCOMPARE(s.meanNs, sum / n);
            QCOMPARE(s.ipdvMinNs, ipdvMin);
            QCOMPARE(s.ipdvMaxNs, ipdvMax);
            QCOMPARE(s.ipdvMeanAbsNs, n > 1 ? sumAbs / (n - 1) : 0.0);
            double m2 = 0;
            for (qint64 d : delays)
                m2 += (double(d) - sum / n) * (double(d) - sum / n);
            const double stddev = n > 1 ? std::sqrt(m2 / (n - 1)) : 0;
            QVERIFY(std::abs(s.stddevNs - stddev) <= 1e-6 * stddev);
            if (n >= 2)
                QVERIFY(near(s.p50Ns, exactPercentile(delays, 50, 100)));
            if (n >= 20)
                QVERIFY(near(s.p95Ns, exactPercentile(delays, 95, 100)));
            if (n >= 100)
                QVERIFY(near(s.p99Ns, exactPercentile(delays, 99, 100)));
            if (n >= 1000)
                QVERIFY(near(s.p999Ns, exactPercentile(delays, 999, 1000)));
        }
    }

    void mergeIsTheSum()
    {
        QList<qint64> a, b;
        for (int i = 0; i < 700; i++)
            a.append(1000 + (i * 37) % 900);
        for (int i = 0; i < 400; i++)
            b.append(500000 + i * i);

        LatencyStats merged;
        merged.add(statsOf(a));             // into an empty one
        merged.add(statsOf(b));
        merged.add(LatencyStats());         // and an empty one into it
        const LatencySummary s = merged.summary();
        const LatencySummary all = statsOf(a + b).summary();
        const LatencySummary first = statsOf(a).summary();
        const LatencySummary second = statsOf(b).summary();

        QCOMPARE(s.samples, all.samples);
        QCOMPARE(s.minNs, all.minNs);
        QCOMPARE(s.maxNs, all.maxNs);
        QCOMPARE(s.meanNs, all.meanNs);
        QVERIFY(std::abs(s.stddevNs - all.stddevNs) <= 1e-6 * all.stddevNs);
        QCOMPARE(s.p50Ns, all.p50Ns);
        QCOMPARE(s.p95Ns, all.p95Ns);
        QCOMPARE(s.p99Ns, all.p99Ns);
        QCOMPARE(s.p999Ns, all.p999Ns);
        // No pair between the two
        QCOMPARE(s.pairs, quint64(699 + 399));
        QCOMPARE(s.ipdvMinNs, qMin(first.ipdvMinNs, second.ipdvMinNs));
        QCOMPARE(s.ipdvMaxNs, qMax(first.ipdvMaxNs, second.ipdvMaxNs));
        QCOMPARE(s.ipdvMeanAbsNs, (first.ipdvMeanAbsNs * 699
                                   + second.ipdvMeanAbsNs * 399) / (699 + 399));

        // A series of one sample has no pair to bring a 0
        LatencyStats rising = statsOf({100, 200, 350});
        rising.add(statsOf({5}));
        QCOMPARE(rising.summary().ipdvMinNs, qint64(100));
        QCOMPARE(rising.summary().ipdvMaxNs, qint64(150));
    }
};

QTEST_GUILESS_MAIN(TestLatencyStats)

#include "tst_latencystats.moc"
