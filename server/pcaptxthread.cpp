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

#include "pcaptxthread.h"

#include "pcapfilters.h"
#include "pcaptxstats.h"
#include "sign.h"
#include "statstuple.h"
#include "timestamp.h"
#include "txpacket.h"

#include <QDeadlineTimer>
#include <QtDebug>

#include <limits>

PcapTxThread::PcapTxThread(const char *device)
{
    char errbuf[PCAP_ERRBUF_SIZE] = "";

    setObjectName(QString("Tx:%1").arg(device));

#ifdef Q_OS_WIN32
    LARGE_INTEGER   freq;
    if (QueryPerformanceFrequency(&freq))
        gTicksFreq = freq.QuadPart;
    else
        Q_ASSERT_X(false, "PcapTxThread::PcapTxThread",
                "This Win32 platform does not support performance counter");
#endif
    state_ = kNotStarted;
    stop_ = false;
    trackStreamStats_ = false;
    clearPacketList();
    handle_ = pcap_open_live(device, 64 /* FIXME */, 0, 1000 /* ms */, errbuf);

    if (handle_ == NULL)
        goto _open_error;

    usingInternalHandle_ = true;
    updateSendQueueUsable();

    return;

_open_error:
    qDebug("%s: Error opening port %s: %s\n", __FUNCTION__, device, errbuf);
    usingInternalHandle_ = false;
}

PcapTxThread::~PcapTxThread()
{
    // A QThread destroyed while it runs aborts, and run() uses the handle
    if (isRunning())
        stop();
    wait();

    if (usingInternalHandle_)
        pcap_close(handle_);
}

bool PcapTxThread::setRateAccuracy(
        AbstractPort::Accuracy accuracy)
{
    switch (accuracy) {
    case AbstractPort::kHighAccuracy:
        udelayFn_ = udelay;
        qWarning("%s: rate accuracy set to High - busy wait", __FUNCTION__);
        break;
    case AbstractPort::kLowAccuracy:
        udelayFn_ = QThread::usleep;
        qWarning("%s: rate accuracy set to Low - usleep", __FUNCTION__);
        break;
    default:
        qWarning("%s: unsupported rate accuracy value %d", __FUNCTION__,
                accuracy);
        return false;
    }
    return true;
}

bool PcapTxThread::setStreamStatsTracking(bool enable)
{
    trackStreamStats_ = enable;
    return true;
}

void PcapTxThread::setPacketListMemoryLimit(quint64 bytes)
{
    packetListMemory_.setLimit(bytes);
}

quint64 PcapTxThread::packetListMemoryLimit() const
{
    return packetListMemory_.limit();
}

bool PcapTxThread::packetListMemoryLimitReached() const
{
    return packetListMemory_.limitReached();
}

void PcapTxThread::clearPacketList()
{
    Q_ASSERT(!isRunning());
    // \todo lock for packetSequenceList
    while(packetSequenceList_.size())
        delete packetSequenceList_.takeFirst();

    packetListMemory_.clear();
    sequence_.clear();

    currentPacketSequence_ = NULL;
    repeatSequenceStart_ = -1;
    repeatSize_ = 0;
    packetCount_ = 0;

    packetListSize_ = 0;
    returnToQIdx_ = -1;

    setPacketListLoopMode(false, 0, 0);
}

bool PcapTxThread::appendPacketSequence(quint64 packets)
{
    // Every packet takes its pcap header, and the header the queue adds
    const quint64 bufferSize = packetSequenceBufferSize(packets,
            2*sizeof(pcap_pkthdr) + AbstractPort::kMaxPktSize);

    if (!packetListMemory_.reserve(bufferSize)) {
        currentPacketSequence_ = NULL;
        return false;
    }

    PacketSequence *seq = new PacketSequence(trackStreamStats_, bufferSize);
    if (!seq->isValid()) {
        delete seq;
        packetListMemory_.release(bufferSize);
        currentPacketSequence_ = NULL;
        return false;
    }

    packetSequenceList_.append(seq);
    currentPacketSequence_ = seq;
    return true;
}

