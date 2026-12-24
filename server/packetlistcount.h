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

#ifndef _PACKET_LIST_COUNT_H
#define _PACKET_LIST_COUNT_H

#include <QList>
#include <QtGlobal>

#include <algorithm>
#include <cmath>
#include <limits>

// Packet counts of the sequential packet list of a port (AbstractPort::
// updatePacketListSequential()): the split of a stream sent in bursts and the
// positions of its T-Tag markers. Everything is 64 bits: on Windows 'ulong'
// has 32.

// The longest gap of a packet list, so that it and its sums fit in 64 bits
constexpr double kMaxGapNs = 1e18;

struct PacketSetSplit {
    quint64 n = 0;  // repeats of the set of x packets
    quint64 x = 0;  // packets in the set; 0 when n is 0
    quint64 y = 0;  // packets after the repeats
};

// A stream sent in bursts: burstSize * numBursts packets, computed in 64 bits,
// as n repeats of 'setSize' packets (the lcm of the frame variable count and
// burstSize) plus y more: n * x + y == burstSize * numBursts
inline PacketSetSplit burstPacketSplit(quint64 setSize, quint32 burstSize,
                                       quint32 numBursts)
{
    const quint64 total = quint64(burstSize) * numBursts;
    if (setSize == 0)
        setSize = 1;

    PacketSetSplit split;
    split.n = total / setSize;
    split.y = total % setSize;
    split.x = split.n ? setSize : 0;
    return split;
}

constexpr qsizetype kMaxTtagMarkers = qsizetype(1) << 20;

// Frames with no data, which are not sent, in one build of the packet list
constexpr quint64 kMaxEmptyFrames = 10'000'000;
// Steps of the turn of an interleaved list by streams (each step looks at every
// stream). Measured: 1.3 to 3 ns a visit, and the turn is walked twice with the
// port locked, so under the 30 s timeout of the client
constexpr quint64 kMaxScheduleVisits = 2'000'000'000;

// Appends the positions of the packets that carry a T-Tag in a run of
// 'pktCount' packets that starts at packet 'first': one every 'interval'
// packets, with 'interval' clamped to [1, 4294967295] (NaN counts as 1 and
// infinity as the maximum). Positions are stored modulo 2^32 (the TX thread
// only uses their differences). Stops when 'markers' holds kMaxTtagMarkers
// entries; returns false if it stopped there before the end of the run.
inline bool appendTtagMarkers(QList<uint> *markers, quint64 first,
                              quint64 pktCount, double interval)
{
    constexpr quint64 kMaxStep = 0xFFFFFFFFu;
    quint64 step = 1;

    if (interval >= double(kMaxStep))
        step = kMaxStep;
    else if (interval >= 1)   // false for NaN
        step = quint64(interval);

    for (quint64 k = 0; k < pktCount; ) {
        if (markers->size() >= kMaxTtagMarkers)
            return false;
        markers->append(uint(first + k));

        if (pktCount - k <= step)   // k + step would be past the end
            break;
        k += step;
    }
    return true;
}

// Packets between two T-Tag markers of a stream in the sequential list: one
// marker every 'intervalNs' of transmission. 'loopDelayNs' (> 0) is the time
// between two groups of 'groupSize' packets: a burst, or 1 packet when the
// stream is sent per packet or at line rate. 0 counts as 1. With groups of
// more than one packet, the interval is whole groups, at least one, so the
// markers fall on the first packet of a burst. Over 2^32 - 1 packets between
// markers appendTtagMarkers() clamps the step, and a marker may then miss the
// start of a burst: an edge case.
inline double ttagMarkerInterval(double intervalNs, quint64 loopDelayNs,
                                 quint64 groupSize)
{
    const double groups = intervalNs / double(loopDelayNs);

    if (groupSize <= 1)
        return groups;

    // Whole groups, at least one (NaN counts as one)
    const double wholeGroups = groups >= 1 ? std::floor(groups) : 1;
    return wholeGroups * double(groupSize);
}

// Transmission time, in ns, of 'pktCount' packets sent as groups of
// 'groupSize' (0 counts as 1) every 'loopDelayNs': the groups, rounded up,
// times 'loopDelayNs'. A double, so it never overflows.
inline double streamDurationNs(quint64 pktCount, quint64 loopDelayNs,
                               quint64 groupSize)
{
    if (groupSize == 0)
        groupSize = 1;

    const quint64 groups = pktCount / groupSize + (pktCount % groupSize ? 1 : 0);
    return double(groups) * double(loopDelayNs);
}

