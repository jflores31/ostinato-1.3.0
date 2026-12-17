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

#include "rpcconn.h"

#include "pbqtio.h"
#include "pbrpccommon.h"
#include "pbrpccontroller.h"
#include "rpcblob.h"
#include "rpcmsglimit.h"
#include "rpctoken.h"

#include <google/protobuf/message.h>
#include <google/protobuf/descriptor.h>
#include <google/protobuf/service.h>
#include <google/protobuf/io/zero_copy_stream_impl.h>

#include <QDateTime>
#include <QHostAddress>
#include <QString>
#include <QTcpSocket>
#include <QThreadStorage>
#include <QtGlobal>
#include <qendian.h>

#include <stdio.h>
#include <stdlib.h>

static QThreadStorage<QString*> connId;

RpcConnection::RpcConnection(qintptr socketDescriptor, 
                             ::google::protobuf::Service *service)
    : socketDescriptor(socketDescriptor),
      service(service)
{
    inStream = NULL;
    outStream = NULL;

    isPending = false;
    pendingMethodId = -1; // don't care as long as isPending is false

    isCompatCheckDone = false;
    isNotifEnabled = true;
}

RpcConnection::~RpcConnection()
{ 
    qDebug("destroying connection to %s: %d", 
            qPrintable(clientSock->peerAddress().toString()),
            clientSock->peerPort());

    // If still connected, disconnect 
    if (clientSock->state() != QAbstractSocket::UnconnectedState) {
        clientSock->disconnectFromHost();
        clientSock->waitForDisconnected();
    }

    delete inStream;
    delete outStream;

    delete clientSock;
}

void RpcConnection::start()
{
    QString id = QString("[%1:%2] ");
    clientSock = new QTcpSocket;
    if (!clientSock->setSocketDescriptor(socketDescriptor)) {
        qWarning("Unable to initialize TCP socket for incoming connection");
        // Close like any other connection so that the thread ends and the
        // server's connection count drops
        deleteLater();
        emit closed();
        return;
    }
    qDebug("clientSock Thread = %p", clientSock->thread());

    connId.setLocalData(new QString(id.arg(clientSock->peerAddress().toString())
                                      .arg(clientSock->peerPort())));

    qDebug("accepting new connection from %s: %d", 
            qPrintable(clientSock->peerAddress().toString()),
            clientSock->peerPort());
    inStream = new google::protobuf::io::CopyingInputStreamAdaptor(
                            new PbQtInputStream(clientSock));
    inStream->SetOwnsCopyingStream(true);
    outStream = new google::protobuf::io::CopyingOutputStreamAdaptor(
                            new PbQtOutputStream(clientSock));
    outStream->SetOwnsCopyingStream(true);

    connect(clientSock, SIGNAL(readyRead()), 
        this, SLOT(on_clientSock_dataAvail()));
    connect(clientSock, SIGNAL(disconnected()), 
        this, SLOT(on_clientSock_disconnected()));
    connect(clientSock, &QAbstractSocket::errorOccurred,
        this, &RpcConnection::on_clientSock_error);
}

void RpcConnection::writeHeader(char* header, quint16 type, quint16 method, 
                                quint32 length)
{
    *((quint16*)(header+0)) = qToBigEndian(type);
    *((quint16*)(header+2)) = qToBigEndian(method);
    *((quint32*)(header+4)) = qToBigEndian(length);
}