void PcapTxThread::loopNextPacketSet(qint64 size, qint64 repeats,
        long repeatDelaySec, long repeatDelayNsec)
{
    repeatSequenceStart_ = packetSequenceList_.size();
    repeatSize_ = 0;
    packetCount_ = 0;

    if (!appendPacketSequence(size > 0 ? quint64(size) : 0))
        return;

    currentPacketSequence_->repeatCount_ = repeats;
    setDelay_ = usecFromSecNsec(repeatDelaySec, repeatDelayNsec);
    currentPacketSequence_->usecDelay_ = setDelay_;

    repeatSize_ = size;
}

bool PcapTxThread::appendToPacketList(long sec, long nsec,
        const uchar *packet, int length)
{
    bool op = true;
    pcap_pkthdr pktHdr;

    pktHdr.caplen = pktHdr.len = length;
    pktHdr.ts.tv_sec = sec;
    pktHdr.ts.tv_usec = nsec/1000;

    // loopNextPacketSet should have created a seq; it did not if the packet
    // list memory limit or the allocation did not allow it
    if (currentPacketSequence_ == NULL)
        return false;

    // If not enough space, update usecDelay and alloc a new seq
    if (!currentPacketSequence_->hasFreeSpace(2*sizeof(pcap_pkthdr)+length))
    {
        struct timeval diff;
        timersub(&pktHdr.ts, &currentPacketSequence_->lastPacket_->ts, &diff);
        currentPacketSequence_->usecDelay_ = usecFromTimeval(diff);

        // Room for the packets of the set that are still to come
        if (!appendPacketSequence(repeatSize_ > packetCount_ ?
                                  repeatSize_ - packetCount_ : 0))
            return false;
        // The wait of the set goes with its last sequence; the others keep
        // the gap to the next one
        currentPacketSequence_->usecDelay_ = setDelay_;
        // The sequences of a set repeat together. Counted here: with empty
        // frames the set never reaches repeatSize_
        if (repeatSize_ > 0)
            packetSequenceList_[repeatSequenceStart_]->repeatSize_ =
                    packetSequenceList_.size() - repeatSequenceStart_;

        // Validate that the pkt will fit inside the new currentSendQueue_
        Q_ASSERT(currentPacketSequence_->hasFreeSpace(
                    sizeof(pcap_pkthdr) + length));
    }

    if (currentPacketSequence_->appendPacket(&pktHdr, (u_char*) packet) < 0)
    {
        op = false;
    }
    else
    {
        // The copy in the queue, after its header, is the one that is sent
        sequence_.add(reinterpret_cast<uchar*>(
                    currentPacketSequence_->lastPacket_) + sizeof(pktHdr),
                length);
    }

    packetCount_++;
    packetListSize_ += repeatSize_ ?
                                currentPacketSequence_->repeatCount_ : 1;

    // Last packet of packet-set?
    if (repeatSize_ > 0 && packetCount_ == repeatSize_)
    {
        qDebug("repeatSequenceStart_=%d, repeatSize_ = %llu",
                repeatSequenceStart_, repeatSize_);

        repeatSize_ = 0;

        // End current pktSeq
        currentPacketSequence_ = NULL;
    }

    return op;
}

void PcapTxThread::setPacketListLoopMode(
        bool loop,
        quint64 secDelay,
        quint64 nsecDelay)
{
    returnToQIdx_ = loop ? 0 : -1;
    loopDelay_ = secDelay*long(1e6) + nsecDelay/1000;
}

bool PcapTxThread::setPacketListTtagMarkers(
    QList<uint> markers,
    uint repeatInterval)
{
    // XXX: Empty markers => no streams have Ttag
    firstTtagPkt_ = markers.isEmpty() ? -1 : int(markers.first());

    // Calculate delta markers
    ttagDeltaMarkers_.clear();
    for (int i = 1; i < markers.size(); i++)
        ttagDeltaMarkers_.append(markers.at(i) - markers.at(i-1));
    if (!markers.isEmpty()) {
        ttagDeltaMarkers_.append(repeatInterval - markers.last()
                                    + markers.first());
        qDebug() << "TtagRepeatInterval:" << repeatInterval;
        qDebug() << "FirstTtagPkt:" << firstTtagPkt_;
        qDebug() << "TtagMarkers:" << ttagDeltaMarkers_;
    }
    return true;
}

void PcapTxThread::setHandle(pcap_t *handle)
{
    if (usingInternalHandle_)
        pcap_close(handle_);
    handle_ = handle;
    usingInternalHandle_ = false;
    updateSendQueueUsable();
}

