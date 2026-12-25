/*
Copyright (C) 2010-2012 Srivats P.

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

#ifndef _SERVER_ABSTRACT_PORT_H
#define _SERVER_ABSTRACT_PORT_H

#include "../common/framevalueattrib.h"
#include "../common/protocol.pb.h"
#include "safetypolicy.h"
#include "seqtracker.h"
#include "streamstats.h"
#include "streamtiming.h"
#include "txpacket.h"

#include <QHostAddress>
#include <QList>
#include <QReadWriteLock>
#include <QSet>
#include <QtGlobal>

#include <atomic>
#include <limits.h>
#include <optional>

class DeviceManager;
struct InterfaceInfo;
class PacketBuffer;
class QIODevice;
class StreamBase;

// TODO: send notification back to client(s)
#define Xnotify qWarning

// Where the frames of a packet list go, for the audit log
struct TargetSummary
{
    // shortcut: what is past this many distinct ones is not counted, only
    // told (more_targets); raise it if a log has to hold more
    static constexpr int kMax = 10000;
    void add(const uchar *frame, int length);

    QString first;                  // empty: no frame has a destination
    QSet<QHostAddress> targets;
    bool more = false;              // there were more than kMax
    QSet<size_t> nonIp, unreadable; // a hash of each distinct frame
};

class AbstractPort
{
public:
    struct PortStats
    {
        quint64    rxPkts;
        quint64    rxBytes;
        quint64    rxPps;
        quint64    rxBps;

        quint64    rxDrops;
        quint64    rxErrors;
        quint64    rxFifoErrors;
        quint64    rxFrameErrors;

        quint64    txPkts;
        quint64    txBytes;
        quint64    txPps;
        quint64    txBps;

        // Counted by the transmit engine: the packets passed to the send call,
        // and those of them that it did not send
        quint64    txAttempts;
        quint64    txFailures;
    };

    enum Accuracy
    {
        kHighAccuracy,
        kMediumAccuracy,
        kLowAccuracy,
    };

    AbstractPort(int id, const char *device);
    virtual ~AbstractPort();

    bool isUsable() { return isUsable_; }

    virtual void init();

    int id() { return data_.port_id().id(); }
    const char* name() { return data_.name().c_str(); }
    void protoDataCopyInto(OstProto::Port *port) { port->CopyFrom(data_); }

    bool canModify(const OstProto::Port &port, bool *dirty);
    bool modify(const OstProto::Port &port);

    const InterfaceInfo* interfaceInfo() const;

    virtual OstProto::LinkState linkState() { return linkState_; }
    virtual bool hasExclusiveControl() = 0;
    virtual bool setExclusiveControl(bool exclusive) = 0;

    int streamCount() { return streamList_.size(); }
    StreamBase* streamAtIndex(int index);
    StreamBase* stream(int streamId);
    bool addStream(StreamBase *stream);
    bool deleteStream(int streamId);

    bool isDirty() { return isSendQueueDirty_; }
    void setDirty() { isSendQueueDirty_ = true; }

    virtual bool setTrackStreamStats(bool enable);

    Accuracy rateAccuracy();
    virtual bool setRateAccuracy(Accuracy accuracy);

    virtual void clearPacketList() = 0;
    virtual void loopNextPacketSet(qint64 size, qint64 repeats,
            long repeatDelaySec, long repeatDelayNsec) = 0;
    virtual bool appendToPacketList(long sec, long nsec, const uchar *packet, 
            int length) = 0;
    virtual void setPacketListLoopMode(bool loop, 
            quint64 secDelay, quint64 nsecDelay) = 0;
    virtual bool setPacketListTtagMarkers(QList<uint> markers,
            uint repeatInterval) = 0;
    virtual int updatePacketList();

    // The limits of drone.ini: given before drone listens, never changed
    void setSafetyPolicy(SafetyPolicy policy) { safety_ = std::move(policy); }
    const SafetyPolicy &safetyPolicy() const { return safety_; }
    // Why the last packet list was refused by them; empty if it was not
    const QString &safetyProblem() const { return safetyProblem_; }
    // Whether the frames the port sends can be read as Ethernet
    virtual bool framesAreEthernet() const { return true; }

    // From now on each packet list is built with its summary, as the audit log
    // needs
    void keepTargetSummary() { keepTargets_ = true; }
    // Of the last packet list; nullptr if it was not read
    const TargetSummary* targetSummary() const {
        return targets_ ? &*targets_ : nullptr;
    }

    // Set while drone wants to stop this port and waits for its lock, so that
    // a long call that holds it gives way. Any thread
    void setStopWanted(bool wanted) { stopWanted_ = wanted; }
    bool stopWanted() const { return stopWanted_; }

    // Packet list memory limit in bytes (0 = no limit), and whether the last
    // packet list build stopped at it
    virtual void setPacketListMemoryLimit(quint64 /*bytes*/) {}
    virtual quint64 packetListMemoryLimit() const { return 0; }
    virtual bool packetListMemoryLimitReached() const { return false; }

    // Largest packet of the packet list, in bytes
    static const int kMaxPktSize = 16384;
    // Bytes on the line of a frame of 'length' without its FCS
    static quint64 wireBytes(int length);

    virtual void startTransmit() = 0;
    virtual void stopTransmit() = 0;
    virtual bool isTransmitOn() = 0;
    // Asks the transmit to end and does not wait; false if there was none. Any
    // thread, with no lock of the port, but not while startTransmit() runs
    virtual bool requestStop() { return false; }
    virtual double lastTransmitDuration() = 0;
    // Rate of the last transmit, window by window
    virtual TxWindowStats txWindows() { return {}; }

    virtual void startCapture() = 0;
    virtual void stopCapture() = 0;
    virtual bool isCaptureOn() = 0;
    virtual QIODevice* captureData() = 0;

    virtual void stats(PortStats *stats);
    virtual void resetStats() { epochStats_ = stats_; }

    LatencySummary streamTimingStats(uint guid);
    void clearStreamTiming(uint guid = UINT_MAX);

    // FIXME: combine single and All calls?
    void streamStats(uint guid, OstProto::StreamStatsList *stats);
    void streamStatsAll(OstProto::StreamStatsList *stats);
    void resetStreamStats(uint guid);
    void resetStreamStatsAll();
    virtual void updateStreamStats() {
        // subclasses may implement - if required
    }
    // The sequence numbers of a GUID received on this port, for those that
    // count them; guid UINT_MAX clears all
    virtual std::optional<SeqCounts> rxSequenceCounts(uint /*guid*/) {
        return std::nullopt;
    }
    virtual void clearRxSequences(uint /*guid*/ = UINT_MAX) {}

    DeviceManager* deviceManager();
    virtual void startDeviceEmulation() = 0;
    virtual void stopDeviceEmulation() = 0;
    virtual int sendEmulationPacket(PacketBuffer *pktBuf) = 0;

    void clearDeviceNeighbors();
    // False if left half done, because of stopWanted()
    bool resolveDeviceNeighbors();

    quint64 deviceMacAddress(int streamId, int frameIndex);
    quint64 neighborMacAddress(int streamId, int frameIndex);

