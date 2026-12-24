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

// Sequence numbers of a RX port (server/seqtracker.h): loss, duplicates,
// reordering and gaps, checked against a direct count, and the cap

#include "seqtracker.h"

#include <QMutex>
#include <QtTest>

#include <algorithm>
#include <random>
#include <utility>
#include <vector>

using Gaps = std::array<quint64, 5>;
Q_DECLARE_METATYPE(Gaps)

namespace {

SequenceTracker tracked(const std::vector<quint32> &seqs, quint8 job = 7)
{
    SequenceTracker tracker;
    for (quint32 seq : seqs)
        tracker.add(seq, job);
    return tracker;
}

// The counts of a series of one job from 0, with no late packet, by looking at
// every number
SeqCounts direct(const std::vector<quint32> &seqs)
{
    SeqCounts c;
    std::vector<bool> seen;
    for (quint32 seq : seqs) {
        const bool older = !seen.empty() && seq + 1 < seen.size();
        if (seq >= seen.size())
            seen.resize(seq + 1);
        if (seen[seq]) {
            c.duplicates++;
            continue;
        }
        seen[seq] = true;
        c.unique++;
        if (older) {
            c.reordered++;
            c.maxReorderDepth = std::max<quint64>(c.maxReorderDepth,
                                                  seen.size() - 1 - seq);
        }
    }
    quint64 run = 0;
    for (bool got : seen) {
        if (!got) {
            run++;
            continue;
        }
        if (run)
            c.gaps[run >= 16 ? 4 : run >= 8 ? 3 : run >= 4 ? 2
                   : run >= 2 ? 1 : 0]++;
        run = 0;
    }
    return c;
}

} // namespace

class TestSeqTracker : public QObject
{
    Q_OBJECT

private slots:
    void inOrderAllUnique()
    {
        SequenceTracker tracker;
        for (quint32 seq = 0; seq < 10000; seq++)
            tracker.add(seq, 7);
        const SeqCounts c = tracker.counts();
        QCOMPARE(c.unique, quint64(10000));
        QCOMPARE(c.duplicates, quint64(0));
        QCOMPARE(c.reordered, quint64(0));
        QCOMPARE(c.maxReorderDepth, quint64(0));
        QCOMPARE(c.late, quint64(0));
        QCOMPARE(c.stale, quint64(0));
        QCOMPARE(c.gaps, Gaps{});
    }

    void duplicatesCounted()
    {
        SequenceTracker tracker;
        for (quint32 seq = 0; seq < 10000; seq++) {
            tracker.add(seq, 7);
            tracker.add(seq, 7);
        }
        const SeqCounts c = tracker.counts();
        QCOMPARE(c.unique, quint64(10000));
        QCOMPARE(c.duplicates, quint64(10000));
        QCOMPARE(c.reordered, quint64(0));
        QCOMPARE(c.gaps, Gaps{});
    }

    void reorderDepth()
    {
        const SeqCounts c = tracked({0, 1, 3, 2, 4}).counts();
        QCOMPARE(c.unique, quint64(5));
        QCOMPARE(c.reordered, quint64(1));
        QCOMPARE(c.maxReorderDepth, quint64(1));
        QCOMPARE(c.gaps, Gaps{});
    }

    void gapHistogram_data()
    {
        QTest::addColumn<std::vector<quint32>>("seqs");
        QTest::addColumn<Gaps>("gaps");
        using Seqs = std::vector<quint32>;
        QTest::newRow("1, 2, 4 and 19")
            << Seqs{0, 2, 5, 10, 30} << Gaps{1, 1, 1, 0, 1};
        QTest::newRow("first ones lost") << Seqs{3, 4} << Gaps{0, 1, 0, 0, 0};
        QTest::newRow("filled") << Seqs{0, 1, 5, 2, 3, 4} << Gaps{};
        QTest::newRow("split") << Seqs{0, 9, 4} << Gaps{0, 1, 1, 0, 0};
        // 1-9 (half out of the window) and 11-4099
        QTest::newRow("across the window edge")
            << Seqs{0, 10, 4100} << Gaps{0, 0, 0, 1, 1};
        QTest::newRow("longer than the window")
            << Seqs{0, 10000} << Gaps{0, 0, 0, 0, 1};
        QTest::newRow("two longer than the window")
            << Seqs{0, 10000, 20000} << Gaps{0, 0, 0, 0, 2};
    }
    void gapHistogram()
    {
        QFETCH(std::vector<quint32>, seqs);
        QFETCH(Gaps, gaps);
        const SeqCounts c = tracked(seqs).counts();
        QCOMPARE(c.unique, quint64(seqs.size()));
        QCOMPARE(c.late, quint64(0));
        QCOMPARE(c.gaps, gaps);
    }

