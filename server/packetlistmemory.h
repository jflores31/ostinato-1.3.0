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

#ifndef _PACKET_LIST_MEMORY_H
#define _PACKET_LIST_MEMORY_H

#include <QVariant>
#include <QtGlobal>

#include <limits>

// Memory of the packet list of a port (PcapTxThread): the buffer of each packet
// sequence, a limit for what the list reserves, and the limit from drone.ini.
// Everything is 64 bits and never overflows.

// Default and largest buffer of a packet sequence: the size every sequence had
// before (1 MiB)
constexpr quint64 kMaxPacketSequenceBuffer = 1024*1024;

// Buffer for a packet sequence that will hold 'packets' more packets of up to
// 'perPacketBytes' bytes each, headers included: enough for all of them, at
// most kMaxPacketSequenceBuffer. 0 packets (not known) or 0 bytes give
// kMaxPacketSequenceBuffer. Never overflows.
inline quint64 packetSequenceBufferSize(quint64 packets,
                                        quint64 perPacketBytes)
{
    if (packets == 0 || perPacketBytes == 0)
        return kMaxPacketSequenceBuffer;

    // packets * perPacketBytes > kMaxPacketSequenceBuffer, without the product
    if (packets > kMaxPacketSequenceBuffer / perPacketBytes)
        return kMaxPacketSequenceBuffer;

    return packets * perPacketBytes;
}

// Memory reserved by the packet list of a port, against a limit
class PacketListMemory
{
public:
    // 0 = no limit
    void setLimit(quint64 bytes) { limit_ = bytes; }
    quint64 limit() const { return limit_; }
    quint64 used() const { return used_; }

    // Whether a reserve() failed since the last clear()
    bool limitReached() const { return limitReached_; }

    // Takes 'bytes' and returns true if used() + bytes stays within the limit,
    // or there is no limit; otherwise takes nothing, marks the limit as
    // reached and returns false. Never overflows: with no limit, used()
    // saturates at the largest quint64.
    bool reserve(quint64 bytes)
    {
        constexpr quint64 kMax = (std::numeric_limits<quint64>::max)();

        if (limit_ == 0) {
            used_ = bytes > kMax - used_ ? kMax : used_ + bytes;
            return true;
        }

        // used_ + bytes <= limit_, without the sum
        if (used_ > limit_ || bytes > limit_ - used_) {
            limitReached_ = true;
            return false;
        }

        used_ += bytes;
        return true;
    }

    // Gives back bytes taken by reserve(); used() never goes below 0
    void release(quint64 bytes)
    {
        used_ = bytes > used_ ? 0 : used_ - bytes;
    }

    // used() 0 and the limit not reached; the limit stays
    void clear()
    {
        used_ = 0;
        limitReached_ = false;
    }

private:
    quint64 limit_{0};
    quint64 used_{0};
    bool limitReached_{false};
};

// Packet list memory limit of each port, in bytes, from PacketList/MaxMemory
// (MiB) of drone.ini: a whole number of MiB, 0 for no limit. Missing: half of
// 'physicalBytes', or no limit if that is 0. Present but not valid (not a
// whole number, negative, or more than 2^64 - 1 bytes): the same default, and
// '*settingValid' false. Otherwise '*settingValid' is true.
inline quint64 packetListMemoryLimit(const QVariant &maxMemoryMiB,
                                     quint64 physicalBytes,
                                     bool *settingValid = nullptr)
{
    // Largest whole number of MiB that fits in 64 bits of bytes
    constexpr quint64 kMaxMiB = (std::numeric_limits<quint64>::max)() >> 20;
    const quint64 defaultLimit = physicalBytes / 2;

    if (settingValid)
        *settingValid = true;

    if (!maxMemoryMiB.isValid())
        return defaultLimit;

    bool ok = false;
    const quint64 mib = maxMemoryMiB.toString().toULongLong(&ok, 10);
    if (!ok || mib > kMaxMiB) {
        if (settingValid)
            *settingValid = false;
        return defaultLimit;
    }

    return mib << 20;
}

// Physical memory of this computer in bytes, 0 if it cannot be read
quint64 physicalMemoryBytes();

#endif
