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

// Pairing of the marked packets of drone (server/streamtiming.cpp) with an
// injected clock. The simulations follow out/ost406b/pairing406.py: the two
// capture threads hand over their packets in batches of 100 ms, each with its
// own phase, and the ids come from TtagIds

#include "streamtiming.h"
#include "txpacket.h"

#include <QRandomGenerator>
#include <QtTest>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <thread>

namespace {

constexpr qint64 kMs = 1000000; // ns

struct timespec at(qint64 ns)
{
    struct timespec ts;
    ts.tv_sec = ns / 1000000000;
    ts.tv_nsec = long(ns % 1000000000);
    return ts;
}

uint ttag(uint txPort, uint id) { return txPort << 8 | id; }

void tx(StreamTiming &st, uint txPort, uint guid, uint id, qint64 ns)
{
    st.recordTxTime(txPort, guid, ttag(txPort, id), at(ns));
}

void rx(StreamTiming &st, uint rxPort, uint txPort, uint guid, uint id,
        qint64 ns)
{
    st.recordRxTime(rxPort, guid, ttag(txPort, id), at(ns));
}

// A marked packet of 'guid' from 'txPort' that reaches 'rxPort'
void measure(StreamTiming &st, uint rxPort, uint txPort, uint guid, uint id,
             qint64 latencyNs, qint64 sentNs = 0)
{
    tx(st, txPort, guid, id, sentNs);
    rx(st, rxPort, txPort, guid, id, sentNs + latencyNs);
}

quint64 samples(StreamTiming &st, uint port, uint guid)
{
    return st.stats(port, guid).samples;
}

struct Event
{
    double seen;    // when its capture thread hands it over, ms
    double time;    // of the packet, ms
    bool isTx;
    uint guid;
    uint id;
};

// What the capture threads see of the marked packets of one TX port
struct Wire
{
    Wire(double latencyMs, double lossRate, double dupRate)
        : latency(latencyMs), loss(lossRate), dup(dupRate),
          phaseTx(random.generateDouble() * 100),
          phaseRx(random.generateDouble() * 100) {}

    static double seen(double t, double phase)
    {
        return (std::floor((t - phase) / 100) + 1) * 100 + phase;
    }

    // A packet of 'guid' sent at 't' for which a mark is due
    void send(double t, uint guid)
    {
        const auto id = ids.next(guid, qint64(t));
        if (!id)
            return;
        marks++;
        events.append({seen(t, phaseTx), t, true, guid, *id});
        if (random.generateDouble() < loss)
            return;
        arrivals++;
        events.append({seen(t + latency, phaseRx), t + latency, false, guid,
                       *id});
        if (random.generateDouble() < dup)
            events.append({seen(t + latency + 5, phaseRx), t + latency + 5,
                           false, guid, *id});
    }

    void sort()
    {
        std::sort(events.begin(), events.end(),
                  [](const Event &a, const Event &b) {
                      return a.seen != b.seen ? a.seen < b.seen
                                              : a.time < b.time;
                  });
    }

    QRandomGenerator random{406};
    double latency, loss, dup, phaseTx, phaseRx;
    TtagIds ids;
    QList<Event> events;
    int marks = 0;
    int arrivals = 0; // marks not lost
};

// From TX port 0 to RX port 1
void deliver(StreamTiming &st, const Event &e)
{
    // Rounded: a time cut short would make a latency 1 ns off
    if (e.isTx)
        tx(st, 0, e.guid, e.id, qRound64(e.time * kMs));
    else
        rx(st, 1, 0, e.guid, e.id, qRound64(e.time * kMs));
}

} // namespace

class TestStreamTiming : public QObject
{
    Q_OBJECT

    qint64 now_ = 0;
    StreamTiming::Clock clock() { return [this] { return now_; }; }

private slots:
    void init() { now_ = 0; }

    void rxBeforeTxIsPaired()
    {
        StreamTiming st(clock());
        rx(st, 1, 0, 5, 3, 7 * kMs);
        now_ = 2000;
        tx(st, 0, 5, 3, 4 * kMs);

        const LatencySummary s = st.stats(1, 5);
        QCOMPARE(s.samples, quint64(1));
        QCOMPARE(s.meanNs, 3.0 * kMs);
    }