void RpcConnection::sendRpcReply(
        const ::google::protobuf::MethodDescriptor *method,
        PbRpcController *controller)
{
    google::protobuf::Message *response = controller->response();
    QIODevice *blob;
    char msgBuf[PB_HDR_SIZE];
    char* const msg = &msgBuf[0];
    int len;
    qint64 blobLen;

    // The length of a blob is declared in 32 bits: a larger one fails the call
    // (an error reply) instead of being sent truncated
    // The size is read once: the same value is checked, declared and copied
    blob = controller->binaryBlob();
    blobLen = blob ? blob->size() : 0;
    if (blob && !controller->Failed() && !rpcBlobLengthAcceptable(blobLen))
        controller->SetFailed(QString("Binary blob too large to send "
                    "(%1 bytes; limit %2 bytes)")
                .arg(blobLen).arg(kMaxRpcBlobLen));

    if (controller->Failed())
    {
        QByteArray err = controller->ErrorString().toUtf8();

        qWarning("rpc failed (%s)", qPrintable(controller->ErrorString()));
        len = err.size();
        writeHeader(msg, PB_MSG_TYPE_ERROR, pendingMethodId, len);
        clientSock->write(msg, PB_HDR_SIZE);
        clientSock->write(err.constData(), len);

        goto _exit;
    }

    if (blob)
    {
        qDebug("is binary blob of len %lld", qlonglong(blobLen));

        writeHeader(msg, PB_MSG_TYPE_BINBLOB, pendingMethodId, quint32(blobLen));
        clientSock->write(msg, PB_HDR_SIZE);

        // Exactly the declared length; if that cannot be sent the frame is
        // broken, so the connection is closed rather than left misaligned
        const qint64 sent = rpcCopyBlobBody(blob, clientSock, blobLen);
        if (sent != blobLen)
        {
            qWarning("%s: sent %lld of %lld blob bytes, closing connection",
                     __FUNCTION__, qlonglong(sent), qlonglong(blobLen));
            controller->TriggerDisconnect();
        }

        goto _exit;
    }

    if (!response->IsInitialized())
    {
        qWarning("response missing required fields!! <----");
        qDebug("response = \n%s"
               "missing = \n%s---->",
                response->DebugString().c_str(),
                response->InitializationErrorString().c_str());
        qFatal("exiting");
        goto _exit;
    }

    len = int(response->ByteSizeLong());
    writeHeader(msg, PB_MSG_TYPE_RESPONSE, pendingMethodId, len);

    // Avoid printing stats since it happens once every couple of seconds
    if (pendingMethodId != 13)
    {
        qDebug("Server(%s): sending %d bytes to client <----",
            __FUNCTION__, len + PB_HDR_SIZE);
        BUFDUMP(msg, 8);
        qDebug("method = %d:%s\nresp = %s\n%s---->",
            pendingMethodId, method ? std::string(method->name()).c_str() : "",
            method ? std::string(method->output_type()->name()).c_str() : "",
            response->DebugString().c_str());
    }

    clientSock->write(msg, PB_HDR_SIZE);
    (void)response->SerializeToZeroCopyStream(outStream);
    (void)outStream->Flush();

    if (pendingMethodId == 15) {
        // A refused client (the reply closes the connection) never gets
        // past the gate, even if it sent more requests before the close
        isCompatCheckDone = !controller->Disconnect();
        isNotifEnabled = controller->NotifEnabled();
    }

_exit:
    if (controller->Disconnect()) {
        if (pendingMethodId == 15) {
            // Why the version check refused the client: the error or the
            // note of the reply (never the request: it holds the token)
            QString reason;
            if (controller->Failed())
                reason = controller->ErrorString();
            else {
                const google::protobuf::FieldDescriptor *notes =
                    response->GetDescriptor()->FindFieldByName("notes");
                if (notes && notes->cpp_type() ==
                        google::protobuf::FieldDescriptor::CPPTYPE_STRING
                        && !notes->is_repeated())
                    reason = QString::fromStdString(
                        response->GetReflection()->GetString(*response,
                                                              notes));
            }
            fprintf(stderr, "Client %s:%d refused at the version check: %s\n",
                    qPrintable(clientSock->peerAddress().toString()),
                    clientSock->peerPort(), qPrintable(reason));
            fflush(stderr);
        }
        clientSock->disconnectFromHost();
    }

    delete controller;
    isPending = false;
}