    void seqWrapIsNotReorder()
    {
        SeqCounts c = tracked({0xFFFFFE, 0xFFFFFF, 0, 1}).counts();
        QCOMPARE(c.unique, quint64(4));
        QCOMPARE(c.reordered, quint64(0));
        QCOMPARE(c.late, quint64(0));
        QCOMPARE(c.gaps, Gaps{});

        c = tracked({0xFFFFFE, 1}).counts();
        QCOMPARE(c.unique, quint64(2));
        QCOMPARE(c.gaps, (Gaps{0, 1, 0, 0, 0}));
    }

    void previousJobIsStale()
    {
        SequenceTracker tracker;
        for (quint32 seq = 0; seq < 3; seq++)
            tracker.add(seq, 1);
        tracker.add(0, 2);
        tracker.add(100, 1);
        tracker.add(0, 1);
        SeqCounts c = tracker.counts();
        QCOMPARE(c.stale, quint64(2));
        QCOMPARE(c.unique, quint64(1));
        QCOMPARE(c.duplicates, quint64(0));
        QCOMPARE(c.reordered, quint64(0));
        QCOMPARE(c.late, quint64(0));
        QCOMPARE(c.gaps, Gaps{});

        tracker.add(1, 2);
        c = tracker.counts();
        QCOMPARE(c.unique, quint64(2));
    }

    void newJobStartsAgain()
    {
        SequenceTracker tracker;
        for (quint32 seq = 0; seq < 100; seq += 2)
            tracker.add(seq, 200);
        tracker.add(0, 3); // a lower job number
        tracker.add(1, 3);
        const SeqCounts c = tracker.counts();
        QCOMPARE(c.unique, quint64(2));
        QCOMPARE(c.duplicates, quint64(0));
        QCOMPARE(c.stale, quint64(0));
        QCOMPARE(c.gaps, Gaps{});
    }

    void lateBeyondWindow()
    {
        const SeqCounts c = tracked({0, 5000, 1}).counts();
        QCOMPARE(c.unique, quint64(2));
        QCOMPARE(c.late, quint64(1));
        QCOMPARE(c.reordered, quint64(0));
        QCOMPARE(c.gaps, (Gaps{0, 0, 0, 0, 1}));
    }

    void lateStart()
    {
        SeqCounts c = tracked({5000, 5001}).counts();
        QCOMPARE(c.unique, quint64(2));
        QCOMPARE(c.gaps, Gaps{});

        // Before the first one seen: not known whether it is new
        c = tracked({5000, 4999}).counts();
        QCOMPARE(c.unique, quint64(1));
        QCOMPARE(c.late, quint64(1));
        QCOMPARE(c.gaps, Gaps{});
    }

    void randomSeries()
    {
        for (int n = 0; n < 200; n++) {
            std::mt19937 random(n);
            const auto below = [&random](quint32 limit) {
                return quint32(random() % limit);
            };
            const quint32 packets = n % 3 == 0 ? 50 : n % 3 == 1 ? 3000 : 20000;
            // (arrival position, number): no packet moves 900 places or more
            std::vector<std::pair<quint32, quint32>> arrivals;
            for (quint32 seq = 0; seq < packets; seq++) {
                // A burst longer than the window; not at the start, which
                // would be a late start
                if (below(5000) == 0 && seq)
                    seq += below(10000);
                else if (below(50) == 0)
                    continue;
                arrivals.emplace_back(
                    seq + (below(21) ? 0 : 1 + below(900)), seq);
                if (below(50) == 0)
                    arrivals.emplace_back(seq + below(901), seq);
            }
            std::stable_sort(arrivals.begin(), arrivals.end(),
                    [](const auto &a, const auto &b) {
                        return a.first < b.first;
                    });
            std::vector<quint32> seqs;
            for (const auto &arrival : arrivals)
                seqs.push_back(arrival.second);

            const SeqCounts c = tracked(seqs).counts();
            const SeqCounts expected = direct(seqs);
            const QByteArray series = "series " + QByteArray::number(n);
            QVERIFY2(c.late == 0, series.constData());
            QVERIFY2(c.unique == expected.unique, series.constData());
            QVERIFY2(c.duplicates == expected.duplicates, series.constData());
            QVERIFY2(c.reordered == expected.reordered, series.constData());
            QVERIFY2(c.maxReorderDepth == expected.maxReorderDepth,
                     series.constData());
            QVERIFY2(c.gaps == expected.gaps, series.constData());
        }
    }

