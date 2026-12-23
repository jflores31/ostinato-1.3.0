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

#ifndef _BENCH_PORT_H
#define _BENCH_PORT_H

#include "abstractport.h"

#include <QIODevice>
#include <QList>

#include <cstring>

// An AbstractPort with no pcap and no adapter (tst_txbench, OST-400): the packet
// list calls of updatePacketList() are counted, and each packet is copied into
// one reused buffer, so that the build is measured with no allocation per
// packet. Transmit, capture and device emulation do nothing.
class BenchPort : public AbstractPort
{
public:
    explicit BenchPort(int id = 0) : AbstractPort(id, "bench") {}

    quint64 appendedPackets() const { return appendedPackets_; }
    quint64 appendedBytes() const { return appendedBytes_; }
    int packetSets() const { return packetSets_; } // loopNextPacketSet() calls

    bool hasExclusiveControl() override { return false; }
    bool setExclusiveControl(bool) override { return false; }

    void clearPacketList() override
    {
        appendedPackets_ = 0;
        appendedBytes_ = 0;
        packetSets_ = 0;
    }
    void loopNextPacketSet(qint64, qint64, long, long) override
    {
        packetSets_++;
    }
    bool appendToPacketList(long, long, const uchar *packet, int length) override
    {
        if (length < 0 || length > kMaxPktSize)
            return false;
        std::memcpy(copy_, packet, size_t(length));
        appendedPackets_++;
        appendedBytes_ += quint64(length);
        return true;
    }
    void setPacketListLoopMode(bool, quint64, quint64) override {}
    bool setPacketListTtagMarkers(QList<uint>, uint) override { return true; }

    void startTransmit() override {}
    void stopTransmit() override {}
    bool isTransmitOn() override { return false; }
    double lastTransmitDuration() override { return 0; }

    void startCapture() override {}
    void stopCapture() override {}
    bool isCaptureOn() override { return false; }
    QIODevice* captureData() override { return nullptr; }

    void startDeviceEmulation() override {}
    void stopDeviceEmulation() override {}
    int sendEmulationPacket(PacketBuffer *) override { return 0; }

private:
    quint64 appendedPackets_ = 0;
    quint64 appendedBytes_ = 0;
    int packetSets_ = 0;
    uchar copy_[kMaxPktSize];
};

#endif
