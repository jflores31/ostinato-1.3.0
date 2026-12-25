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

#include "rpcserver.h"

#include "authpause.h"
#include "rpcconn.h"

#include <QTcpSocket>
#include <QThread>

#ifdef Q_OS_WIN
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <sys/socket.h>
#endif

RpcServer::RpcServer(bool perConnLogs)
{
    service = NULL; 

    if (perConnLogs)
        qInstallMessageHandler(RpcConnection::connIdMsgHandler);
}

RpcServer::~RpcServer()
{ 
    close();
    emit closed();
}

bool RpcServer::registerService(::google::protobuf::Service *service,
    QHostAddress address, quint16 tcpPortNum)
{
    this->service = service;

    if (!listen(address, tcpPortNum))
    {
        qDebug("Unable to start the server on <%s>: %s",
                qPrintable(address.toString()),
                qPrintable(errorString()));
        return false;
    }

    qDebug("The server is running on %s: %d", 
            qPrintable(serverAddress().toString()),
            serverPort());
    fprintf(stderr, "Ready to send traffic! Listening on %s:%d ...\n",
            qPrintable(serverAddress().toString()),
            serverPort());
    fflush(stderr);
    return true;
}

void RpcServer::incomingConnection(qintptr socketDescriptor)
{
    // The limit is looked at before there is a thread. A peer the system cannot
    // name (no key) counts only in the total
    QHostAddress peer;
    sockaddr_storage address;
    socklen_t size = sizeof(address);
    if (getpeername(socketDescriptor,
                    reinterpret_cast<sockaddr *>(&address), &size) == 0)
        peer = QHostAddress(reinterpret_cast<const sockaddr *>(&address));
    const QHostAddress key = peerKey(peer);
    if (connections_ >= kMaxConnections
            || (!key.isNull()
                && peerConnections_.value(key) >= kMaxConnectionsPerPeer)) {
        refuseConnection(socketDescriptor, peer);
        return;
    }
    if (!key.isNull())
        peerConnections_[key]++;

    QThread *thread = new QThread;
    RpcConnection *conn = new RpcConnection(socketDescriptor, service,
                                            versionCheckTimeoutMs_,
                                            tlsMode_, tlsConfig_,
                                            tlsHandshakeTimeoutMs_,
                                            ++lastConnectionId_);

    thread->setObjectName("RPC");
    conn->moveToThread(thread);

    connect(thread, SIGNAL(started()), conn, SLOT(start()));

    // NOTE: conn "self-destructs" after emitting closed
    // use 'closed' to stop execution of the thread
    connect(conn, SIGNAL(closed()), thread, SLOT(quit()));

    // setup thread to "self-destruct" when it is done
    connect(thread, SIGNAL(finished()), thread, SLOT(deleteLater()));

    connect(this, SIGNAL(notifyClients(int, SharedProtobufMessage)),
            conn, SLOT(sendNotification(int, SharedProtobufMessage)));
    connect(this, SIGNAL(closed()), thread, SLOT(quit()));

    // conn emits closed() from its own thread: this connection is queued
    connections_++;
    connect(conn, &RpcConnection::closed, this,
            [this, id = lastConnectionId_, key]() {
                onConnectionClosed(id, key);
            });

    thread->start();
}

// The one over the limit: closed with no reply. It is not a connection of the
// server: no number, no count, no signal
void RpcServer::refuseConnection(qintptr socketDescriptor,
                                 const QHostAddress &peer)
{
    QTcpSocket socket;  // takes the descriptor, and closes it
    socket.setSocketDescriptor(socketDescriptor);
    socket.abort();

    if (refusalSaid_.isValid() && refusalSaid_.elapsed() < 60000)
        return;
    refusalSaid_.start();
    fprintf(stderr, "Connection from %s refused: too many open (limit: %d, and "
            "%d from one address)\n", qPrintable(peer.toString()),
            kMaxConnections, kMaxConnectionsPerPeer);
    fflush(stderr);
}

void RpcServer::onConnectionClosed(quint64 connectionId,
                                   const QHostAddress &key)
{
    Q_ASSERT(connections_ > 0);
    if (connections_ > 0)
        connections_--;
    if (!key.isNull() && --peerConnections_[key] <= 0)
        peerConnections_.remove(key);

    emit connectionClosed(connectionId);

    if (connections_ == 0)
        emit lastClientDisconnected();
}
