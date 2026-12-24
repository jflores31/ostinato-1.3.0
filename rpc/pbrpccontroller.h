/*
Copyright (C) 2010, 2014 Srivats P.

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

#ifndef _PB_RPC_CONTROLLER_H
#define _PB_RPC_CONTROLLER_H

#include <google/protobuf/message.h>
#include <google/protobuf/service.h>

#include <QString>

#include <functional>

class QIODevice;

// Server side: who calls
struct RpcPeer {
    quint64 connectionId = 0;   // 0: not known
    QString address;
    quint16 port = 0;
};

/*!
PbRpcController takes ownership of the 'request' and 'response' messages and
will delete them when it itself is destroyed
*/
class PbRpcController : public ::google::protobuf::RpcController
{
public:
    PbRpcController(::google::protobuf::Message *request, 
            ::google::protobuf::Message *response) { 
        request_ = request;
        response_ = response;
        Reset(); 
    }
    ~PbRpcController() { delete request_; delete response_; }

    ::google::protobuf::Message* request() { return request_; }
    ::google::protobuf::Message* response() { return response_; }

    // Client Side Methods
    void Reset() {
        failed = false;
        connectionLost_ = false;
        disconnect = false;
        notif = true;
        blob = NULL;
        errStr = "";
    }
    bool Failed() const { return failed; }

    // Cancels the call of this controller: a call that has not been sent
    // leaves the queue, one in flight stops waiting for its reply; either way
    // its done() runs with Failed() set (and ConnectionLost() only if the
    // connection goes before that done() has run). Nothing happens if the call
    // has ended. The channel sets the hook while it holds the call. The
    // controller must live until its done() has run.
    void StartCancel() {
        // A copy: the hook takes itself out while it runs
        const std::function<void()> hook = cancelHook_;
        if (hook)
            hook();
    }
    std::string ErrorText() const { return errStr.toStdString(); }

    // Client side: the call failed because the connection to drone is gone
    // (or never was: a disconnection, a deadline, the channel closed), not
    // because drone answered with an error. The state the callback expects
    // (ports, ...) may be gone as well: see PortGroup. A call that had failed
    // already (an error of drone, a cancellation) keeps its first reason. No
    // warning: the channel loses every pending call at once, and says why.
    bool ConnectionLost() const { return connectionLost_; }
    void SetConnectionLost(const QString &reason) {
        if (!failed) {
            failed = true;
            errStr = reason;
        }
        connectionLost_ = true;
    }
    void setCancelHook(std::function<void()> hook) {
        cancelHook_ = std::move(hook);
    }

    // Server Side Methods
    void SetFailed(const QString &reason) 
        { failed = true; errStr = reason; qWarning("%s", qPrintable(errStr)); }
    void SetFailed(const std::string &reason) 
        { SetFailed(QString::fromStdString(reason)); }
    QString ErrorString() const { return errStr; }
    void setPeer(const RpcPeer &peer) { peer_ = peer; }
    const RpcPeer &peer() const { return peer_; }
    bool IsCanceled() const { return false; };
    void NotifyOnCancel(::google::protobuf::Closure* /* callback */) {
        /*! \todo (MED) */ 
    }
    void TriggerDisconnect() {
        disconnect = true;
    }
    bool Disconnect() const {
        return disconnect;
    }
    void EnableNotif(bool enabled) {
        notif = enabled;
    }
    bool NotifEnabled() {
        return notif;
    }

    // srivatsp added
    QIODevice* binaryBlob() { return blob; };
    void setBinaryBlob(QIODevice *binaryBlob) { blob = binaryBlob; };

private:
    bool failed;
    bool connectionLost_;
    std::function<void()> cancelHook_;
    bool disconnect;
    bool notif;
    QIODevice *blob;
    QString errStr;
    RpcPeer peer_;
    ::google::protobuf::Message *request_;
    ::google::protobuf::Message *response_;

};

#endif
