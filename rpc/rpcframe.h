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

#ifndef _RPC_FRAME_H
#define _RPC_FRAME_H

// The frame of the RPC (ADR-0004, decisions 2 and 3), shared by the client
// channel and the server connection.
//
//   V1 (1.3.0, and every connection until checkVersion is answered):
//     type u16, method u16, length u32 (8 bytes, big endian)
//   V2 (negotiated in checkVersion, kRpcFeatureCallId):
//     type u16, method u16, length u32, call id u32 (12 bytes, big endian)
//
// The length never includes the header. The message types are in
// pbrpccommon.h; the size limits, in rpcmsglimit.h.

#include <QtGlobal>
#include <qendian.h>

enum class RpcFraming { V1, V2 };

struct RpcHeader {
    quint16 type = 0;
    quint16 method = 0;     // method index, or notification type
    quint32 length = 0;
    quint32 callId = 0;     // V2 only; 0 in V1 and in notifications
};

constexpr int kRpcHeaderSizeV1 = 8;     // == PB_HDR_SIZE
constexpr int kRpcHeaderSizeV2 = 12;

constexpr int rpcHeaderSize(RpcFraming f)
{
    return f == RpcFraming::V2 ? kRpcHeaderSizeV2 : kRpcHeaderSizeV1;
}

// 'out' has room for rpcHeaderSize(f) bytes; V1 does not write callId
inline void writeRpcHeader(char *out, RpcFraming f, const RpcHeader &h)
{
    qToBigEndian<quint16>(h.type, out + 0);
    qToBigEndian<quint16>(h.method, out + 2);
    qToBigEndian<quint32>(h.length, out + 4);
    if (f == RpcFraming::V2)
        qToBigEndian<quint32>(h.callId, out + 8);
}

// 'in' holds rpcHeaderSize(f) bytes; V1 gives callId 0
inline RpcHeader readRpcHeader(const char *in, RpcFraming f)
{
    RpcHeader h;
    h.type = qFromBigEndian<quint16>(in + 0);
    h.method = qFromBigEndian<quint16>(in + 2);
    h.length = qFromBigEndian<quint32>(in + 4);
    h.callId = f == RpcFraming::V2 ? qFromBigEndian<quint32>(in + 8) : 0;
    return h;
}

// Features of checkVersion (the field rpc_features): a bit offered by the
// client and set by drone in its answer is in force. Every other bit is
// reserved: senders leave it 0, receivers ignore it.
constexpr quint32 kRpcFeatureCallId = 1u << 0;
// drone has getCapabilities() (ADR-0005); independent of the v2 frame
constexpr quint32 kRpcFeatureCapabilities = 1u << 1;
// drone has port leases (ADR-0006): acquireLease() and releaseLease()
constexpr quint32 kRpcFeatureLeases = 1u << 2;
constexpr quint32 kRpcFeaturesSupported =
    kRpcFeatureCallId | kRpcFeatureCapabilities | kRpcFeatureLeases;

// The client numbers its calls from 1 and skips 0 when the counter wraps
constexpr quint32 rpcNextCallId(quint32 id)
{
    return id == 0xFFFFFFFFu ? 1u : id + 1u;
}

// Most requests the client has on the wire at once in V2 (V1: 1)
constexpr int kMaxCallsInFlight = 8;

// Slowest rate drone is expected to move the body of a request or of a reply
// at (ADR-0004, decision 5): the deadline of a call grows with its size
constexpr quint32 kMinBlobRate = 256 * 1024;                  // bytes/s

// Milliseconds to move 'bytes' at kMinBlobRate, rounded up
constexpr qint64 rpcTransferBudgetMs(quint64 bytes)
{
    // Split so that 'bytes * 1000' cannot wrap around
    return qint64(bytes / kMinBlobRate * 1000
                  + ((bytes % kMinBlobRate) * 1000 + kMinBlobRate - 1)
                        / kMinBlobRate);
}

// drone stops serving a connection while it holds more replies than this
// that the client has not taken (ADR-0004, decision 4)
constexpr qint64 kMaxUnsentReplyBytes = 1024 * 1024;

// Why a call fails when it does not end with a reply. All but
// kRpcCallCancelled (PbRpcController::SetFailed()) go with
// PbRpcController::SetConnectionLost()
constexpr char kRpcCallTimedOut[] = "No reply from drone in time";
constexpr char kRpcCallDisconnected[] = "Disconnected from drone";
constexpr char kRpcCallCancelled[] = "Cancelled";
constexpr char kRpcCallChannelClosed[] = "RPC channel closed";
constexpr char kRpcCallNotConnected[] = "Not connected to drone";

#endif
