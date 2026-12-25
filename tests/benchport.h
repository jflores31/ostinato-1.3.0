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
#include "seqtracker.h"

#include <QIODevice>
#include <QList>

#include <atomic>
#include <cstring>
#include <functional>

// An AbstractPort with no pcap and no adapter (tst_txbench, OST-400): the packet
// list calls of updatePacketList() are counted, and each packet is copied into
// one reused buffer, so that the build is measured with no allocation per
// packet. Transmit "sends" each packet of the list once, at startTransmit().
// Capture and device emulation do nothing. A test can play the RX thread of a
// port: what it counts is handed over on updateStreamStats(), and its
// sequences are read and cleared as those of a PcapPort.
class BenchPort : public AbstractPort
{
public:
    explicit BenchPort(int id = 0) : AbstractPort(id, "bench") {}

    quint64 appendedPackets() const { return appendedPackets_; }
    quint64 appendedBytes() const { return appendedBytes_; }
    int packetSets() const { return packetSets_; } // loopNextPacketSet() calls

    // Transmit: the packets from the n-th on (from 0) fail
    void failSendsFrom(quint64 n) { failFrom_ = n; }
    // The transmit goes on until stopTransmit() or finishTransmit()
    void keepTransmitting(bool keep) { keep_ = keep; }
    void finishTransmit() { transmitting_ = false; }
    int startCalls() const { return startCalls_; }
    int stopCalls() const { return stopCalls_; }
    // Called while the list is built (from clearPacketList()) and stopped
    std::function<void()> hook;
    // The packet sets of the last list and what drone gave for each, kept when
    // a test asks: it allocates for each packet
    struct Sent { long sec, nsec; QByteArray frame; };
    struct Set { qint64 repeats; long delaySec, delayNsec; QList<Sent> packets; };
    bool keepSets = false;
    QList<Set> sets;
    bool ethernet = true;
    bool framesAreEthernet() const override { return ethernet; }
    // 256 on Windows, 16 on Linux; 1 here
    void setMinPacketSetSize(ulong packets) { minPacketSetSize_ = packets; }

    void setPacketListMemoryLimit(quint64 bytes) override { limit_ = bytes; }
    quint64 packetListMemoryLimit() const override { return limit_; }
    bool packetListMemoryLimitReached() const override { return limitReached_; }

    StreamStats pendingRx;
    RxSequences rxSequences;
    // Called by a read of the stream stats, under the read lock of the port
    std::function<void()> statsHook;
    void updateStreamStats() override
    {
        if (statsHook)
            statsHook();
        QWriteLocker lock(&streamStatsLock_);
        for (auto it = pendingRx.cbegin(); it != pendingRx.cend(); ++it) {
            streamStats_[it.key()].rx_pkts += it->rx_pkts;
            streamStats_[it.key()].rx_bytes += it->rx_bytes;
        }
        pendingRx.clear();
    }
    std::optional<SeqCounts> rxSequenceCounts(uint guid) override
    {
        return rxSequences.counts(guid);
    }
    void clearRxSequences(uint guid) override
    {
        if (guid == UINT_MAX)
            rxSequences.clear();
        else
            rxSequences.clear(guid);
    }

    bool hasExclusiveControl() override { return false; }
    bool setExclusiveControl(bool) override { return false; }

    void clearPacketList() override
    {
        appendedPackets_ = 0;
        appendedBytes_ = 0;
        packetSets_ = 0;
        limitReached_ = false;
        sets.clear();
        if (hook)
            hook();
    }
    void loopNextPacketSet(qint64, qint64 repeats, long sec, long nsec) override
    {
        packetSets_++;
        if (keepSets)
            sets.append({repeats, sec, nsec, {}});
    }
    bool appendToPacketList(long sec, long nsec, const uchar *packet,
                            int length) override
    {
        if (length < 0 || length > kMaxPktSize)
            return false;
        if (limit_ && appendedBytes_ + quint64(length) > limit_) {
            limitReached_ = true;
            return false;
        }
        std::memcpy(copy_, packet, size_t(length));
        if (keepSets && !sets.isEmpty())
            sets.last().packets.append({sec, nsec,
                QByteArray(reinterpret_cast<const char*>(packet), length)});
        appendedPackets_++;
        appendedBytes_ += quint64(length);
        return true;
    }
    void setPacketListLoopMode(bool, quint64, quint64) override {}
    bool setPacketListTtagMarkers(QList<uint>, uint) override { return true; }

    void startTransmit() override
    {
        startCalls_++;
        const quint64 sent = qMin(appendedPackets_, failFrom_);
        stats_.txAttempts += appendedPackets_;
        stats_.txPkts += sent;
        stats_.txFailures += appendedPackets_ - sent;
        transmitting_ = keep_;
    }
    void stopTransmit() override
    {
        stopCalls_++;
        if (hook)
            hook();
        transmitting_ = false;
    }
    bool isTransmitOn() override { return transmitting_; }
    // What the engine would have measured, set by a test
    double lastDuration = 0;
    TxWindowStats windows;
    double lastTransmitDuration() override { return lastDuration; }
    TxWindowStats txWindows() override { return windows; }

    void startCapture() override { capturing_ = true; }
    void stopCapture() override { capturing_ = false; }
    bool isCaptureOn() override { return capturing_; }
    QIODevice* captureData() override { return nullptr; }

    void startDeviceEmulation() override {}
    void stopDeviceEmulation() override {}
    int sendEmulationPacket(PacketBuffer *) override
    {
        emulationPackets_++;
        return 0;
    }
    int emulationPackets() const { return emulationPackets_; }

private:
    std::atomic<int> emulationPackets_{0};
    quint64 appendedPackets_ = 0;
    quint64 appendedBytes_ = 0;
    int packetSets_ = 0;
    quint64 limit_ = 0;
    bool limitReached_ = false;
    quint64 failFrom_ = ~quint64(0);
    bool keep_ = false;
    std::atomic<bool> transmitting_{false};
    std::atomic<bool> capturing_{false};
    std::atomic<int> startCalls_{0};
    std::atomic<int> stopCalls_{0};
    uchar copy_[kMaxPktSize];
};

#endif