void RpcConnection::sendNotification(int notifType,
        SharedProtobufMessage notifData)
{
    char msgBuf[PB_HDR_SIZE];
    char* const msg = &msgBuf[0];
    int len;

    if (!isCompatCheckDone)
        return;

    if (!isNotifEnabled)
        return;

    if (!notifData->IsInitialized())
    {
        qWarning("notification missing required fields!! <----");
        qDebug("notif = \n%s"
               "missing = \n%s---->",
                notifData->DebugString().c_str(),
                notifData->InitializationErrorString().c_str());
        qFatal("exiting");
        return;
    }

    len = int(notifData->ByteSizeLong());
    writeHeader(msg, PB_MSG_TYPE_NOTIFY, notifType, len);

    qDebug("Server(%s): sending %d bytes to client <----",
        __FUNCTION__, len + PB_HDR_SIZE);
    BUFDUMP(msg, 8);
    qDebug("notif = %d\ndata = \n%s---->", 
        notifType, notifData->DebugString().c_str());

    clientSock->write(msg, PB_HDR_SIZE);
    (void)notifData->SerializeToZeroCopyStream(outStream);
    (void)outStream->Flush();
}

void RpcConnection::on_clientSock_disconnected()
{
    qDebug("connection closed from %s: %d",
            qPrintable(clientSock->peerAddress().toString()),
            clientSock->peerPort());

    deleteLater();
    emit closed();
}

void RpcConnection::on_clientSock_error(QAbstractSocket::SocketError socketError)
{
    qDebug("%s (%d)", qPrintable(clientSock->errorString()), socketError);
}

