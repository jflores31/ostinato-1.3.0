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

#ifndef _CAPTURE_TIMING_H
#define _CAPTURE_TIMING_H

// The timing rules the Rust importer shares with the current one, in one place
// (header only, Qt only)

#include "capturetypes.h"

#include <QtGlobal>
#include <QtNumeric>

#include <optional>

namespace OstCapture {

// Packets per second from one packet to the next, as the current importer
// (pcapfileformat.cpp:519-530): none unless both packets have a timestamp and
// the delta is positive. The delta is taken in nanoseconds (64 bits, checked:
// an overflow gives none), so 1e9/delta-ns equals 1e6/delta-us of the current
// importer: the same quotient in one IEEE division.
inline std::optional<double> packetRate(const PacketMeta &from,
                                        const PacketMeta &to)
{
    if (!from.hasTimestamp || !to.hasTimestamp)
        return std::nullopt;

    qint64 seconds = 0;
    qint64 delta = 0;
    if (qSubOverflow(to.seconds, from.seconds, &seconds)
            || qMulOverflow(seconds, qint64(1000000000), &delta)
            || qAddOverflow(delta, qint64(to.nanos) - qint64(from.nanos),
                            &delta))
        return std::nullopt;

    if (delta <= 0)
        return std::nullopt;
    return 1e9 / double(delta);
}

// F-06: the rule of the current importer, the captured length plus the 4-byte FCS
constexpr quint32 importedFrameLen(quint32 capturedLen)
{
    return capturedLen + 4;
}

// A capture may declare that its frames end with the FCS (PCAPNG if_fcslen).
// The stream content leaves it out, and frame_len adds it back once:
// importedFrameLen(importedContentLen(...)). Only the Ethernet FCS, 4 bytes,
// is honoured, and only when the whole frame was captured.
constexpr quint32 importedContentLen(quint32 capturedLen, quint32 originalLen,
                                     int fcsLen)
{
    return (fcsLen == 4 && capturedLen == originalLen && capturedLen >= 4)
        ? capturedLen - 4
        : capturedLen;
}

} // namespace OstCapture

#endif
