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

#ifndef _RPC_BLOB_H
#define _RPC_BLOB_H

#include <QIODevice>
#include <QtGlobal>

// The binary blob a server sends in reply to an RPC call (e.g. the capture
// buffer): the 'len' field of the message header is 32 bits wide, and the body
// must have exactly the length the header declares, whatever happens to the
// source meanwhile (a capture file may still be growing).

// Largest blob the header can declare
constexpr qint64 kMaxRpcBlobLen = 0xFFFFFFFF;

// Size of the pieces the body is copied in
constexpr qint64 kRpcBlobChunkLen = 64 * 1024;

inline bool rpcBlobLengthAcceptable(qint64 len)
{
    return len >= 0 && len <= kMaxRpcBlobLen;
}

// Copies at most 'len' bytes of 'blob' (from its start) to 'out'. Stops at the
// first read that returns nothing (blob shorter than 'len') or the first write
// that does not take the whole piece. Returns the number of bytes written.
inline qint64 rpcCopyBlobBody(QIODevice *blob, QIODevice *out, qint64 len)
{
    char buf[kRpcBlobChunkLen];
    qint64 sent = 0;

    blob->seek(0);
    while (sent < len)
    {
        const qint64 want = qMin<qint64>(sizeof(buf), len - sent);
        const qint64 got = blob->read(buf, want);
        if (got <= 0)
            break;
        const qint64 wrote = out->write(buf, got);
        if (wrote > 0)
            sent += wrote;
        if (wrote != got)
            break;
    }

    return sent;
}

#endif
