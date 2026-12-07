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

#include <cmath>

// Packet counts of the sequential packet list of a port (AbstractPort::
// updatePacketListSequential()): the split of a stream sent in bursts and the
// positions of its T-Tag markers. Everything is 64 bits: on Windows 'ulong'
// has 32.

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

#endif