    void rxWithoutTxIsDropped()
    {
        StreamTiming st(clock());
        rx(st, 1, 0, 5, 3, 7 * kMs);
        now_ = 2001;
        tx(st, 0, 5, 3, 4 * kMs);
        QCOMPARE(samples(st, 1, 5), quint64(0));

        // The send that came late is still there for its own arrival
        rx(st, 1, 0, 5, 3, 7 * kMs);
        QCOMPARE(samples(st, 1, 5), quint64(1));

        rx(st, 1, 0, 6, 3, 7 * kMs);
        now_ += 2001;
        st.expire();
        tx(st, 0, 6, 3, 4 * kMs);
        QCOMPARE(samples(st, 1, 6), quint64(0));
    }

    void manyStreamsManyMarks_data()
    {
        QTest::addColumn<int>("streams");
        QTest::addColumn<bool>("sameGuid");
        QTest::newRow("128 guids") << 128 << false;
        QTest::newRow("256 guids") << 256 << false;
        QTest::newRow("100 of one guid") << 100 << true;
        QTest::newRow("1000 of one guid") << 1000 << true;
    }
    void manyStreamsManyMarks()
    {
        QFETCH(int, streams);
        QFETCH(bool, sameGuid);
        StreamTiming st(clock());
        Wire wire(1, .02, .02);
        // Interleaved, one packet a second of each stream for a minute
        for (int second = 0; second < 60; second++)
            for (int s = 0; s < streams; s++)
                wire.send(second * 1000.0
                              + s * (sameGuid ? 1000.0 / streams : .01),
                          sameGuid ? 0 : uint(s));
        wire.sort();

        double expireAt = 3000;
        for (const Event &e : std::as_const(wire.events)) {
            while (e.seen >= expireAt) {
                st.expire();
                expireAt += 3000;
            }
            now_ = qint64(e.seen);
            deliver(st, e);
        }

        quint64 measured = 0;
        for (int guid = 0; guid < (sameGuid ? 1 : streams); guid++) {
            const LatencySummary s = st.stats(1, uint(guid));
            measured += s.samples;
            QCOMPARE(s.minNs, kMs);
            QCOMPARE(s.maxNs, kMs);
        }
        QVERIFY(wire.marks > 400);
        QCOMPARE(measured, quint64(wire.arrivals));
    }

    void txPortsAreApart()
    {
        StreamTiming st(clock());
        tx(st, 0, 5, 7, 0);
        tx(st, 1, 5, 7, 100 * kMs);
        rx(st, 2, 0, 5, 7, kMs);
        rx(st, 2, 1, 5, 7, 103 * kMs);

        const LatencySummary s = st.stats(2, 5);
        QCOMPARE(s.samples, quint64(2));
        QCOMPARE(s.minNs, kMs);
        QCOMPARE(s.maxNs, 3 * kMs);
    }

    void duplicateKeepsTheFirst()
    {
        StreamTiming st(clock());
        tx(st, 0, 5, 1, 0);
        rx(st, 1, 0, 5, 1, kMs);
        rx(st, 1, 0, 5, 1, 6 * kMs);
        QCOMPARE(samples(st, 1, 5), quint64(1));
        QCOMPARE(st.stats(1, 5).maxNs, kMs);

        // Both before the send
        rx(st, 1, 0, 6, 1, kMs);
        rx(st, 1, 0, 6, 1, 6 * kMs);
        tx(st, 0, 6, 1, 0);
        QCOMPARE(samples(st, 1, 6), quint64(1));
        QCOMPARE(st.stats(1, 6).maxNs, kMs);

        // The last send of a key replaces the one before
        tx(st, 0, 7, 1, 0);
        tx(st, 0, 7, 1, 10 * kMs);
        rx(st, 1, 0, 7, 1, 12 * kMs);
        QCOMPARE(st.stats(1, 7).maxNs, 2 * kMs);
    }

