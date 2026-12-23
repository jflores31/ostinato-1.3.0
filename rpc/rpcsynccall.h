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

#ifndef _RPC_SYNC_CALL_H
#define _RPC_SYNC_CALL_H

#include "pbrpccontroller.h"

#include <google/protobuf/service.h>

#include <QEventLoop>
#include <QString>
#include <QTimer>

// One call of a generated stub, made in the thread of the channel, that waits
// for its done in a local event loop (a command line tool has no other use for
// the loop).

namespace rpcsynccall {

// What the caller and the done of one call share. The done of a call that
// passed its deadline still runs later (the call is cancelled, and a channel
// that closes runs the pending ones), after rpcSyncCall() has returned: this
// object is owned by the done then, and the memory of the caller (the reply)
// is never written by the done, only by rpcSyncCall() itself.
template <typename Reply>
struct Call
{
    Call(::google::protobuf::Message *request, Reply *replyCopy)
        : controller(request, replyCopy), replyMessage(replyCopy) {}

    // Runs once, in the thread of the channel (the closure deletes itself)
    void finish()
    {
        finished = true;
        if (abandoned) {
            delete this;
            return;
        }
        if (loop)
            loop->quit();
    }

    PbRpcController controller; // owns the copy of the request and 'replyMessage'
    Reply *replyMessage;
    QEventLoop *loop{nullptr};
    bool finished{false};
    bool abandoned{false};      // the caller left: the done deletes the call
};

} // namespace rpcsynccall

// Runs one call of a generated stub and waits for its done in a local event loop;
// false on failure or after timeoutMs, with the reason in *error
template <typename Stub, typename Request, typename Reply>
bool rpcSyncCall(Stub *stub,
                 void (Stub::*method)(google::protobuf::RpcController *,
                                      const Request *, Reply *,
                                      google::protobuf::Closure *),
                 const Request &request, Reply *reply, int timeoutMs,
                 QString *error)
{
    // The call keeps its own copy of the request (a call that is queued
    // is sent later) and its own reply, which is copied out once it is done
    auto *call = new rpcsynccall::Call<Reply>(new Request(request), new Reply);
    QEventLoop loop;
    QTimer deadline;
    deadline.setSingleShot(true);
    QObject::connect(&deadline, &QTimer::timeout, &loop, &QEventLoop::quit);
    call->loop = &loop;

    // The done never runs inside this call: PbRpcChannel defers every one
    (stub->*method)(&call->controller,
                    static_cast<const Request *>(call->controller.request()),
                    call->replyMessage,
                    google::protobuf::NewCallback(
                        call, &rpcsynccall::Call<Reply>::finish));

    if (!call->finished) {
        deadline.start(timeoutMs);
        loop.exec();
    }

    if (!call->finished) {
        // The reply may still come: cancel, and let the done delete the call
        call->loop = nullptr;
        call->abandoned = true;
        call->controller.StartCancel();
        if (error)
            *error = QStringLiteral("no reply in %1 ms").arg(timeoutMs);
        return false;
    }

    const bool ok = !call->controller.Failed();
    if (ok)
        reply->CopyFrom(*call->replyMessage);
    else if (error)
        *error = call->controller.ErrorString();
    delete call;
    return ok;
}

#endif