void RpcConnection::on_clientSock_dataAvail()
{
    uchar    msg[PB_HDR_SIZE];
    int      msgLen;
    quint16 type, method;
    quint32 len;
    const ::google::protobuf::MethodDescriptor    *methodDesc = nullptr;
    ::google::protobuf::Message    *req, *resp;
    PbRpcController *controller;
    QString error;
    bool disconnect = false;

    // After a reply that disconnects (msg too large, version check pending)
    // the socket is closing, but the rejected header is still in its buffer
    // (it was only peeked): don't process it again on another readyRead
    if (clientSock->state() != QAbstractSocket::ConnectedState)
        return;

    // Do we have enough bytes for a msg header?
    // If yes, peek into the header and get msg length
    if (clientSock->bytesAvailable() < PB_HDR_SIZE)
        return;

    msgLen = clientSock->peek((char*)msg, PB_HDR_SIZE);
    if (msgLen != PB_HDR_SIZE) {
        qWarning("asked to peek %d bytes, was given only %d bytes",
                PB_HDR_SIZE, msgLen);
        return;
    }

    len = qFromBigEndian<quint32>(&msg[4]);

    // The length comes from an unauthenticated peer: reject a msg that is too
    // large now, without waiting for (and buffering) its body. The body has
    // not been read, so we cannot skip it (not _error_exit): the error reply
    // disconnects instead
    if (!rpcMessageLengthAcceptable(len, isCompatCheckDone)) {
        const quint32 limit = rpcMaxMessageLength(isCompatCheckDone);
        method = qFromBigEndian<quint16>(&msg[2]);
        qWarning("server(%s): RPC message too large (%u bytes; limit %u bytes)"
                 ", closing connection", __FUNCTION__, len, limit);
        error = QString("RPC message too large (%1 bytes; limit %2 bytes)")
                    .arg(len).arg(limit);
        disconnect = true;
        goto _error_exit2;
    }

    // Is the full msg available to read? If not, wait till such time
    // (64 bit: PB_HDR_SIZE+len must not wrap around)
    if (clientSock->bytesAvailable() < (qint64(PB_HDR_SIZE) + len))
        return;

    msgLen = clientSock->read((char*)msg, PB_HDR_SIZE);
    Q_ASSERT(msgLen == PB_HDR_SIZE);

    type = qFromBigEndian<quint16>(&msg[0]);
    method = qFromBigEndian<quint16>(&msg[2]);
    len = qFromBigEndian<quint32>(&msg[4]);
    //qDebug("type = %d, method = %d, len = %d", type, method, len);

    if (type != PB_MSG_TYPE_REQUEST)
    {
        qDebug("server(%s): unexpected msg type %d (expected %d)", __FUNCTION__,
            type, PB_MSG_TYPE_REQUEST);
        error = QString("unexpected msg type %1; expected %2")
                .arg(type).arg(PB_MSG_TYPE_REQUEST);
        goto _error_exit;
    }

    // If RPC is not checkVersion, ensure compat check is already done
    if (!isCompatCheckDone && method != 15) {
        qDebug("server(%s): version compatibility check pending", 
                __FUNCTION__);
        error = "version compatibility check pending";
        disconnect = true;
        goto _error_exit;
    }

    if (method >= service->GetDescriptor()->method_count())
    {
        qDebug("server(%s): invalid method id %d", __FUNCTION__, method);
        error = QString("invalid RPC method %1").arg(method);
        goto _error_exit;
    }

    methodDesc = service->GetDescriptor()->method(method);
    if (!methodDesc)
    {
        qDebug("server(%s): invalid method id %d", __FUNCTION__, method);
        error = QString("invalid RPC method %1").arg(method);
        goto _error_exit;
    }

    if (isPending)
    {
        qDebug("server(%s): rpc pending, try again", __FUNCTION__);
        error = QString("RPC %1() is pending; only one RPC allowed at a time; "
                        "try again!").arg(QString::fromUtf8(
                            service->GetDescriptor()->method(
                                pendingMethodId)->name()));
        goto _error_exit;
    }

    pendingMethodId = method;
    isPending = true;

    req = service->GetRequestPrototype(methodDesc).New();
    resp = service->GetResponsePrototype(methodDesc).New();

    if (len) {
        // len is bounded by kMaxRpcMsgLen (checked above): fits an int
        bool ok = req->ParseFromBoundedZeroCopyStream(inStream, int(len));
        if (!ok)
            qWarning("ParseFromBoundedZeroCopyStream fail "
                     "for method %d:%s and len %d",
                     method, std::string(methodDesc->name()).c_str(),len);
    }

    if (!req->IsInitialized())
    {
        qWarning("Missing required fields in request <----");
        qDebug("method = %d:%s\n"
               "req = %s\n%s"
               "missing = \n%s----->",
                method, std::string(methodDesc->name()).c_str(),
                std::string(methodDesc->input_type()->name()).c_str(),
                rpcRedactedDebugString(*req).c_str(),
                req->InitializationErrorString().c_str());
        error = QString("RPC %1() missing required fields in request - %2")
                    .arg(QString::fromUtf8(
                                service->GetDescriptor()->method(
                                    pendingMethodId)->name()),
                        QString(req->InitializationErrorString().c_str()));
        delete req;
        delete resp;

        goto _error_exit2;
    }
    
    if (method != 13) {
        qDebug("Server(%s): successfully received/parsed msg <----", __FUNCTION__);
        qDebug("method = %d:%s\n"
               "req = %s\n%s---->",
                method, std::string(methodDesc->name()).c_str(),
                std::string(methodDesc->input_type()->name()).c_str(),
                rpcRedactedDebugString(*req).c_str());
    }

    controller = new PbRpcController(req, resp);

    //qDebug("before service->callmethod()");

    service->CallMethod(methodDesc, controller, req, resp,
        google::protobuf::NewCallback(this, &RpcConnection::sendRpcReply, 
                                      methodDesc, controller));

    return;

_error_exit:
    (void)inStream->Skip(len);
_error_exit2:
    qDebug("server(%s): return error %s for msg from client", __FUNCTION__,
            qPrintable(error));
    pendingMethodId = method;
    isPending = true;
    controller = new PbRpcController(NULL, NULL);
    controller->SetFailed(error);
    if (disconnect)
        controller->TriggerDisconnect();
    sendRpcReply(methodDesc, controller);
    return;
}

void RpcConnection::connIdMsgHandler(QtMsgType /*type*/,
        const QMessageLogContext &/*context*/, const QString &msg)
{
    if (connId.hasLocalData()) {
        QString newMsg(*connId.localData());
        newMsg.append(msg);
        newMsg.replace(QChar('\n'), QString("\n").append(*connId.localData()));
        fprintf(stderr, "%s\n", qPrintable(newMsg));
        fflush(stderr);
        return;
    }

    fprintf(stderr, "%s\n", qPrintable(msg));
    fflush(stderr);
}