protected:

    void addNote(QString note);
    // For a port that sends no packet list: nothing is left to apply
    void setClean() { isSendQueueDirty_ = false; }

    int updatePacketListSequential();
    int updatePacketListInterleaved();

    // Called when a packet could not be added to the packet list: empties the
    // list and returns the error to report, FrameValueAttrib::MemoryLimitError
    // if the packet list memory limit was reached, OutOfMemoryError if not
    int packetListAppendFailed();

    // For a list the safety policy refuses: empties it, keeps why and returns
    // the flag
    int refusePacketList(FrameValueAttrib::ErrorFlag flag,
                         const QString &problem);
    QString targetProblem(const uchar *frame, int length, uint streamId) const;

    bool isUsable_;
    OstProto::Port          data_;
    OstProto::LinkState     linkState_;
    ulong minPacketSetSize_;
    Accuracy rateAccuracy_;

    quint64 maxStatsValue_;
    struct PortStats    stats_;
    StreamStats streamStats_;
    QReadWriteLock streamStatsLock_;
    //! \todo Need lock for stats access/update

    const uint kTtagTimeInterval_{1}; // in seconds

    struct InterfaceInfo *interfaceInfo_;
    DeviceManager *deviceManager_;

private:
    // One element of the reply of getStreamStats()
    void addStreamStats(uint guid, const StreamStatsTuple &sst,
            double txDuration, OstProto::StreamStatsList *stats);

    bool    isSendQueueDirty_;
    std::atomic<bool> stopWanted_{false};

    SafetyPolicy safety_;
    QString safetyProblem_;
    bool keepTargets_{false};
    std::optional<TargetSummary> targets_;

    uchar   pktBuf_[kMaxPktSize];

    // When finding a corresponding device for a packet, we need to inspect
    // only uptil the L3 header; in the worst case this would be -
    // mac (12) + 4 x vlan (16) + ethType (2) + ipv6 (40) = 74 bytes
    // let's round it up to 80 bytes
    static const int kMaxL3PktSize = 80;

    /*! \note StreamBase::id() and index into streamList[] are NOT same! */
    QList<StreamBase*>  streamList_;

    struct PortStats    epochStats_;

    StreamTiming *streamTiming_{nullptr};
};

#endif
