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

#ifndef _RPC_SERVER_TEST_H
#define _RPC_SERVER_TEST_H

// What the tests of the RPC server share (tst_rpcserver, tst_rpctls): services
// to serve, and the frames a raw client writes and reads

#include "pbrpccommon.h"
#include "pbrpccontroller.h"
#include "rpcframe.h"
#include "versioncheck.h"
#include "protocol.pb.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QObject>
#include <QTcpSocket>
#include <QTimer>

#include <atomic>

namespace {

// checkVersion() applies the version check of drone (checkClientVersion()) with
// a token, as MyService does; the other methods keep their default
// implementation
class VersionCheckService : public OstProto::OstService
{
public:
    void checkVersion(::google::protobuf::RpcController *controller,
                      const ::OstProto::VersionInfo *request,
                      ::OstProto::VersionCompatibility *response,
                      ::google::protobuf::Closure *done) override
    {
        applyVersionCheck(checkClientVersion(token, "1.3.0", *request,
                                             response),
                          *request, static_cast<PbRpcController*>(controller));
        done->Run();
    }

    QByteArray token;
};

// Counts the runs of the closure of a call
class CountClosure : public ::google::protobuf::Closure
{
public:
    void Run() override { runs++; }
    int runs{0};
};

// VersionCheckService with a getPortIdList() that answers {42}: at once, after
// 'delayMs' (in the thread of the connection, as a service that replies later
// would), or with a reply of about 64 KiB. It counts its calls.
class PortIdsService : public VersionCheckService
{
public:
    void getPortIdList(::google::protobuf::RpcController *,
                       const ::OstProto::Void *,
                       ::OstProto::PortIdList *response,
                       ::google::protobuf::Closure *done) override
    {
        calls++;
        if (bigReply)
            for (quint32 i = 0; i < 8192; i++)
                response->add_port_id()->set_id(0x10000000u + i);
        else
            response->add_port_id()->set_id(42);

        if (delayMs <= 0) {
            done->Run();
            return;
        }
        auto *context = new QObject;
        QTimer::singleShot(delayMs, context, [done, context]() {
            done->Run();
            delete context;
        });
    }

    std::atomic<int> calls{0};
    int delayMs{0};
    bool bigReply{false};
};

// What a client reads from drone
struct Reply {
    RpcHeader h;
    QByteArray body;
};

QByteArray serialized(const ::google::protobuf::Message &m)
{
    return QByteArray::fromStdString(m.SerializeAsString());
}

QByteArray requestFrame(RpcFraming framing, quint16 method,
                        const QByteArray &body, quint32 callId = 0)
{
    QByteArray out(rpcHeaderSize(framing), 0);
    RpcHeader h;
    h.type = PB_MSG_TYPE_REQUEST;
    h.method = method;
    h.length = quint32(body.size());
    h.callId = callId;
    writeRpcHeader(out.data(), framing, h);
    return out + body;
}

quint16 methodIndex(const char *name)
{
    return quint16(OstProto::OstService::descriptor()
                       ->FindMethodByName(name)->index());
}

// Waits for a whole message from drone
bool readReply(QTcpSocket *s, RpcFraming framing, Reply *out,
               int timeoutMs = 3000)
{
    const int hs = rpcHeaderSize(framing);
    QElapsedTimer clock;
    clock.start();
    while (clock.elapsed() < timeoutMs) {
        if (s->bytesAvailable() >= hs) {
            const RpcHeader h = readRpcHeader(s->peek(hs).constData(), framing);
            if (s->bytesAvailable() >= qint64(hs) + h.length) {
                s->read(hs);
                out->h = h;
                out->body = s->read(h.length);
                return true;
            }
        }
        s->waitForReadyRead(20);
        QCoreApplication::processEvents();
    }
    return false;
}

} // namespace

#endif
