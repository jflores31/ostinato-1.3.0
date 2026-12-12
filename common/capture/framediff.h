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

#ifndef _FRAME_DIFF_H
#define _FRAME_DIFF_H

#include "capture/packetsource.h"
#include "protocol.pb.h"

#include <QByteArray>
#include <QString>

class StreamBase;

// The frame save() writes for a stream, before its snaplen cut:
// frameValue() of frame 0, frameProtocolLength(0) bytes long. The overload
// of a Stream builds its own StreamBase
QByteArray importedFrame(const StreamBase &stream);
QByteArray importedFrame(const OstProto::Stream &stream);

struct FrameDiff
{
    int compared = 0;
    int differing = 0;
    QString details;
};

// Packet by packet and in order, the captured bytes of original against
// importedFrame() of each stream. compared is the number of pairs (the smaller
// of the two counts); differing is the pairs that differ plus the packets one
// side has and the other has not. details: one line per differing pair,
// "packet <n>: <x> bytes in the capture, <y> imported, first difference at
// offset <z>", for the first 50 (then "... and N more"), and a last line if the
// counts differ. A line has 300 characters at most. If original fails (its
// error() is not empty) the comparison stops there.
FrameDiff compareFrames(OstCapture::PacketSource &original,
                        const OstProto::StreamConfigList &imported);

#endif
