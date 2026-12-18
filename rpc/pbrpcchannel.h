/*
Copyright (C) 2010 Srivats P.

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

#ifndef _PB_RPC_CHANNEL_H
#define _PB_RPC_CHANNEL_H

#include <QElapsedTimer>
#include <QList>
#include <QString>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>

#include <google/protobuf/message.h>
#include <google/protobuf/descriptor.h>
#include <google/protobuf/service.h>

#include "pbrpccommon.h"
#include "pbrpccontroller.h"
#include "rpcframe.h"

// Most calls that can wait for the ones in flight. The client makes 2 calls
// per port when it connects to drone (stream and device group id lists), so
// 1000 fit a drone with 499 ports. It is only a safety net: when drone stops
// answering, the call timeout drops the connection and the queue with it.
constexpr int kMaxPendingRpcCalls = 1000;

// Every call the channel accepts is in one of three lists, and its done()
// runs once (ADR-0004, decisions 4 to 6):
//  - the queue: not sent yet;
//  - in flight: on the wire, waiting for its reply (1 call in v1, up to
//    kMaxCallsInFlight in v2). A call cancelled while in flight stays here,
//    without its controller, until its reply comes and is dropped;
//  - finished: its done() waits to run. done() never runs inside a method of
//    the channel, but from the event loop (one queued invocation per done()),
//    except when the channel is destroyed.
class PbRpcChannel : public QObject, public ::google::protobuf::RpcChannel
{
    Q_OBJECT

    struct RpcCall {
        const ::google::protobuf::MethodDescriptor *method{nullptr};
        PbRpcController *controller{nullptr}; // null: cancelled in flight
        const ::google::protobuf::Message *request{nullptr};
        ::google::protobuf::Message *response{nullptr};
        ::google::protobuf::Closure *done{nullptr};

        quint32 id{0};                  // set when it is sent
        bool isCheckVersion{false};
        quint32 offeredFeatures{0};     // rpc_features of a checkVersion

        // Deadline, only used while it is the first call in flight: it starts
        // when the call before it ends (or when it is sent, if it is first),
        // and lasts the longest of the call timeout, what its request needs
        // and what the header of its reply declares
        qint64 start{-1};
        qint64 requestBudgetMs{0};
        qint64 replyBudgetMs{0};
    };
    QList<RpcCall> queue_;
    QList<RpcCall> inFlight_;

    // done() of a call that has ended, and its controller (null if there is
    // none to look at: a cancelled call in flight keeps no controller)
    struct Finished {
        ::google::protobuf::Closure *done;
        PbRpcController *controller;
        bool keepsReply;    // a checkVersion reply: loseFinished() leaves it
    };
    QList<Finished> finished_;

    const ::google::protobuf::Message   &notifPrototype;

    QString            mServerHost;
    quint16            mServerPort;
    QTcpSocket        *mpSocket;

    // The frame of the connection: v1 until the reply to checkVersion
    // negotiates v2
    RpcFraming framing_{RpcFraming::V1};
    quint32 nextCallId_{1};

    // receive RPC related vars: the header of the message being read and,
    // for a binary blob, how much of its body is already in the device
    bool parsing{false};
    quint64 cumLen{0};
    quint16 type{0};
    quint16 methodId{0};
    quint32 len{0};
    quint32 callId_{0};         // in the header (v2)
    quint32 rxCallId_{0};       // the call in flight the message belongs to

    // The deadline of the first call in flight: see setCallTimeout()
    QTimer *callTimer_;
    int callTimeoutMs_{0};
    QElapsedTimer clock_;

    int maxCallsInFlight() const;
    RpcCall *findInFlight(quint32 id);
    bool checkVersionInFlight() const;

    void sendQueued();
    void sendCall(RpcCall call);
    void deferDone(::google::protobuf::Closure *done,
                   PbRpcController *controller, bool keepsReply = false);
    void loseFinished(const char *reason);
    void finishCall(RpcCall &call, const char *reason, bool connectionLost);
    void finishAllCalls(const char *reason);
    void completeInFlight(quint32 id);
    void cancelCall(PbRpcController *controller);
    void updateDeadline();
    void applyNegotiation(const RpcCall &call,
                          const ::google::protobuf::Message &reply);

    void resetConnectionState();
    void abortBadData();
    bool headerAcceptable();
    bool receiveBlobBody();
    bool handleBody(const QByteArray &body);

public:
    PbRpcChannel(QString serverName, quint16 port,
                 const ::google::protobuf::Message &notifProto);
    ~PbRpcChannel();

    void establish();
    void establish(QString serverName, quint16 port);
    void tearDown();

    const QString serverName() const
    {
        return mpSocket->peerName();
    }
    quint16 serverPort() const { return mServerPort; }

    QAbstractSocket::SocketState state() const
        { return mpSocket->state(); }

    // The frame in use (v1 until checkVersion negotiates v2)
    RpcFraming framing() const { return framing_; }

    // Budget of a call, absolute: it starts when the call is the first one in
    // flight and lasts this long, or what its request or the header of its
    // reply need at kMinBlobRate if that is more. Bytes read or written do not
    // extend it. When it passes, callTimedOut() is emitted and the connection
    // is aborted. 0 (or less) means no limit, the default.
    void setCallTimeout(int msecs);
    int callTimeout() const { return callTimeoutMs_; }

    void CallMethod(const ::google::protobuf::MethodDescriptor *method,
        ::google::protobuf::RpcController *controller,
        const ::google::protobuf::Message *req,
        ::google::protobuf::Message *response,
        ::google::protobuf::Closure* done);

signals:
    void connected();
    void disconnected();
    void error(QAbstractSocket::SocketError socketError);
    void stateChanged(QAbstractSocket::SocketState socketState);

    void notification(int notifType, ::google::protobuf::Message *notifData);

    // The call to 'methodId' passed its deadline (see setCallTimeout()); the
    // connection is aborted right after this signal
    void callTimedOut(int methodId);

private slots:
    void on_mpSocket_connected();
    void on_mpSocket_disconnected();
    void on_mpSocket_stateChanged(QAbstractSocket::SocketState socketState);
    void on_mpSocket_error(QAbstractSocket::SocketError socketError);

    void on_mpSocket_readyRead();
    void on_callTimer_timeout();

    void runNextDone();
};

#endif