    void quickRestartsDoNotMix()
    {
        StreamTiming st(clock());
        Wire wire(500, 0, 0);
        constexpr int kJobs = 20, kGuids = 50;
        for (int job = 0; job < kJobs; job++)
            for (int guid = 0; guid < kGuids; guid++)
                wire.send(job * 1000.0 + guid * 20.0, uint(guid));
        wire.sort();

        int job = 0;
        for (const Event &e : std::as_const(wire.events)) {
            while (job < kJobs && e.seen >= job * 1000.0) {
                st.newJob(0);
                job++;
            }
            now_ = qint64(e.seen);
            deliver(st, e);
        }

        for (uint guid = 0; guid < kGuids; guid++) {
            const LatencySummary s = st.stats(1, guid);
            // The last job, and at most the one still in flight at its start
            QVERIFY2(s.samples >= 1 && s.samples <= 2,
                     qPrintable(QString::number(s.samples)));
            QCOMPARE(s.minNs, 500 * kMs);
            QCOMPARE(s.maxNs, 500 * kMs);
        }
    }

    void newJobClearsEveryReceiver()
    {
        StreamTiming st(clock());
        measure(st, 2, 0, 5, 1, kMs);
        measure(st, 3, 0, 5, 2, kMs);
        measure(st, 2, 1, 5, 1, 3 * kMs);
        tx(st, 0, 6, 1, 0);
        tx(st, 1, 6, 1, 0);
        rx(st, 2, 0, 7, 1, kMs);
        rx(st, 2, 1, 7, 1, kMs);

        st.newJob(0);

        QCOMPARE(samples(st, 2, 5), quint64(1));
        QCOMPARE(st.stats(2, 5).minNs, 3 * kMs);
        QCOMPARE(samples(st, 3, 5), quint64(0));
        rx(st, 2, 0, 6, 1, kMs);
        QCOMPARE(samples(st, 2, 6), quint64(0));
        rx(st, 2, 1, 6, 1, kMs);
        QCOMPARE(samples(st, 2, 6), quint64(1));
        tx(st, 0, 7, 1, 0);
        QCOMPARE(samples(st, 2, 7), quint64(0));
        tx(st, 1, 7, 1, 0);
        QCOMPARE(samples(st, 2, 7), quint64(1));

        // The signature has 8 bits for the TX port
        st.newJob(256 + 1);
        QCOMPARE(samples(st, 2, 5), quint64(0));
    }

    void clearPort()
    {
        StreamTiming st(clock());
        measure(st, 2, 0, 5, 1, kMs);
        measure(st, 2, 0, 6, 1, kMs);
        measure(st, 3, 0, 5, 2, kMs);
        rx(st, 2, 0, 7, 1, kMs);
        rx(st, 3, 0, 8, 1, kMs);
        tx(st, 0, 9, 1, 0);

        st.clear(2);

        QCOMPARE(samples(st, 2, 5), quint64(0));
        QCOMPARE(samples(st, 2, 6), quint64(0));
        QCOMPARE(samples(st, 3, 5), quint64(1));
        tx(st, 0, 7, 1, 0);
        QCOMPARE(samples(st, 2, 7), quint64(0));
        tx(st, 0, 8, 1, 0);
        QCOMPARE(samples(st, 3, 8), quint64(1));
        // What was sent is not of the receiving port
        rx(st, 2, 0, 9, 1, kMs);
        QCOMPARE(samples(st, 2, 9), quint64(1));
    }

    void clearOneGuid()
    {
        StreamTiming st(clock());
        measure(st, 2, 0, 5, 1, kMs);
        measure(st, 2, 1, 5, 1, kMs);
        measure(st, 2, 0, 6, 1, kMs);
        measure(st, 3, 0, 5, 2, kMs);
        rx(st, 2, 0, 5, 3, kMs);
        rx(st, 2, 0, 6, 3, kMs);
        rx(st, 3, 0, 5, 4, kMs);

        st.clear(2, 5);

        QCOMPARE(samples(st, 2, 5), quint64(0));
        QCOMPARE(samples(st, 2, 6), quint64(1));
        QCOMPARE(samples(st, 3, 5), quint64(1));
        tx(st, 0, 5, 3, 0);
        QCOMPARE(samples(st, 2, 5), quint64(0));
        tx(st, 0, 6, 3, 0);
        QCOMPARE(samples(st, 2, 6), quint64(2));
        tx(st, 0, 5, 4, 0);
        QCOMPARE(samples(st, 3, 5), quint64(2));
    }

