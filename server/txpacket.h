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

#ifndef _TX_PACKET_H
#define _TX_PACKET_H

// Helpers of the TX loop (PcapTxThread): send one packet with its T-Tag and
// sequence number, warn about send failures at a limited rate and count the
// packets of a partly sent send queue. Only inline functions and templates, no
// pcap, so that they can be unit tested without a network adapter.

#include "packet.h"
#include "sign.h"
#include "streamstats.h"

#include <QHash>
#include <QList>
#include <QMutex>
#include <QRandomGenerator>
#include <QtEndian>
#include <QtGlobal>

#include <algorithm>
#include <cstring>
#include <optional>

struct TxWindowStats
{
    quint32 count = 0;
    double minPps = 0, maxPps = 0;
};

// The rate of a transmit in windows of 1 s or a little more. Each one begins
// and ends just before a send: a send queue is counted whole, when it ends, so
// a window that closed at any other time would be off by up to a queue
class TxWindows
{
public:
    void clear()
    {
        QMutexLocker lock(&mutex_);
        stats_ = {};
        startUsec_ = -1;
    }

    // Just before a send, by the thread that sends: usec since the transmit
    // began, and the packets sent before it. The first call opens the first
    // window
    void mark(qint64 usec, quint64 sent)
    {
        if (startUsec_ >= 0) {
            const qint64 span = usec - startUsec_;
            if (span < 1000000)
                return;
            const double pps = double(sent - startSent_) * 1e6 / double(span);
            QMutexLocker lock(&mutex_);
            stats_.minPps = stats_.count ? qMin(stats_.minPps, pps) : pps;
            stats_.maxPps = qMax(stats_.maxPps, pps);
            stats_.count++;
        }
        startUsec_ = usec;
        startSent_ = sent;
    }

    // From any thread
    TxWindowStats stats() const
    {
        QMutexLocker lock(&mutex_);
        return stats_;
    }

private:
    mutable QMutex mutex_;
    TxWindowStats stats_;
    qint64 startUsec_ = -1; // of the open window, as startSent_
    quint64 startSent_ = 0;
};

// The T-Tag is the TTag TLV of the Sign protocol trailer; its place is counted
// from the end of the packet (see common/sign.h):
//   ... | TtagId | 0x23 | magic(4)
//        len-6     len-5   len-4 ...
constexpr int kTtagTypeLenOffset = 5; // TypeLen byte: 0x22 placeholder, 0x23 actual
constexpr int kTtagValueOffset = 6;   // TtagId byte
constexpr int kMinTtagPktLen = 6;     // shortest packet that can hold a T-Tag

// The sequence TLV of a stream with sequence_numbers, before the Tx port one
// (see common/sign.h):
//   | End | job | sequence | 0x86 | Tx port | GUID | T-Tag | magic(4)
//   len-18  len-17   -16      len-13          len-10
constexpr int kSequenceTrailerSize = 18;   // the whole trailer
constexpr int kSequenceValueOffset = 17;   // job (1 byte) and sequence (3)
constexpr int kSequenceTypeLenOffset = 13; // 0x86 in the list, 0x85 as sent
constexpr int kSequenceGuidOffset = 10;    // the 3 bytes of the GUID

// The T-Tag ids, one series for each GUID. Never cleared: an id that went back
// to 0 would pair a packet still in flight with one of the next transmit.
// shortcut: it keeps 24 bytes of every GUID marked since drone started; drop
// those older than 32 s if that ever counts
class TtagIds
{
public:
    // The id of the mark of a packet of 'guid'; none if its last one is too
    // recent
    std::optional<quint8> next(uint guid, qint64 nowMs)
    {
        auto last = last_.find(guid);
        if (last == last_.end()) {
            last_.insert(guid, {nowMs, 0});
            return 0;
        }
        if (nowMs - last->ms < kSpacingMs)
            return std::nullopt;
        last->ms = nowMs;
        return ++last->id;
    }

private:
    // No id repeats in 256 of these, 32 s: longer than drone keeps a sent mark
    static constexpr qint64 kSpacingMs = 125;

    struct Last
    {
        qint64 ms;
        quint8 id;
    };
    QHash<uint, Last> last_;
};

// The sequence counters of a packet list, one per GUID: streams that share a
// GUID share its sequence, because the receiver tells them apart by nothing
// else. While a packet is in the list its slot for the sequence holds the
// index of its entry here
class SequenceCounters
{
public:
    // A new list
    void clear()
    {
        entries_.clear();
        counters_.clear();
        entryOfKey_.clear();
        counterOfGuid_.clear();
    }

