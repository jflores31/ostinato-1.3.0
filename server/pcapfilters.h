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

#ifndef _PCAP_FILTERS_H
#define _PCAP_FILTERS_H

#include <QString>
#include <QtGlobal>

#include <pcap.h>

// Filters and link type decisions of drone's pcap code. Npcap's loopback
// adapter (\Device\NPF_Loopback) has link type DLT_NULL: no VLAN support in
// its filters, and it does not take send queues.

// Default filter of the Rx stats of streams: packets that end with the
// signature (magic), without ICMP packets that embed a signed packet
// For Ethernet this is the filter drone always used; any other link type gets
// the same expression without the 'vlan' alternatives, which libpcap does
// not compile there ("no VLAN support for BSD loopback")
inline QString rxStatsFilterExpression(int linkType, quint32 signMagic)
{
    QString filter = QString("(ether[len - 4:4] == 0x%1)")
                        .arg(signMagic, 0, 16);
    const bool isEthernet = (linkType == DLT_EN10MB);

    // XXX: Exclude ICMP packets which contain an embedded signed packet
    //      For Ethernet we check upto 4 vlan tags
    // XXX: libpcap for Linux has a special bpf vlan check which generates
    //      incorrect BPF instructions for our capture filter expression,
    //      so we modify it to work correctly
    //      See https://srivatsp.com/ostinato/ostinato-rx-stream-stats-zero/
#ifdef Q_OS_LINUX
    if (isEthernet)
        filter.prepend(
            "not ("
                "icmp or "
                "(vlan and icmp) or "
                "(vlan and icmp) or "
                "(vlan and icmp) or "
                "(vlan and icmp) "
            ") and ");
    else
        filter.prepend("not (icmp) and ");
#else
    if (isEthernet)
        filter.append(
            "and not ("
                "icmp or "
                "(vlan and icmp) or "
                "(vlan and icmp) or "
                "(vlan and icmp) or "
                "(vlan and icmp) "
            ")");
    else
        filter.append("and not (icmp)");
#endif

    return filter;
}

// Can packets be sent with a send queue (pcap_sendqueue_transmit(), Windows)
// on a device with this link type? Npcap's loopback adapter refuses them
// ("Solicitud no compatible"), so drone sends packet by packet there
inline bool sendQueueSupported(int linkType)
{
    return linkType != DLT_NULL;
}

// Filter that keeps drone's own RPC connection (rpcPort is its TCP port) out
// of every capture
inline QString rpcCaptureExcludeFilter(int rpcPort)
{
    return QString("not (tcp port %1)").arg(rpcPort);
}

#endif
