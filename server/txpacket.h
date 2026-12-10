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

// Helpers of the TX loop (PcapTxThread): send one packet with its T-Tag, warn
// about send failures at a limited rate and count the packets of a partly sent
// send queue. Only inline functions and templates, no pcap, so that they can
// be unit tested without a network adapter.

#include "sign.h"
#include "streamstats.h"

#include <QtGlobal>

#include <algorithm>
#include <cstring>

// The T-Tag is the TTag TLV of the Sign protocol trailer; its place is counted
// from the end of the packet (see common/sign.h):
//   ... | TtagId | 0x23 | magic(4)
//        len-6     len-5   len-4 ...
constexpr int kTtagTypeLenOffset = 5; // TypeLen byte: 0x22 placeholder, 0x23 actual
constexpr int kTtagValueOffset = 6;   // TtagId byte
constexpr int kMinTtagPktLen = 6;     // shortest packet that can hold a T-Tag

// Writes the T-Tag (if 'ttag') into the packet, calls send(pkt, pktLen) and
// puts back the original bytes of the packet, whatever send did. Returns true
// only if send returned 0 (as pcap_sendpacket does on success). A packet too
// short for a T-Tag is neither touched nor sent.
template <class SendFn>
bool sendTxPacket(SendFn &&send, uchar *pkt, int pktLen, bool ttag,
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