// Called whenever handle_ changes
void PcapTxThread::updateSendQueueUsable()
{
    sendQueueUsable_ = handle_ && sendQueueSupported(pcap_datalink(handle_));
    if (handle_ && !sendQueueUsable_)
        qDebug("%s: link type %d does not support send queues, sending "
               "packet by packet", qPrintable(objectName()),
               pcap_datalink(handle_));
}

void PcapTxThread::setStats(StatsTuple *stats, PcapTxStats *sampler)
{
    stats_ = stats;
    sampler_ = sampler;
}

StreamStats PcapTxThread::streamStats()
{
    // This function is typically called in client-specific-RPC-thread
    // context; hence different client RPC threads may call this function,
    // so use a lock. Although RPCs are protected by the portLock just
    // for this purpose, the streamStats RPC takes a Read lock, so it can
    // still happen that multiple RPC threads land up here - that's why
    // this lock is required
    QMutexLocker lock(&streamStatsLock_);

    StreamStats ss(streamStats_); // Make a copy
    streamStats_.clear();         // Reset on read semantics

    return ss; // Return copy
}

void PcapTxThread::run()
{
    //! \todo (MED) Stream Mode - continuous: define before implement

    // NOTE1: We can't use pcap_sendqueue_transmit() directly even on Win32
    // 'coz of 2 reasons - there's no way of stopping it before all packets
    // in the sendQueue are sent out and secondly, stats are available only
    // when all packets have been sent - no periodic updates
    //
    // NOTE2: Transmit on the Rx Handle so that we can receive it back
    // on the Tx Handle to do stats
    //
    // NOTE3: Update pcapExtra counters - port TxStats will be updated in the
    // 'stats callback' function so that both Rx and Tx stats are updated
    // together

    const int kSyncTransmit = 1;
    int i;
    qint64 overHead = 0; // overHead should be negative or zero
    TimeStamp endTime;

    // Per transmit state
    txPktsAttempted_ = 0;
    txFailures_ = 0;
    failedStreamStats_.clear();
    windows_.clear();

    qDebug("packetSequenceList_.size = %lld",
            qlonglong(packetSequenceList_.size()));
    if (packetSequenceList_.size() <= 0) {
        lastTxDuration_ = 0.0;
        goto _exit2;
    }

    for(i = 0; i < packetSequenceList_.size(); i++) {
        qDebug("sendQ[%d]: rptCnt = %d, rptSz = %d, usecDelay = %lld", i,
                packetSequenceList_.at(i)->repeatCount_,
                packetSequenceList_.at(i)->repeatSize_,
                qlonglong(packetSequenceList_.at(i)->usecDelay_));
        qDebug("sendQ[%d]: pkts = %ld, usecDuration = %llu, ttagL4CksumOfs = %hu", i,
                packetSequenceList_.at(i)->packets_,
                qulonglong(packetSequenceList_.at(i)->usecDuration_),
                packetSequenceList_.at(i)->ttagL4CksumOffset_);
    }

    qDebug() << "Loop:" << (returnToQIdx_ >= 0)
             << "LoopDelay:" << loopDelay_;
    qDebug() << "First Ttag: " << firstTtagPkt_
             << "Ttag Markers:" << ttagDeltaMarkers_;

    // Init Ttag related vars. The Ttag clock is txPktsAttempted_, which counts
    // from 0 for every transmit. If no packets need ttag, firstTtagPkt_ is -1,
    // so nextTtagPkt_ is set to a value that is never reached
    ttagMarkerIndex_ = 0;
    nextTtagPkt_ = firstTtagPkt_ < 0 ? (std::numeric_limits<quint64>::max)()
                                     : quint64(firstTtagPkt_);

    getTimeStamp(&startTime_);
    state_ = kRunning;
    i = 0;
    while (i < packetSequenceList_.size()) {
_restart:
        int rptSz  = packetSequenceList_.at(i)->repeatSize_;
        int rptCnt = packetSequenceList_.at(i)->repeatCount_;

        for (int j = 0; j < rptCnt; j++) {
            for (int k = 0; k < rptSz; k++) {
                int ret;
                PacketSequence *seq = packetSequenceList_.at(i+k);
#ifdef Q_OS_WIN32
                TimeStamp ovrStart, ovrEnd;

                // Use Windows-only pcap_sendqueue_transmit() if duration < 1s
                // and no stream timing is configured, no packet is numbered
                // and the link type of the device takes send queues (not
                // Npcap's loopback adapter)
                if (sendQueueUsable_ && seq->usecDuration_ <= long(1e6)
                        && firstTtagPkt_ < 0 && sequence_.isEmpty()) {
                    getTimeStamp(&ovrStart);
                    windows_.mark(udiffTimeStamp(&startTime_, &ovrStart),
                                  txPktsAttempted_ - txFailures_);
                    // Returns the number of bytes of the send queue buffer
                    // actually sent; less than queue->len means an error
                    // (Npcap SDK docs npcap-api.html, example sendcap.c)
                    u_int sent = pcap_sendqueue_transmit(handle_,
                            seq->sendQueue_, kSyncTransmit);
                    txPktsAttempted_ += seq->packets_;
                    stats_->attempts += seq->packets_;
                    ret = 0;
                    getTimeStamp(&ovrEnd);

                    // Count only the packets sent entirely; the queue's
                    // duration counts whatever was sent
                    const char *buffer = seq->sendQueue_->buffer;
                    quint64 len = seq->sendQueue_->len;
                    SendQueueResult r = sendQueueResult<struct pcap_pkthdr>(
                            buffer, len, sent,
                            quint64(seq->packets_), quint64(seq->bytes_),
                            qint64(seq->usecDuration_),
                            udiffTimeStamp(&ovrStart, &ovrEnd));
                    const TxCount &n = r.sent;
                    stats_->pkts += n.pkts;
                    stats_->bytes += n.bytes;
                    overHead += r.overheadUsec;

                    if (r.failures == 0) {
                        Q_ASSERT(overHead <= 0);
                    } else {
                        quint64 prevFailures = txFailures_;
                        txFailures_ += r.failures;
                        stats_->failures += r.failures;
                        if (txFailureWarnNow(prevFailures, txFailures_))
                            qWarning("%s: send queue partly sent (%u of %u "
                                    "bytes), %llu failure(s) so far: %s",
                                    __FUNCTION__, sent, seq->sendQueue_->len,
                                    qulonglong(txFailures_),
                                    pcap_geterr(handle_));

                        // The packets not sent do not count for their streams
                        if (trackStreamStats_) {
                            const char *bufEnd = buffer + len;
                            const char *rec = buffer + n.bufferBytes;
                            while ((quint64)(bufEnd - rec)
                                        >= sizeof(struct pcap_pkthdr)) {
                                struct pcap_pkthdr hdr;
                                memcpy(&hdr, rec, sizeof(hdr));
                                const uchar *pkt = (const uchar*) rec
                                                        + sizeof(hdr);
                                if (hdr.caplen > (quint64)(bufEnd - rec)
                                                    - sizeof(hdr))
                                    break;

                                uint guid;
                                if (SignProtocol::packetGuid(pkt, hdr.caplen,
                                                             &guid)) {
                                    failedStreamStats_[guid].tx_pkts++;
                                    failedStreamStats_[guid].tx_bytes +=
                                                                hdr.caplen;
                                }
                                rec = (const char*) pkt + hdr.caplen;
                            }
                        }
                    }
                    if (stop_)
                        ret = -2;
                } else {
                    ret = sendQueueTransmit(handle_, seq,
                            overHead, kSyncTransmit);
                }
#else
                ret = sendQueueTransmit(handle_, seq,
                            overHead, kSyncTransmit);
#endif

                if (ret >= 0) {
                    qint64 usecs = seq->usecDelay_ + overHead;
                    if (usecs > 0) {
                        udelayChunked(udelayFn_, usecs, stop_);
                        overHead = 0;
                    } else
                        overHead = usecs;
                    // In the gap, nothing else is sent. Also with no gap: a set
                    // may have no packet either, and be repeated for ever
                    if (stop_) {
                        stop_ = false;
                        goto _exit;
                    }
                } else {
                    qDebug("error %d in sendQueueTransmit()", ret);
                    qDebug("overHead = %lld", overHead);
                    stop_ = false;
                    goto _exit;
                }
            } // rptSz
        } // rptCnt

        // Move to the next Packet Set
        i += rptSz;
    }

    if (returnToQIdx_ >= 0) {
        qint64 usecs = qint64(loopDelay_) + overHead;

        if (usecs > 0) {
            udelayChunked(udelayFn_, usecs, stop_);
            if (stop_) {
                stop_ = false;
                goto _exit;
            }
            overHead = 0;
        } else
            overHead = usecs;

        i = returnToQIdx_;
        goto _restart;
    }

_exit:
    getTimeStamp(&endTime);
    lastTxDuration_ = udiffTimeStamp(&startTime_, &endTime)/1e6;

_exit2:
    if (txFailures_ > 0)
        qWarning("%s: %llu of %llu packets could not be sent",
                __FUNCTION__, qulonglong(txFailures_),
                qulonglong(txPktsAttempted_));

    qDebug("Tx duration = %fs", lastTxDuration_);
    //Q_ASSERT(lastTxDuration_ >= 0);

    if (trackStreamStats_)
        updateTxStreamStats();

    // The counters of the port are final before it stops transmitting
    if (sampler_)
        sampler_->sample();

    state_ = kFinished;
}