    // 'pkt' is in the list: its slot gets its index. Other packets are left
    // alone
    void add(uchar *pkt, int pktLen)
    {
        if (!isMarked(pkt, pktLen))
            return;

        const uchar *g = pkt + pktLen - kSequenceGuidOffset;
        const quint32 guid = quint32(g[0]) << 16 | quint32(g[1]) << 8 | g[2];
        quint8 protocol = 0;
        int cksum = Packet::l4ChecksumOffset(pkt, pktLen, &protocol);
        // Only a checksum that ends before the signature
        if (cksum + 2 > pktLen - kSequenceTrailerSize)
            cksum = 0;
        const bool udp = cksum && protocol == Packet::kIpProtoUdp;

        const quint64 key = quint64(guid) << 32 | quint64(cksum) << 1
            | quint64(udp);
        auto entry = entryOfKey_.constFind(key);
        if (entry == entryOfKey_.constEnd()) {
            auto counter = counterOfGuid_.constFind(guid);
            if (counter == counterOfGuid_.constEnd()) {
                counter = counterOfGuid_.insert(guid,
                                                quint32(counters_.size()));
                counters_.append(0);
            }
            entries_.append({*counter, quint16(cksum), udp});
            entry = entryOfKey_.insert(key, quint32(entries_.size() - 1));
        }
        const quint32 index = *entry;
        std::memcpy(pkt + pktLen - kSequenceValueOffset, &index,
                    sizeof(index));
    }

    // No packet to number
    bool isEmpty() const { return entries_.isEmpty(); }

    // A new transmission: from 0, with the next job
    void startJob()
    {
        job_++;
        counters_.fill(0);
    }

    // Sends the packet, numbered and with its checksum corrected if add() took
    // it, and puts its bytes back. The number is used up only if the send is
    // done: a local failure is not a gap on the wire
    template <class SendFn>
    bool sendNumbered(SendFn &&send, uchar *pkt, int pktLen)
    {
        if (!isMarked(pkt, pktLen))
            return send(pkt, pktLen) == 0;

        uchar *value = pkt + pktLen - kSequenceValueOffset;
        quint32 index;
        std::memcpy(&index, value, sizeof(index));
        if (index >= quint32(entries_.size()))
            return send(pkt, pktLen) == 0;
        const Entry &entry = entries_.at(index);

        // Put back the original bytes when leaving, also if send throws
        struct Restore
        {
            uchar *value;
            uchar *cksum; // null: none
            uchar origValue[5]; // with the TypeLen byte
            uchar origCksum[2];
            ~Restore()
            {
                std::memcpy(value, origValue, sizeof(origValue));
                if (cksum)
                    std::memcpy(cksum, origCksum, sizeof(origCksum));
            }
        } restore = { value, entry.cksum ? pkt + entry.cksum : nullptr,
                      {}, {} };
        std::memcpy(restore.origValue, value, sizeof(restore.origValue));
        if (restore.cksum)
            std::memcpy(restore.origCksum, restore.cksum,
                        sizeof(restore.origCksum));

        quint32 &counter = counters_[entry.counter];
        qToBigEndian(quint32(job_) << 24 | (counter & 0xFFFFFF), value);
        pkt[pktLen - kSequenceTypeLenOffset] = SignProtocol::kTypeLenSequence;
        if (entry.cksum)
            fixChecksum(pkt, pktLen, entry);

        const bool sent = send(pkt, pktLen) == 0;
        if (sent)
            counter++;
        return sent;
    }

    // The trailer StreamBase writes for a stream with sequence numbers
    static bool isMarked(const uchar *pkt, int pktLen)
    {
        return pktLen >= kSequenceTrailerSize
            && pkt[pktLen - kSequenceTrailerSize] == SignProtocol::kTypeLenEnd
            && pkt[pktLen - kSequenceTypeLenOffset]
                    == SignProtocol::kTypeLenSequencePlaceholder
            && pkt[pktLen - kSequenceGuidOffset + 3]
                    == SignProtocol::kTypeLenGuid
            && qFromBigEndian<quint32>(pkt + pktLen - 4)
                    == SignProtocol::magic();
    }

private:
    struct Entry
    {
        quint32 counter; // in counters_
        quint16 cksum;   // offset of the L4 checksum, 0: none to correct
        bool udp;
    };