// How many passes of the packet list make up 'intervalNs': the T-Tag markers
// repeat every that many passes. floor(intervalNs / durationNs), clamped to
// [1, 4294967295]; a duration of 0, negative or NaN gives 1.
inline uint ttagRepeatPasses(double intervalNs, double durationNs)
{
    constexpr double kMaxPasses = 4294967295.0;

    if (!(durationNs > 0))   // also true for NaN
        return 1;

    const double passes = std::floor(intervalNs / durationNs);
    if (!(passes >= 1))      // also true for NaN
        return 1;
    if (passes >= kMaxPasses)
        return uint(kMaxPasses);
    return uint(passes);
}

// One stream of the interleaved packet list. Gaps in ns: after packet k
// (counting from 0) the gap is ipg1 if k + 1 < np1, else ipg2; after burst b
// it is ibg1 if b + 1 < nb1, else ibg2 (what AbstractPort computes today)
struct InterleavedStream {
    quint64 burstSize = 1;
    quint64 ipg1 = 0, ipg2 = 0, np1 = 0;
    quint64 ibg1 = 0, ibg2 = 0, nb1 = 0;
};

enum class InterleavedVisit { Added, Skipped, Stop };

// Walks the schedule of the interleaved list from time 0, in steps of
// 'minGap' ns (0 counts as 1), while the time is below durSec.durNsec. At
// each step every stream whose next burst is due sends it (a stream sends its
// burst at the first step whose time is equal to or later than the scheduled
// time): for each of its packets it calls
//   visit(int stream, quint64 index, quint64 sec, quint64 nsec,
//         quint64 burstSec, quint64 burstNsec)
// 'index' counts every packet of the stream, skipped ones too; sec.nsec is
// the time of the step and burstSec.burstNsec the scheduled time of the
// burst. The stream's schedule and index advance whatever 'visit' returns,
// so a skipped packet does not stall the stream. Returns false as soon as
// 'visit' returns Stop.
template <class Visit>
bool forEachInterleavedPacket(const QList<InterleavedStream> &streams,
                              quint64 minGap, quint64 durSec, quint64 durNsec,
                              Visit visit)
{
    constexpr quint64 kNsPerSec = 1000000000;
    const int n = int(streams.size());
    QList<quint64> schedSec(n, 0), schedNsec(n, 0);
    QList<quint64> pktCount(n, 0), burstCount(n, 0);
    quint64 sec = 0;
    quint64 nsec = 0;

    if (minGap == 0)
        minGap = 1;

    do {
        for (int i = 0; i < n; i++) {
            const InterleavedStream &s = streams.at(i);

            // If a burst is not scheduled yet (its time is later than the
            // step's, seconds first), look at the next stream
            if ((schedSec.at(i) > sec)
                    || ((schedSec.at(i) == sec) && (schedNsec.at(i) > nsec)))
                continue;

            const quint64 burstSec = schedSec.at(i);
            const quint64 burstNsec = schedNsec.at(i);

            for (quint64 j = 0; j < s.burstSize; j++) {
                const InterleavedVisit r = visit(i, pktCount.at(i), sec, nsec,
                                                 burstSec, burstNsec);
                if (r == InterleavedVisit::Stop)
                    return false;

                pktCount[i]++;
                schedNsec[i] += (pktCount.at(i) < s.np1) ? s.ipg1 : s.ipg2;
                schedSec[i] += schedNsec.at(i) / kNsPerSec;
                schedNsec[i] %= kNsPerSec;
            }

            burstCount[i]++;
            schedNsec[i] += (burstCount.at(i) < s.nb1) ? s.ibg1 : s.ibg2;
            schedSec[i] += schedNsec.at(i) / kNsPerSec;
            schedNsec[i] %= kNsPerSec;
        }

        nsec += minGap;
        sec += nsec / kNsPerSec;
        nsec %= kNsPerSec;
    } while ((sec < durSec) || ((sec == durSec) && (nsec < durNsec)));

    return true;
}

// The rate of a stream: packets per second, or bursts of burstSize packets
struct InterleavedRate {
    bool bursts = false;
    double rate = 0;
    quint64 burstSize = 1;
};

// What the port builds for them and then repeats: a turn of durationNs
struct InterleavedPlan {
    QList<InterleavedStream> streams;
    quint64 minGap = 1;
    quint64 durationNs = 100;
};

// A rate that is not finite and over 0 counts as 0: top speed
inline double interleavedUsableRate(double rate)
{
    return std::isfinite(rate) && rate > 0 ? rate : 0;
}

// The bursts that forEachInterleavedPacket() takes from a stream in a turn,
// without walking it
inline quint64 interleavedTurnBursts(quint64 gap1, quint64 gap2, quint64 n1,
                                     quint64 step, quint64 turnNs)
{
    const quint64 last = (turnNs - 1) / step * step;
    if (gap2 == 0) // top speed, or over 1e9 a second: one at each step
        return last / step + 1;
    const quint64 m = n1 > 0 ? n1 - 1 : 0; // gaps of gap1
    if (m > last / gap1)   // not m * gap1, which may not fit in 64 bits
        return last / gap1 + 1;
    return m + (last - m * gap1) / gap2 + 1;
}

