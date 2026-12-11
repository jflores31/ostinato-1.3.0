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

#ifndef _STREAM_LIST_DIFF_H
#define _STREAM_LIST_DIFF_H

#include "protocol.pb.h"

#include <QString>

struct StreamListDiff
{
    int compared = 0;
    int differing = 0;
    QString details;
};

// Stream by stream, by position, with MessageDifferencer (doubles compared
// exactly). compared is the larger of the two counts; a stream that only one
// list has counts as differing. details: one line per differing stream,
// "stream <n>: <differences>", for the first 50, then "... and N more".
StreamListDiff compareStreamLists(const OstProto::StreamConfigList &rust,
                                  const OstProto::StreamConfigList &legacy);

#endif
