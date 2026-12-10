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

#ifndef _FRAME_CUT_WARNING_H
#define _FRAME_CUT_WARNING_H

// Warning of the frames drone cuts, as a pure helper

#include "streambase.h"

#include <QCoreApplication>
#include <QList>
#include <QString>

// The text for the Logs when 'cut' of the 'enabled' streams have frames
// longer than drone sends whole (StreamBase::framesCutByDrone()); an empty
// string if none is cut
inline QString frameCutWarningText(int cut, int enabled)
{
    if (cut == 0)
        return QString();

    return QObject::tr("Enabled streams with frames longer than %1 bytes: "
            "%2 of %3. drone sends those frames cut to %1 bytes (FCS "
            "included); their rates are still computed with the configured "
            "length")
        .arg(kMaxDronePktSize + kFcsSize).arg(cut).arg(enabled);
}

// The warning for the streams of a port, counting only the enabled ones
inline QString frameCutWarning(const QList<const StreamBase*> &streams)
{
    int enabled = 0;
    int cut = 0;
    for (const StreamBase *stream : streams) {
        if (!stream->isEnabled())
            continue;
        enabled++;
        if (stream->framesCutByDrone())
            cut++;
    }
    return frameCutWarningText(cut, enabled);
}

// The same for the streams of a session or a port content
inline QString frameCutWarning(
        const google::protobuf::RepeatedPtrField<OstProto::Stream> &streams)
{
    int enabled = 0;
    int cut = 0;
    for (const OstProto::Stream &stream : streams) {
        if (!stream.core().is_enabled())
            continue;
        enabled++;
        if (StreamBase::framesCutByDrone(stream.core()))
            cut++;
    }
    return frameCutWarningText(cut, enabled);
}

#endif