void PcapTxThread::start()
{
    // FIXME: return error
    if (state_ == kRunning) {
        qWarning("Transmit start requested but is already running!");
        return;
    }

    // run() sets kFinished before it ends; QThread::start() does nothing on a
    // thread that has not ended, and state_ would stay kNotStarted for ever
    wait();
    stop_ = false; // still set after a stop() in the gap of the last packet
    sequence_.startJob(); // the TX thread uses the counters
    state_ = kNotStarted;
    QThread::start();

    while (state_ == kNotStarted)
        QThread::msleep(10);
}

void PcapTxThread::stop()
{
    if (state_ == kRunning) {
        stop_ = true;
        while (state_ == kRunning)
            QThread::msleep(10);
    }
    else {
        // FIXME: return error
        qWarning("Transmit stop requested but is not running!");
        return;
    }
}

bool PcapTxThread::requestStop()
{
    if (state_ != kRunning)
        return false;
    stop_ = true;
    return true;
}

bool PcapTxThread::isRunning()
{
    return (state_ == kRunning);
}

double PcapTxThread::lastTxDuration()
{
    return lastTxDuration_;
}

int PcapTxThread::sendQueueTransmit(pcap_t *p, PacketSequence *seq,
        qint64 &overHead, int sync)
{
    TimeStamp ovrStart, ovrEnd;
    struct timeval ts;
    pcap_send_queue *queue = seq->sendQueue_;
    SequenceCounters *sequence = sequence_.isEmpty() ? nullptr : &sequence_;
    struct pcap_pkthdr *hdr = (struct pcap_pkthdr*) queue->buffer;
    char *end = queue->buffer + queue->len;

    ts = hdr->ts;
    getTimeStamp(&ovrStart);
    while((char*) hdr < end) {
        uchar *pkt = (uchar*)hdr + sizeof(*hdr);
        int pktLen = hdr->caplen;
        bool ttagPkt = false;
        quint8 ttagId = 0; // id written into this packet; see sendTxPacket()
#if 0
        quint16 origCksum = 0;
#endif

        // Time for a T-Tag packet?
        // XXX: The clock is the number of packets tried, not the number
        // sent, so a failed send does not move the T-Tag to another packet
        if (txPktsAttempted_ == nextTtagPkt_) {
            // None without a signature, or if the last one of its GUID is too
            // recent; the marker is used up either way
            uint guid;
            if (SignProtocol::packetGuid(pkt, pktLen, &guid)) {
                if (const auto id = ttagIds_.next(guid,
                            QDeadlineTimer::current().deadline())) {
                    ttagPkt = true;
                    ttagId = *id;
                }
            }
            // The T-Tag is written into the packet by sendTxPacket() just
            // for the send

#if 0
            // Recalc L4 checksum; use incremental checksum as per RFC 1624
            // HC' = ~(~HC + ~m + m')
            if (seq->ttagL4CksumOffset_) {
                quint16 *cksum = reinterpret_cast<quint16*>(
                                        pkt + seq->ttagL4CksumOffset_);
                origCksum = qFromBigEndian<quint16>(*cksum);
                // XXX: SignProtocol trailer
                //      ... | <guid> | 0x61 |     0x00 | 0x22 | 0x1d10c0da
                //      ... | <guid> | 0x61 | <TtagId> | 0x23 | 0x1d10c0da
                // For odd pkt Length, Ttag spans across 2 half-words
                // XXX: Hardcoded values instead of sign protocol constants
                // used below for readability
                quint32 newCksum = pktLen & 1 ?
                    quint16(~origCksum) + quint16(~0x221d) + 0x231d
                                        + quint16(~0x6100) + (0x6100 | ttagId) :
                    quint16(~origCksum) + quint16(~0x0022) + (ttagId << 8 | 0x23);
                while (newCksum > 0xffff)
                    newCksum = (newCksum & 0xffff) + (newCksum >> 16);
                // XXX: For IPv4/UDP, if ~newcksum is 0x0000 we are supposed to
                // set the checksum as 0xffff since 0x0000 indicates no cksum
                // is present - we choose not to do this to avoid extra cost
                *cksum = qToBigEndian(quint16(~newCksum));
            }
#endif
            nextTtagPkt_ += ttagDeltaMarkers_.at(ttagMarkerIndex_);
            ttagMarkerIndex_++;
            if (ttagMarkerIndex_ >= ttagDeltaMarkers_.size())
                ttagMarkerIndex_ = 0;
        }

        if (sync) {
            qint64 usec = udiffTimeval(ts, hdr->ts);

            getTimeStamp(&ovrEnd);
            overHead -= udiffTimeStamp(&ovrStart, &ovrEnd);
            Q_ASSERT(overHead <= 0);
            usec += overHead;
            if (usec > 0) {
                udelayChunked(udelayFn_, usec, stop_);
                if (stop_)
                    return -2;
                overHead = 0;
            } else
                overHead = usec;

            ts = hdr->ts;
            getTimeStamp(&ovrStart);
            windows_.mark(udiffTimeStamp(&startTime_, &ovrStart),
                          txPktsAttempted_ - txFailures_);
        }

        Q_ASSERT(pktLen > 0);

        // Writes the T-Tag and the sequence number (if any), sends and always
        // restores the packet
        bool sent = sendTxPacket([p](const uchar *data, int len) {
                        return pcap_sendpacket(p, data, len);
                    }, pkt, pktLen, ttagPkt, ttagId, sequence);
        txPktsAttempted_++;
        stats_->attempts++;

        if (sent) {
            stats_->pkts++;
            stats_->bytes += pktLen;
        } else {
            // Not counted as sent; transmit goes on (e.g. ENOBUFS on Linux
            // is transient)
            txFailures_++;
            stats_->failures++;
            if (txFailureWarnNow(txFailures_ - 1, txFailures_))
                qWarning("%s: send failed, %llu failure(s) so far: %s",
                        __FUNCTION__, qulonglong(txFailures_),
                        pcap_geterr(p));
            if (trackStreamStats_) {
                uint guid;
                if (SignProtocol::packetGuid(pkt, pktLen, &guid)) {
                    failedStreamStats_[guid].tx_pkts++;
                    failedStreamStats_[guid].tx_bytes += pktLen;
                }
            }
        }

        // Revert T-Tag packet changes
        if (ttagPkt) {
            // The T-Tag bytes themselves were restored by sendTxPacket()
#if 0
            if (seq->ttagL4CksumOffset_) {
                quint16 *cksum = reinterpret_cast<quint16*>(
                                         pkt + seq->ttagL4CksumOffset_);
                *cksum = qToBigEndian(origCksum);
            }
#endif
        }

        // Step to the next packet in the buffer
        hdr = (struct pcap_pkthdr*) (pkt + pktLen);
        pkt = (uchar*) ((uchar*)hdr + sizeof(*hdr)); // FIXME: superfluous?

        if (stop_) {
            return -2;
        }
    }
    return 0;
}

