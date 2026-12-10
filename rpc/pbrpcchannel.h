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

#include <QString>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>

#include <google/protobuf/io/zero_copy_stream_impl.h>
#include <google/protobuf/message.h>
#include <google/protobuf/descriptor.h>
#include <google/protobuf/service.h>

#include "pbrpccommon.h"
#include "pbrpccontroller.h"

// Most calls that can wait for the one in flight. The client makes 2 calls
// per port when it connects to drone (stream and device group id lists), so
// 1000 fit a drone with 499 ports. It is only a safety net: when drone stops
// answering, the call timeout drops the connection and the queue with it.
constexpr int kMaxPendingRpcCalls = 1000;

class PbRpcChannel : public QObject, public ::google::protobuf::RpcChannel
{
    Q_OBJECT
    
    // If isPending is TRUE, then  controller, done, response
    // and pendingMethodId correspond to the last method called by
    // the service stub
    bool            isPending;
    int                pendingMethodId;

    // controller, done, response are set to the corresponding values
    // passed by the stub to CallMethod(). They are reset to NULL when
    // we get a response back from the server in on_mpSocket_readyRead()
    // after calling done->Run().

    /*! \todo (MED) : change controller, done and response to references
     instead of pointers? */
    const ::google::protobuf::MethodDescriptor *method;
    ::google::protobuf::RpcController    *controller;
    ::google::protobuf::Closure            *done;
    ::google::protobuf::Message            *response;

    typedef struct _RpcCall {
        const ::google::protobuf::MethodDescriptor    *method;
        ::google::protobuf::RpcController        *controller;
        const ::google::protobuf::Message                *request;
        ::google::protobuf::Message                *response;
        ::google::protobuf::Closure                *done;
    } RpcCall;
    QList<RpcCall>        pendingCallList;

    const ::google::protobuf::Message   &notifPrototype;

    QString            mServerHost;
    quint16            mServerPort;
    QTcpSocket        *mpSocket;

    ::google::protobuf::io::CopyingOutputStreamAdaptor *outStream;

    uchar sendBuffer_[4096];

    // receive RPC related vars: the header of the message being read and,
    // for a binary blob, how much of its body is already in the device
    bool parsing{false};
    quint64 cumLen{0};
    quint16 type{0};
    quint16 methodId{0};
    quint32 len{0};

    // Call timeout: see setCallTimeout()
    QTimer *callTimer_;
    int callTimeoutMs_{0};

    // Times the state of the connection was reset: finishCall() compares it
    // before and after done->Run() to know if that closure reset it
    quint64 connectionResets_{0};

    void restartCallTimer();
    void resetStreams();
    void resetConnectionState();
    void abortBadData();
    bool headerAcceptable();
    bool receiveBlobBody();
    bool handleBody(const QByteArray &body);
    void finishCall();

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

    // Longest time a call may go without progress: no byte written to or
    // read from drone. Then callTimedOut() is emitted and the connection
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

    // The call to 'methodId' made no progress for callTimeout() ms; the
    // connection is aborted right after this signal
    void callTimedOut(int methodId);

private slots:
    void on_mpSocket_connected();
    void on_mpSocket_disconnected();
    void on_mpSocket_stateChanged(QAbstractSocket::SocketState socketState);
    void on_mpSocket_error(QAbstractSocket::SocketError socketError);

    void on_mpSocket_readyRead();
    void on_mpSocket_bytesWritten();
    void on_callTimer_timeout();
};

#endif