    void txPortsAreApart()
    {
        RxSequences rx;
        QVERIFY(!rx.counts(7));
        for (quint32 seq = 0; seq < 3; seq++) {
            rx.add(7, 0, seq, 1);
            rx.add(7, 1, seq, 2);
        }
        rx.add(7, 0, 5, 1);
        rx.add(7, 0, 3, 1); // depth 2
        rx.add(7, 1, 4, 2);
        rx.add(7, 1, 3, 2); // depth 1
        rx.add(8, 0, 0, 1);

        const std::optional<SeqCounts> c = rx.counts(7);
        QVERIFY(c.has_value());
        QCOMPARE(c->unique, quint64(10));
        QCOMPARE(c->duplicates, quint64(0));
        QCOMPARE(c->reordered, quint64(2));
        QCOMPARE(c->maxReorderDepth, quint64(2));
        QCOMPARE(c->gaps, (Gaps{1, 0, 0, 0, 0})); // 4 of port 0

        rx.clear(7);
        QVERIFY(!rx.counts(7));
        QVERIFY(rx.counts(8).has_value());
        rx.clear();
        QVERIFY(!rx.counts(8));
    }

    void trackersAreBounded()
    {
        // The trackers, plus the link, the control block and the hash entry of
        // each one
        static_assert(kMaxSeqTrackers * (sizeof(SequenceTracker) + 64)
                      < 12u * 1024 * 1024);
        const char *warning = "too many senders of sequence numbers";
        const auto warned = [warning] {
            QTest::ignoreMessage(QtWarningMsg,
                                 QRegularExpression(warning));
        };
        QTest::failOnWarning(QRegularExpression(warning));

        RxSequences rx;
        warned(); // once, not for each of them
        for (uint guid = 0; guid < 100000; guid++)
            rx.add(guid, 0, 0, 1);
        QVERIFY(rx.counts(kMaxSeqTrackers - 1).has_value());
        QVERIFY(!rx.counts(kMaxSeqTrackers).has_value());
        QVERIFY(!rx.counts(99999).has_value());

        // Those it has go on counting; a new TX port of one of them does not
        rx.add(0, 0, 1, 1);
        rx.add(0, 1, 0, 1);
        QCOMPARE(rx.counts(0)->unique, quint64(2));

        // Room again for one, with no new warning
        rx.clear(0);
        rx.add(99999, 0, 0, 1);
        rx.add(99998, 0, 0, 1);
        QVERIFY(rx.counts(99999).has_value());
        QVERIFY(!rx.counts(99998).has_value());

        rx.clear();
        warned();
        for (uint guid = 0; guid <= kMaxSeqTrackers; guid++)
            rx.add(guid, 0, 0, 1);
    }

    // Per received packet, on top of the parsing of its signature
    // (tst_sign): "tst_seqtracker costPerPacket -median 5". As in 1.3.0, and
    // with the lock (not contended) without and with sequence numbers
    void costPerPacket_data()
    {
        QTest::addColumn<bool>("locked");
        QTest::addColumn<bool>("numbered");
        QTest::addColumn<uint>("guids");
        for (uint guids : {1u, 1000u}) {
            const QByteArray n = QByteArray::number(guids) + " GUIDs";
            QTest::newRow("1.3.0, " + n) << false << false << guids;
            QTest::newRow("not numbered, " + n) << true << false << guids;
            QTest::newRow("numbered, " + n) << true << true << guids;
        }
    }
    void costPerPacket()
    {
        QFETCH(bool, locked);
        QFETCH(bool, numbered);
        QFETCH(uint, guids);
        struct Tuple { quint64 rx_pkts, rx_bytes; };
        QHash<uint, Tuple> stats;
        QMutex mutex;
        RxSequences rx;
        quint64 i = 0;
        const auto count = [&stats](uint guid) {
            stats[guid].rx_pkts++;
            stats[guid].rx_bytes += 64;
        };
        if (numbered) {
            QBENCHMARK {
                const uint guid = uint(i % guids);
                const quint32 seq = quint32(i / guids) & 0xFFFFFF;
                i++;
                QMutexLocker lock(&mutex);
                count(guid);
                rx.add(guid, 0, seq, 1);
            }
        } else if (locked) {
            QBENCHMARK {
                const uint guid = uint(i++ % guids);
                QMutexLocker lock(&mutex);
                count(guid);
            }
        } else {
            QBENCHMARK {
                count(uint(i++ % guids));
            }
        }
        QVERIFY(!stats.isEmpty());
    }
};

QTEST_GUILESS_MAIN(TestSeqTracker)

#include "tst_seqtracker.moc"
