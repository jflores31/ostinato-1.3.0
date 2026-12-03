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

#ifndef _RPC_MSG_LIMIT_H
#define _RPC_MSG_LIMIT_H

#include <QtGlobal>

// Limits on the length of an RPC message (the 'len' field of its header),
// which the server reads from an unauthenticated peer. A message above the
// limit is rejected as soon as its header arrives, without waiting for (and
// accumulating) its body.

// Any message. The client sends all the streams of a port in a single
// message: a PCAP import creates one stream per packet (~1.6 KiB each for
// 10000 packets).
constexpr quint32 kMaxRpcMsgLen = 64 * 1024 * 1024;   // 64 MiB

// Until the version compatibility check (checkVersion) is done, which is
// the only method allowed and has a tiny message
constexpr quint32 kMaxPreCompatRpcMsgLen = 64 * 1024; // 64 KiB

// The limit in force: the one place that chooses between the two
inline quint32 rpcMaxMessageLength(bool compatCheckDone)
{
    return compatCheckDone ? kMaxRpcMsgLen : kMaxPreCompatRpcMsgLen;
}

inline bool rpcMessageLengthAcceptable(quint32 len, bool compatCheckDone)
{
    return len <= rpcMaxMessageLength(compatCheckDone);
}

#endif