    // RFC 1624: HC' = ~(~HC + ~m + m'), over the bytes of the trailer that may
    // differ from those StreamBase summed: the 0x86 mark, a slot of zeros and
    // an empty T-Tag
    static void fixChecksum(uchar *pkt, int pktLen, const Entry &entry)
    {
        const quint16 old = qFromBigEndian<quint16>(pkt + entry.cksum);
        if (entry.udp && old == 0) // no checksum
            return;

        quint32 sum = quint16(~old);
        // A byte is the high or the low half of a word of the sum by its
        // distance to the checksum, which starts one
        const auto change = [&](int fromEnd, int was) {
            const int at = pktLen - fromEnd;
            const int shift = (at - entry.cksum) & 1 ? 0 : 8;
            sum += quint16(~(was << shift)) + (quint32(pkt[at]) << shift);
        };
        for (int i = kSequenceValueOffset; i > kSequenceTypeLenOffset; i--)
            change(i, 0);
        change(kSequenceTypeLenOffset,
               SignProtocol::kTypeLenSequencePlaceholder);
        change(kTtagValueOffset, 0);
        change(kTtagTypeLenOffset, SignProtocol::kTypeLenTtagPlaceholder);
        while (sum >> 16)
            sum = (sum & 0xFFFF) + (sum >> 16);

        quint16 cksum = quint16(~sum);
        if (entry.udp && cksum == 0) // 0 would say there is none
            cksum = 0xFFFF;
        qToBigEndian(cksum, pkt + entry.cksum);
    }

    QList<Entry> entries_;
    QList<quint32> counters_; // packets sent, one per GUID
    QHash<quint64, quint32> entryOfKey_; // GUID, checksum offset and UDP
    QHash<quint32, quint32> counterOfGuid_;
    // Random at first: a restarted drone does not repeat its last job
    quint8 job_ = quint8(QRandomGenerator::global()->generate());
};

// The first byte of a frame that sending it may rewrite, pktLen if none (the L4
// checksum also corrected is behind the IP header). Whoever adds another write
// to a frame as it is sent has to update this: checkTarget() relies on it
inline int firstByteRewritten(const uchar *pkt, int pktLen)
{
    if (SequenceCounters::isMarked(pkt, pktLen))
        return pktLen - kSequenceValueOffset;
    uint guid;
    if (SignProtocol::packetGuid(pkt, pktLen, &guid)) // gets a T-Tag
        return pktLen - kTtagValueOffset;
    return pktLen;
}

// The T-Tag part of sendTxPacket()
template <class SendFn>
bool sendTtagPacket(SendFn &&send, uchar *pkt, int pktLen, bool ttag,
        quint8 ttagId)
{
    if (!ttag)
        return send(pkt, pktLen) == 0;

    if (pktLen < kMinTtagPktLen)
        return false;

    // Put back the original bytes when leaving, also if send throws
    struct Restore
    {
        uchar *typeLen;
        uchar *value;
        uchar origTypeLen;
        uchar origValue;
        ~Restore()
        {
            *typeLen = origTypeLen;
            *value = origValue;
        }
    } restore = { pkt + pktLen - kTtagTypeLenOffset,
                  pkt + pktLen - kTtagValueOffset,
                  pkt[pktLen - kTtagTypeLenOffset],
                  pkt[pktLen - kTtagValueOffset] };

    // XXX: write 2xBytes instead of 1xHalf-word to avoid potential alignment
    // problem
    pkt[pktLen - kTtagTypeLenOffset] = SignProtocol::kTypeLenTtag;
    pkt[pktLen - kTtagValueOffset] = ttagId;

    return send(pkt, pktLen) == 0;
}

// Writes the T-Tag (if 'ttag') into the packet, calls send(pkt, pktLen) and
// puts back the original bytes of the packet, whatever send did. Returns true
// only if send returned 0 (as pcap_sendpacket does on success). A packet too
// short for a T-Tag is neither touched nor sent. With 'sequence', a packet of
// its list is also numbered for the send (SequenceCounters).
template <class SendFn>
bool sendTxPacket(SendFn &&send, uchar *pkt, int pktLen, bool ttag,
        quint8 ttagId, SequenceCounters *sequence = nullptr)
{
    if (!sequence)
        return sendTtagPacket(send, pkt, pktLen, ttag, ttagId);

    // Numbered inside the send, so that the T-Tag is already in and the
    // checksum covers both
    return sendTtagPacket([&](uchar *p, int l) {
        return sequence->sendNumbered(send, p, l) ? 0 : -1;
    }, pkt, pktLen, ttag, ttagId);
}

