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

#ifndef _RPC_SERVER_H
#define _RPC_SERVER_H

#include "rpctls.h"
#include "sharedprotobufmessage.h"

#include <QElapsedTimer>
#include <QHash>
#include <QHostAddress>
#include <QSslConfiguration>
#include <QTcpServer>

// forward declaration
namespace google {
    namespace protobuf {
        class Service;
        class Message;
    }
}

class RpcServer : public QTcpServer
{
    Q_OBJECT

public:
    RpcServer(bool perConnLogs);    //! \todo (LOW) use 'parent' param
    virtual ~RpcServer();

    bool registerService(::google::protobuf::Service *service,
        QHostAddress address, quint16 tcpPortNum);

    //! TLS on the port (RpcServer/Tls): what to do with a TLS handshake and with
    //! clear text, and the certificate. Before registerService().
    void setTls(RpcTlsMode mode, const QSslConfiguration &config)
    {
        tlsMode_ = mode;
        tlsConfig_ = config;
    }
    //! For the tests: the time a TLS handshake may take (kRpcTlsHandshakeTimeoutMs)
    void setTlsHandshakeTimeout(int ms) { tlsHandshakeTimeoutMs_ = ms; }
    //! For the tests: the time a connection has to pass checkVersion (10 s)
    void setVersionCheckTimeout(int ms) { versionCheckTimeoutMs_ = ms; }

    //! Connections open now
    int connectionCount() const { return connections_; }

signals:
    void closed();
    void notifyClients(int notifType, SharedProtobufMessage notifData);

    //! A connection ended (its number, from 1, as in RpcPeer)
    void connectionClosed(quint64 connectionId);

    //! Emitted when the count of open connections drops to 0
    void lastClientDisconnected();

protected:
    void incomingConnection(qintptr socketDescriptor);

private:
    // Open at once, in all and from one peerKey() (rpc/authpause.h)
    static constexpr int kMaxConnections = 64;
    static constexpr int kMaxConnectionsPerPeer = 32;

    void refuseConnection(qintptr socketDescriptor, const QHostAddress &peer);
    void onConnectionClosed(quint64 connectionId, const QHostAddress &key);

    ::google::protobuf::Service *service;
    int connections_ = 0;
    QHash<QHostAddress, int> peerConnections_;  // by peerKey()
    QElapsedTimer refusalSaid_;                 // on stderr, once a minute
    quint64 lastConnectionId_ = 0;
    RpcTlsMode tlsMode_ = RpcTlsMode::Off;
    QSslConfiguration tlsConfig_;
    int tlsHandshakeTimeoutMs_ = kRpcTlsHandshakeTimeoutMs;
    int versionCheckTimeoutMs_ = 10000;
};

#endif
