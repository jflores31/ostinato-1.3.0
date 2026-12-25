/*
Copyright (C) 2010-2016 Srivats P.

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

#ifndef _PCAP_TX_THREAD_H
#define _PCAP_TX_THREAD_H

#include "abstractport.h"
#include "packetsequence.h"
#include "statstuple.h"
#include "txpacket.h"

#include <QMutex>
#include <QThread>
#include <pcap.h>

#include <atomic>

class PcapTxStats;

class PcapTxThread: public QThread
{
public:
    PcapTxThread(const char *device);
    ~PcapTxThread();

    bool setRateAccuracy(AbstractPort::Accuracy accuracy);
    bool setStreamStatsTracking(bool enable);

    void clearPacketList();
    void loopNextPacketSet(qint64 size, qint64 repeats,
                           long repeatDelaySec, long repeatDelayNsec);
    bool appendToPacketList(long sec, long usec, const uchar *packet,
                            int length);
    void setPacketListLoopMode(bool loop, quint64 secDelay, quint64 nsecDelay);
    bool setPacketListTtagMarkers(QList<uint> markers, uint repeatInterval);

    void setPacketListMemoryLimit(quint64 bytes);
    quint64 packetListMemoryLimit() const;
    bool packetListMemoryLimitReached() const;

    void setHandle(pcap_t *handle);

    // sampler copies them when a transmit ends
    void setStats(StatsTuple *stats, PcapTxStats *sampler);

    StreamStats streamStats(); // reset on read

    void run();

    void start();
    void stop();
    // Asks run() to end and does not wait; false if it does not transmit. Any
    // thread, but not while start() runs, which clears the request
    bool requestStop();
    bool isRunning();
    double lastTxDuration();
    TxWindowStats txWindows() const { return windows_.stats(); }

private:
    enum State
    {
        kNotStarted,
        kRunning,
        kFinished
    };

    static void udelay(unsigned long usec);
    int sendQueueTransmit(pcap_t *p, PacketSequence *seq,
            qint64 &overHead, int sync);
    void updateTxStreamStats();
    void updateSendQueueUsable();

    // Reserves in packetListMemory_ the buffer for 'packets' more packets
    // (packetSequenceBufferSize(packets, 2*sizeof(pcap_pkthdr) +
    // AbstractPort::kMaxPktSize)), creates the sequence, appends it to
    // packetSequenceList_ and makes it currentPacketSequence_. If the limit
    // does not allow it or the sequence is not valid (allocation failed), it
    // deletes the sequence, gives the memory back, sets currentPacketSequence_
    // to NULL and returns false.
    bool appendPacketSequence(quint64 packets);

    // Intermediate state variables used while building the packet list
    PacketSequence *currentPacketSequence_;
    int repeatSequenceStart_;
    quint64 repeatSize_;
    quint64 packetCount_;
    qint64 setDelay_{0};    // usecs to wait after the current packet set

    QList<PacketSequence*> packetSequenceList_;
    PacketListMemory packetListMemory_;
    quint64 packetListSize_; // count of pkts in packet List including repeats

    int returnToQIdx_;
    quint64 loopDelay_; // in nanosecs

    void (*udelayFn_)(unsigned long){udelay};

    bool usingInternalHandle_;
    pcap_t *handle_;
    bool sendQueueUsable_{false}; // link type of handle_ takes a send queue
    std::atomic<bool> stop_;
    std::atomic<State> state_;

    bool trackStreamStats_;
    StatsTuple *stats_{nullptr};
    PcapTxStats *sampler_{nullptr};
    StreamStats streamStats_;
    QMutex streamStatsLock_;
    TtagIds ttagIds_; // never cleared

    double lastTxDuration_{0.0}; // in secs
    TimeStamp startTime_; // of the current transmit
    TxWindows windows_;

    // XXX: Ttag Marker config derived; not updated during Tx
    int firstTtagPkt_;
    QList<uint> ttagDeltaMarkers_;

    // XXX: Ttag related; updated during Tx
    int ttagMarkerIndex_;
    quint64 nextTtagPkt_{0};

    // Sequence numbers of the list: built with it, updated during Tx
    SequenceCounters sequence_;
    friend class TestPcapBackend; // reads the list and its counters

    // XXX: Updated during Tx, only by the Tx thread. stats_->pkts counts
    // only the packets sent; txPktsAttempted_ counts every packet passed
    // to the send function, so it is the position in the packet list of the
    // current transmit: it is the Ttag clock and the position used for
    // stream stats
    quint64 txPktsAttempted_{0};
    quint64 txFailures_{0};
    StreamStats failedStreamStats_; // packets not sent, per GUID
};

#endif