// A failure warning is logged for the 1st failure and then once every
// kTxFailureWarnInterval failures: failures 1, 10001, 20001 ...
constexpr quint64 kTxFailureWarnInterval = 10000;

// True if one of the failures numbered prevFailures+1 .. failures is to be
// warned about; for a single new failure, txFailureWarnNow(n - 1, n)
inline bool txFailureWarnNow(quint64 prevFailures, quint64 failures)
{
    if (failures <= prevFailures)
        return false;
    return prevFailures == 0
        || (failures - 1) / kTxFailureWarnInterval
                > (prevFailures - 1) / kTxFailureWarnInterval;
}

// Subtracts, per GUID, the packets and bytes in 'failed' from the tx stats in
// 'streamStats', never below 0. A GUID not in 'streamStats' is skipped (not
// created); rx stats are not touched.
inline void subtractFailedStreamStats(StreamStats &streamStats,
        const StreamStats &failed)
{
    StreamStatsIterator it(failed);
    while (it.hasNext()) {
        it.next();
        StreamStats::iterator ss = streamStats.find(it.key());
        if (ss == streamStats.end())
            continue;
        const StreamStatsTuple &f = it.value();
        ss->tx_pkts = ss->tx_pkts > f.tx_pkts ? ss->tx_pkts - f.tx_pkts : 0;
        ss->tx_bytes = ss->tx_bytes > f.tx_bytes ? ss->tx_bytes - f.tx_bytes : 0;
    }
}

struct TxCount
{
    quint64 pkts = 0;        // number of packets counted
    quint64 bytes = 0;       // sum of the caplen of those packets
    quint64 bufferBytes = 0; // offset in the buffer right after the last one
};

// Counts the packets of a send queue buffer (records of Hdr followed by
// Hdr::caplen bytes of data) that lie entirely within the first 'sentLen'
// bytes. Never reads beyond 'bufferLen'; stops at a record whose header or
// data do not fit.
template <class Hdr>
TxCount txPacketsWithin(const char *buffer, quint64 bufferLen, quint64 sentLen)
{
    TxCount n;
    const quint64 limit = (std::min)(sentLen, bufferLen);

    while (bufferLen - n.bufferBytes >= sizeof(Hdr)) {
        Hdr hdr;
        // memcpy: records are not aligned to Hdr
        std::memcpy(&hdr, buffer + n.bufferBytes, sizeof(Hdr));

        const quint64 recLen = sizeof(Hdr) + quint64(hdr.caplen);
        if (recLen > bufferLen - n.bufferBytes) // record cut by the buffer end
            break;
        if (recLen > limit - n.bufferBytes)     // not entirely sent
            break;

        n.pkts++;
        n.bytes += hdr.caplen;
        n.bufferBytes += recLen;
    }
    return n;
}

struct SendQueueResult
{
    TxCount sent;            // packets sent entirely
    quint64 failures = 0;    // packets of the queue not sent entirely
    qint64 overheadUsec = 0; // usecDuration - usecElapsed, whatever was sent
};

// Result of one send of a whole send queue: 'sentLen' is what the transmit
// call returned, 'packets' and 'bytes' the totals of the queue, 'usecDuration'
// the time the queue takes at the configured rate and 'usecElapsed' what the
// call took. The queue's duration counts also after a failure: the long path
// (sendQueueTransmit) uses up the time slot of each packet whether it was
// sent or not, and without this the next queue would go out at once and the
// attempts would exceed the configured rate.
template <class Hdr>
SendQueueResult sendQueueResult(const char *buffer, quint64 len,
        quint64 sentLen, quint64 packets, quint64 bytes, qint64 usecDuration,
        qint64 usecElapsed)
{
    SendQueueResult r;
    if (sentLen >= len) {
        r.sent.pkts = packets;
        r.sent.bytes = bytes;
        r.sent.bufferBytes = len;
    } else {
        r.sent = txPacketsWithin<Hdr>(buffer, len, sentLen);
        r.failures = packets - (std::min)(r.sent.pkts, packets);
    }
    r.overheadUsec = usecDuration - usecElapsed;
    return r;
}

#endif
