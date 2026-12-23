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

#ifndef _RATE_LAYERS_H
#define _RATE_LAYERS_H

// What the packets drone counts amount to at each layer

#include "packet.h"
#include "protocol.pb.h"
#include "streambase.h"

#include <optional>

struct RateLayers {
    quint64 l1, l2;
    std::optional<quint64> l3;
};

// 'bytes' as drone counts them: without the FCS
inline RateLayers rateLayers(quint64 pkts, quint64 bytes,
                             std::optional<quint32> header)
{
    const quint64 l2 = bytes + kFcsSize * pkts;
    RateLayers layers{l2 + Packet::kEthOverhead * pkts, l2, std::nullopt};
    if (header)
        layers.l3 = bytes > *header * pkts ? bytes - *header * pkts : 0;
    return layers;
}

// The bytes of the Ethernet II header, VLAN tags included, that every enabled
// stream starts with; nullopt if they differ, one starts otherwise or none is
inline std::optional<quint32> l2HeaderBytes(
    const OstProto::StreamConfigList &streams)
{
    using Protocol = OstProto::Protocol;
    std::optional<quint32> all;
    for (const OstProto::Stream &stream : streams.stream()) {
        if (!stream.core().is_enabled())
            continue;
        const auto id = [&stream](int i) {
            return i < stream.protocol_size()
                ? stream.protocol(i).protocol_id().id() : 0;
        };
        quint32 bytes = 14;
        int i = 1;
        for (;; i++) {
            if (id(i) == Protocol::kVlanFieldNumber
                    || id(i) == Protocol::kSvlanFieldNumber)
                bytes += 4;
            else if (id(i) == Protocol::kVlanStackFieldNumber)
                bytes += 8;
            else
                break;
        }
        if (id(0) != Protocol::kMacFieldNumber
                || id(i) != Protocol::kEth2FieldNumber
                || (all && *all != bytes))
            return std::nullopt;
        all = bytes;
    }
    return all;
}

#endif
