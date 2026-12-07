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

#endif