    void ipdvNotAcrossTxPorts()
    {
        StreamTiming st(clock());
        for (uint i = 0; i < 3; i++) {
            measure(st, 2, 0, 5, i, kMs);
            measure(st, 2, 1, 5, i, 3 * kMs);
        }

        const LatencySummary s = st.stats(2, 5);
        QCOMPARE(s.samples, quint64(6));
        QCOMPARE(s.pairs, quint64(4));
        QCOMPARE(s.ipdvMinNs, qint64(0));
        QCOMPARE(s.ipdvMaxNs, qint64(0));
        QCOMPARE(s.ipdvMeanAbsNs, 0.0);
    }

    // The age of a record is that of the injected clock, whatever the time of
    // its packet says
    void expiryUsesInjectedClock()
    {
        StreamTiming st(clock());
        const qint64 year2100 = qint64(4102444800) * 1000 * kMs;
        tx(st, 0, 5, 1, year2100);
        tx(st, 0, 6, 1, 0);
        now_ = 30000;
        st.expire();
        rx(st, 1, 0, 5, 1, year2100 + kMs);
        QCOMPARE(samples(st, 1, 5), quint64(1));
        // Without a pass of the timer
        now_ = 30001;
        rx(st, 1, 0, 6, 1, kMs);
        QCOMPARE(samples(st, 1, 6), quint64(0));
    }

    void pendingIsBounded()
    {
        {
            StreamTiming st(clock());
            constexpr uint kMax = uint(StreamTiming::kMaxPendingTx);
            for (uint guid = 0; guid <= kMax; guid++)
                tx(st, 0, guid, 0, 0);
            rx(st, 1, 0, kMax, 0, kMs);
            QCOMPARE(samples(st, 1, kMax), quint64(0));
            // One that is there is replaced
            tx(st, 0, 0, 0, kMs);
            rx(st, 1, 0, 0, 0, 3 * kMs);
            QCOMPARE(samples(st, 1, 0), quint64(1));
            QCOMPARE(st.stats(1, 0).maxNs, 2 * kMs);
            // Expired records make room
            now_ = 30001;
            st.expire();
            measure(st, 1, 0, kMax + 1, 0, kMs);
            QCOMPARE(samples(st, 1, kMax + 1), quint64(1));
        }
        {
            now_ = 0;
            StreamTiming st(clock());
            constexpr uint kMax = uint(StreamTiming::kMaxPendingRx);
            for (uint guid = 0; guid <= kMax; guid++)
                rx(st, 1, 0, guid, 0, kMs);
            tx(st, 0, kMax, 0, 0);
            QCOMPARE(samples(st, 1, kMax), quint64(0));
            tx(st, 0, 0, 0, 0);
            QCOMPARE(samples(st, 1, 0), quint64(1));
        }
        {
            StreamTiming st(clock());
            constexpr uint kMax = uint(StreamTiming::kMaxTimedStreams);
            for (uint guid = 0; guid <= kMax; guid++)
                measure(st, 1, 0, guid, 0, kMs);
            QCOMPARE(samples(st, 1, kMax - 1), quint64(1));
            QCOMPARE(samples(st, 1, kMax), quint64(0));
            // Those that are timed go on, and each port has its own limit
            measure(st, 1, 0, 0, 1, kMs);
            QCOMPARE(samples(st, 1, 0), quint64(2));
            measure(st, 2, 0, kMax, 2, kMs);
            QCOMPARE(samples(st, 2, kMax), quint64(1));
        }
    }

    void startStopStress()
    {
        StreamTiming st;
        std::atomic<bool> stop{false};
        std::thread sender([&] {
            for (uint i = 0; !stop; i++)
                tx(st, 0, i % 64, i & 0xFF, i);
        });
        std::thread receiver([&] {
            for (uint i = 0; !stop; i++)
                rx(st, 1, 0, i % 64, i & 0xFF, i + 1000);
        });
        for (int cycle = 0; cycle < 1000; cycle++) {
            st.start(0);
            st.stats(1, uint(cycle) % 64);
            st.clear(1, uint(cycle) % 64);
            st.clear(1);
            st.newJob(0);
            st.expire();
            st.stop(0);
        }
        stop = true;
        sender.join();
        receiver.join();

        measure(st, 2, 2, 5, 1, kMs);
        QCOMPARE(samples(st, 2, 5), quint64(1));
    }
};

QTEST_GUILESS_MAIN(TestStreamTiming)

#include "tst_streamtiming.moc"