// Largest deviation, in %, of what a turn of the plan sends from the rates; 0
// with no stream that has a rate
inline double interleavedDeviationPct(const QList<InterleavedRate> &rates,
                                      const InterleavedPlan &plan)
{
    double worst = 0;
    const quint64 step = qMax<quint64>(plan.minGap, 1);
    for (qsizetype i = 0; i < plan.streams.size(); i++) {
        const InterleavedStream &s = plan.streams.at(i);
        const double rate = interleavedUsableRate(rates.at(i).rate);
        if (rate == 0 || s.burstSize == 0)
            continue;
        const quint64 sent = rates.at(i).bursts
            ? interleavedTurnBursts(s.ibg1, s.ibg2, s.nb1, step,
                                    plan.durationNs)
            : interleavedTurnBursts(s.ipg1, s.ipg2, s.np1, step,
                                    plan.durationNs);
        const double perSec = double(sent) * 1e9 / double(plan.durationNs);
        worst = qMax(worst, std::abs(perSec / rate - 1) * 100);
    }
    return worst;
}

// The gaps of each stream, the step (the shortest gap) and the turn: the
// longest gap, at least 1000 ns and at least 100 steps. A stream with a burst
// size of 0 sends nothing and takes no part in them. With exactRates the turn is
// 1 to 100 longest gaps: the fewest that keep every stream within 1 % of its
// rate, or else the closest
// FIXME: the gaps add up over a duration of 1 sec (np1, nb1); this was fine
// when the actual packet list duration was also 1sec. But in the current code
// (post Turbo changes), the latter can be different!
inline InterleavedPlan interleavedPlan(const QList<InterleavedRate> &rates,
                                       bool exactRates = false)
{
    constexpr quint64 kNoGap = ~quint64(0);
    InterleavedPlan plan;
    quint64 minGap = kNoGap;
    quint64 duration = 1000; // ns

    for (const InterleavedRate &r : rates) {
        if (r.burstSize == 0) {
            InterleavedStream none;
            none.burstSize = 0;
            plan.streams.append(none);
            continue;
        }

        const double rate = interleavedUsableRate(r.rate);
        // Gaps between packets, or bursts: the first 'n1' of them are 'gap1'
        quint64 gap1 = 0, gap2 = 0, n1 = 0;
        if (rate > 0) {
            const double gap = qMin(1e9 / rate, kMaxGapNs);
            gap1 = quint64(std::ceil(gap));
            gap2 = quint64(std::floor(gap));
            n1 = quint64((gap - double(gap2)) * rate);
        }

        if (gap2 && gap2 < minGap)
            minGap = gap2;
        duration = qMax(duration, r.bursts || n1 ? gap1 : gap2);

        InterleavedStream st;
        if (r.bursts) {
            st.burstSize = r.burstSize;
            st.ibg1 = gap1;
            st.ibg2 = gap2;
            st.nb1 = n1;
        } else {
            st.ipg1 = gap1;
            st.ipg2 = gap2;
            st.np1 = n1;
        }
        plan.streams.append(st);
    }

    const quint64 longestGap = duration;

    // handle burst/packet rate = 0
    // i.e. send all streams "simultaneously" as fast as possible
    // as a result all streams will be at the same rate e.g. for 2 streams,
    // it would 50% each; for 3 streams - all at 33.3% and so on
    // FIXME: Should we calc minGap based on max line rate and avg pkt size?
    if (minGap == kNoGap) {
        minGap = 1;
        duration = 1;
    }

    // For better accuracy, unless 100 steps do not fit in 64 bits
    if (minGap <= kNoGap / 100)
        duration = qMax(duration, minGap * 100);

    plan.minGap = minGap;
    plan.durationNs = duration;

    const bool rated = std::any_of(
        rates.cbegin(), rates.cend(), [](const InterleavedRate &r) {
            return r.burstSize && interleavedUsableRate(r.rate) > 0;
        });
    if (!exactRates || !rated)
        return plan;

    quint64 best = duration;
    double bestPct = std::numeric_limits<double>::infinity();
    for (quint64 k = 1; k <= 100 && longestGap <= kNoGap / k; k++) {
        plan.durationNs = k * longestGap;
        // Never under the usual turn: the delay of a list of a few packets is
        // sent in whole us, and its rate would be lost
        if (plan.durationNs < duration)
            continue;
        const double pct = interleavedDeviationPct(rates, plan);
        if (pct < bestPct) {
            best = plan.durationNs;
            bestPct = pct;
        }
        if (pct <= 1)
            break;
    }
    plan.durationNs = best;
    return plan;
}

#endif