void PcapTxThread::updateTxStreamStats()
{
    QMutexLocker lock(&streamStatsLock_);

    // If no packets in list, nothing to be done
    if (!packetListSize_)
        return;

    // Get number of tx packets tried during last transmit, which is the
    // position reached in the packet list; the ones that failed are
    // subtracted at _done
    quint64 pkts = txPktsAttempted_;

    // Calculate -
    //   number of complete repeats of packetList_
    //      => each PacketSet in the packetList is repeated these many times
    //   number of pkts sent in last partial repeat of packetList_
    //      - This encompasses 0 or more potentially partial PacketSets
    // XXX: Note for the above, we consider a PacketSet to include its
    // own repeats within itself
    int c = pkts/packetListSize_;
    int d = pkts%packetListSize_;

    qDebug("%s:", __FUNCTION__);
    qDebug("txPkts = %llu", pkts);
    qDebug("packetListSize_ = %llu", packetListSize_);
    qDebug("c = %d, d = %d\n", c, d);

    int i;

    if (!c)
        goto _last_repeat;

    i = 0;
    while (i < packetSequenceList_.size()) {
        PacketSequence *seq = packetSequenceList_.at(i);
        int rptSz = seq->repeatSize_;
        int rptCnt = seq->repeatCount_;

        for (int k = 0; k < rptSz; k++) {
            seq = packetSequenceList_.at(i+k);
            StreamStatsIterator iter(seq->streamStatsMeta_);
            while (iter.hasNext()) {
                iter.next();
                uint guid = iter.key();
                StreamStatsTuple ssm = iter.value();
                streamStats_[guid].tx_pkts += c * rptCnt * ssm.tx_pkts;
                streamStats_[guid].tx_bytes += c * rptCnt * ssm.tx_bytes;
            }
        }
        // Move to the next Packet Set
        i += rptSz;
    }

_last_repeat:
    if (!d)
        goto _done;

    i = 0;
    while (i < packetSequenceList_.size()) {
        PacketSequence *seq = packetSequenceList_.at(i);
        int rptSz = seq->repeatSize_;
        int rptCnt = seq->repeatCount_;

        for (int j = 0; j < rptCnt; j++) {
            for (int k = 0; k < rptSz; k++) {
                seq = packetSequenceList_.at(i+k);
                Q_ASSERT(seq->packets_);
                if (d >= seq->packets_) {
                    // All packets of this seq were sent
                    StreamStatsIterator iter(seq->streamStatsMeta_);
                    while (iter.hasNext()) {
                        iter.next();
                        uint guid = iter.key();
                        StreamStatsTuple ssm = iter.value();
                        streamStats_[guid].tx_pkts += ssm.tx_pkts;
                        streamStats_[guid].tx_bytes += ssm.tx_bytes;
                    }
                    d -= seq->packets_;
                }
                else { // (d < seq->packets_)
                    // not all packets of this seq were sent, so we need to
                    // traverse this seq upto 'd' pkts, parse guid from the
                    // packet and update streamStats
                    struct pcap_pkthdr *hdr =
                        (struct pcap_pkthdr*) seq->sendQueue_->buffer;
                    char *end = seq->sendQueue_->buffer + seq->sendQueue_->len;

                    while(d && ((char*) hdr < end)) {
                        uchar *pkt = (uchar*)hdr + sizeof(*hdr);
                        uint guid;

                        if (SignProtocol::packetGuid(pkt, hdr->caplen, &guid)) {
                            streamStats_[guid].tx_pkts++;
                            streamStats_[guid].tx_bytes += hdr->caplen;
                        }

                        // Step to the next packet in the buffer
                        hdr = (struct pcap_pkthdr*) (pkt + hdr->caplen);
                        d--;
                    }
                    Q_ASSERT(d == 0);
                    goto _done;
                }
            }
        }
        // Move to the next Packet Set
        i += rptSz;
    }

_done:
    // Packets whose send failed are not counted as sent
    subtractFailedStreamStats(streamStats_, failedStreamStats_);
    failedStreamStats_.clear();
}

void PcapTxThread::udelay(unsigned long usec)
{
#if defined(Q_OS_WIN32)
    LARGE_INTEGER tgtTicks;
    LARGE_INTEGER curTicks;

    QueryPerformanceCounter(&curTicks);
    tgtTicks.QuadPart = curTicks.QuadPart + (usec*gTicksFreq)/1000000;

    while (curTicks.QuadPart < tgtTicks.QuadPart)
        QueryPerformanceCounter(&curTicks);
#elif defined(Q_OS_LINUX)
    TimeStamp start, now;

    getTimeStamp(&start);
    do {
        getTimeStamp(&now);
    } while (udiffTimeStamp(&start, &now) < qint64(usec));
#else
    QThread::usleep(usec);
#endif
}
