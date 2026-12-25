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

#ifndef _RPC_CONNECTION_H
#define _RPC_CONNECTION_H

#include "pbrpccontroller.h"
#include "rpcframe.h"
#include "rpctls.h"
#include "sharedprotobufmessage.h"

#include <QAbstractSocket>
#include <QSslConfiguration>

// forward declarations
class QSslSocket;
class QTimer;
namespace google {
    namespace protobuf {
        class Service;
        namespace io {
            class CopyingOutputStreamAdaptor;
        }
        class Message;
        class MethodDescriptor;
    }
}

class RpcConnection : public QObject
{
    Q_OBJECT

public:
    // 'versionCheckMs': the time the client has to pass checkVersion.
    // 'tlsMode': what to do with a client that starts a TLS handshake or does
    // not (see rpctls.h); the handshake must end within 'tlsHandshakeMs'.
    // 'connectionId': RpcPeer::connectionId of its calls
    RpcConnection(qintptr socketDescriptor, ::google::protobuf::Service *service,
                  int versionCheckMs,
                  RpcTlsMode tlsMode = RpcTlsMode::Off,
                  const QSslConfiguration &tlsConfig = QSslConfiguration(),
                  int tlsHandshakeMs = kRpcTlsHandshakeTimeoutMs,
                  quint64 connectionId = 0);
    virtual ~RpcConnection();

    static void connIdMsgHandler(QtMsgType type,
                                 const QMessageLogContext &context,
                                 const QString &msg);
private:
    // Writes the header of the frame of this connection (rpcHeaderSize()
    // bytes) and returns its size
    int writeHeader(char* header, quint16 type, quint16 method,
                    quint32 length, quint32 callId);
    void sendRpcReply(const ::google::protobuf::MethodDescriptor *method,
                      PbRpcController *controller);
    void replyError(quint16 method, quint32 callId, const QString &error,
                    bool disconnect);
    bool serveOneRequest();
    // The first byte of the connection: TLS handshake, or clear text (false:
    // wait for it)
    bool decideTls();
    void startTls();
    void dropConnection();
    // Replies that are not on the wire yet, also those already encrypted
    qint64 unsentBytes() const;

signals:
    void closed();
    // The client has passed checkVersion
    void versionChecked();

public slots:
    void sendNotification(int notifType, SharedProtobufMessage notifData);
    // The server needs the place of 'connectionId': that connection closes,
    // unless it has passed checkVersion
    void onPlaceNeeded(quint64 connectionId);

private slots:
    void start();
    void on_clientSock_dataAvail();
    void on_clientSock_bytesWritten();
    void serveRequests();
    void on_clientSock_error(QAbstractSocket::SocketError socketError);
    void on_clientSock_encrypted();
    void on_handshakeTimer_timeout();
    void on_clientSock_disconnected();

private:
    qintptr socketDescriptor;
    QSslSocket *clientSock;
    int versionCheckMs_;    // to pass checkVersion, or the connection closes

    // TLS (rpctls.h): decided by the first byte
    RpcTlsMode tlsMode_;
    QSslConfiguration tlsConfig_;
    int tlsHandshakeMs_;
    bool tlsDecided_{false};        // the first byte has been looked at
    bool tlsStarted_{false};        // the handshake has begun
    bool tlsEncrypted_{false};      // ... and ended
    bool tlsRequiredRefusal_{false};    // clear text where TLS is required
    QTimer *handshakeTimer_{nullptr};

    ::google::protobuf::Service *service;
    ::google::protobuf::io::CopyingOutputStreamAdaptor *outStream;
    RpcPeer peer_;

    // The frame of the connection: v1 until the reply to checkVersion
    // negotiates v2 (rpc/rpcframe.h)
    RpcFraming framing_{RpcFraming::V1};

    // The request being served: a service may reply after CallMethod() returns
    bool isPending;
    int pendingMethodId;
    quint32 pendingCallId_{0};

    // serveRequests() is running: a reply given inside it does not start
    // another one
    bool serving_{false};

    bool isCompatCheckDone;
    bool isNotifEnabled;
};

#endif
