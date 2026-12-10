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

#ifndef _EMUL_PARSE_H
#define _EMUL_PARSE_H

#include <QtGlobal>
#include <QtEndian>

#include "netdefs.h"

// Bounded parsers of the frames the device emulation receives from the
// network. Each takes the length of the data it may read ('len') and never
// reads at or beyond it; a negative length is always rejected.

// Same as Device::kMaxVlan (checked in emuldevice.cpp)
constexpr int kMaxEmulVlanTags = 4;

struct EthVlanTags {
    int count = 0;
    quint16 vlan[kMaxEmulVlanTags] = {};
    int ethTypeOffset = 0; // offset of the EtherType that follows the tags
    quint16 ethType = 0;
};

// 'frame' starts at the destination MAC; the tags start at offset 12.
// Fails if a tag or the final EtherType does not fit in 'frameLen' or if
// there are more than kMaxEmulVlanTags tags.
template <class IsTpid>
bool parseEthVlanTags(const uchar *frame, int frameLen, IsTpid isTpid,
                      EthVlanTags *tags)
{
    int offset = 12;
    EthVlanTags t;

    if (frameLen < 0)
        return false;

    for (;;) {
        if (offset + 2 > frameLen)
            return false;

        const quint16 type = qFromBigEndian<quint16>(frame + offset);
        if (!isTpid(type)) {
            t.ethTypeOffset = offset;
            t.ethType = type;
            break;
        }

        // TPID is followed by TCI (the VLAN)
        if ((t.count >= kMaxEmulVlanTags) || (offset + 4 > frameLen))
            return false;
        t.vlan[t.count++] = qFromBigEndian<quint16>(frame + offset + 2);
        offset += 4;
    }

    *tags = t;
    return true;
}

constexpr int kArpIp4Len = 28;

struct ArpIp4 {
    quint16 opCode = 0;
    quint64 srcMac = 0;
    quint32 srcIp = 0;
    quint64 tgtMac = 0;
    quint32 tgtIp = 0;
};

// ARP for Ethernet and IPv4 only; any bytes after the first 28 (e.g. frame
// padding) are ignored
inline bool parseArpIp4(const uchar *arp, int len, ArpIp4 *out)
{
    if (len < kArpIp4Len)
        return false;

    if (qFromBigEndian<quint16>(arp) != 1) // htype: Ethernet
        return false;
    if (qFromBigEndian<quint16>(arp + 2) != kEthTypeIp4) // ptype
        return false;
    if (arp[4] != 6) // hlen
        return false;
    if (arp[5] != 4) // plen
        return false;

    out->opCode = qFromBigEndian<quint16>(arp + 6);
    out->srcMac = (quint64(qFromBigEndian<quint32>(arp + 8)) << 16)
                    | qFromBigEndian<quint16>(arp + 12);
    out->srcIp = qFromBigEndian<quint32>(arp + 14);
    out->tgtMac = (quint64(qFromBigEndian<quint32>(arp + 18)) << 16)
                    | qFromBigEndian<quint16>(arp + 22);
    out->tgtIp = qFromBigEndian<quint32>(arp + 24);
    return true;
}

constexpr int kIcmpHdrLen = 4;     // type, code, checksum (v4 and v6)
constexpr int kIcmpEchoHdrLen = 8; // + identifier, sequence number

// If 'icmp' is an echo request (type 'requestType'), turns it into an echo
// reply (type 'replyType') in place and updates the checksum
// incrementally; returns false and leaves the buffer as is otherwise.
// For ICMPv4 (8 -> 0) and ICMPv6 (128 -> 129).
inline bool icmpEchoToReply(uchar *icmp, int len, quint8 requestType,
                            quint8 replyType)
{
    quint32 sum;

    if ((len < kIcmpEchoHdrLen) || (icmp[0] != requestType))
        return false;

    icmp[0] = replyType;

    // Incremental checksum update (RFC 1624 [Eqn.3])
    // HC' = ~(~HC + ~m + m')
    sum =  quint16(~qFromBigEndian<quint16>(icmp + 2)); // old cksum
    sum += quint16(~quint16(requestType << 8 | icmp[1])); // old value
    sum += quint16(replyType << 8 | icmp[1]); // new value
    while (sum >> 16)
        sum = (sum & 0xFFFF) + (sum >> 16);
    qToBigEndian(quint16(~sum), icmp + 2);

    return true;
}

constexpr int kNdpMinLen = 24;              // NS/NA up to the target address
constexpr int kNdpWithLinkLayerOptLen = 32; // + first option (type, len 1, MAC)
constexpr quint8 kNdpOptSourceLinkLayer = 1;
constexpr quint8 kNdpOptTargetLinkLayer = 2;

// First option of a NS/NA message, if it is a link-layer address option of
// type 'optionType' (length 1, i.e. 8 bytes); 'mac' is its address
inline bool ndpLinkLayerOption(const uchar *icmp, int len, quint8 optionType,
                               quint64 *mac)
{
    if (len < kNdpWithLinkLayerOptLen)
        return false;

    if ((icmp[kNdpMinLen] != optionType) || (icmp[kNdpMinLen + 1] != 1))
        return false;

    *mac = (quint64(qFromBigEndian<quint32>(icmp + kNdpMinLen + 2)) << 16)
                | qFromBigEndian<quint16>(icmp + kNdpMinLen + 6);
    return true;
}

#endif
