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
#include "rpcframe.h"
#include "rpcmsglimit.h"
#include "rpctoken.h"

#include <google/protobuf/message.h>
#include <google/protobuf/descriptor.h>
#include <google/protobuf/service.h>
#include <google/protobuf/io/zero_copy_stream_impl.h>

#include <QDateTime>
#include <QHostAddress>
#include <QMetaObject>
#include <QSslSocket>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QThreadStorage>
#include <QtGlobal>
#include <qendian.h>

#include <stdio.h>
#include <stdlib.h>

static QThreadStorage<QString*> connId;

// 'rpc_features' of a reply, by reflection (as 'notes' is read below): 0 if it
// has none
static quint32 rpcFeaturesOf(const google::protobuf::Message &m)
{
    using google::protobuf::FieldDescriptor;
    const FieldDescriptor *f = m.GetDescriptor()->FindFieldByName("rpc_features");
    if (!f || f->is_repeated()
            || f->cpp_type() != FieldDescriptor::CPPTYPE_UINT32)
        return 0;
    const google::protobuf::Reflection *r = m.GetReflection();
    return r->HasField(m, f) ? r->GetUInt32(m, f) : 0;
}

RpcConnection::RpcConnection(qintptr socketDescriptor,
                             ::google::protobuf::Service *service,
                             int versionCheckMs,
                             RpcTlsMode tlsMode,
                             const QSslConfiguration &tlsConfig,
                             int tlsHandshakeMs,
                             quint64 connectionId)
    : socketDescriptor(socketDescriptor),
      versionCheckMs_(versionCheckMs),
      tlsMode_(tlsMode),
      tlsConfig_(tlsConfig),
      tlsHandshakeMs_(tlsHandshakeMs),
      service(service)
{
    outStream = NULL;

    isPending = false;
    pendingMethodId = -1; // don't care as long as isPending is false

    isCompatCheckDone = false;
    isNotifEnabled = true;

    peer_.connectionId = connectionId;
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

    delete outStream;

    delete clientSock;
}

void RpcConnection::start()
{
    QString id = QString("[%1:%2] ");
    clientSock = new QSslSocket;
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
    // Kept: the socket forgets them once disconnected
    peer_.address = clientSock->peerAddress().toString();
    peer_.port = clientSock->peerPort();

    qDebug("accepting new connection from %s: %d",
            qPrintable(clientSock->peerAddress().toString()),
            clientSock->peerPort());

    // A connection whose network went away while idle must not keep its place
    // until drone restarts: the system finds out (hours, by default)
    clientSock->setSocketOption(QAbstractSocket::KeepAliveOption, 1);

    // Until it passes checkVersion a connection only holds a place: it has a
    // fixed time, with or without a token or TLS, that bytes do not renew
    QTimer::singleShot(versionCheckMs_, this, [this]() {
        if (isCompatCheckDone)
            return;
        fprintf(stderr, "Client %s:%d did not pass the version check in %d ms: "
                "closing the connection\n",
                qPrintable(clientSock->peerAddress().toString()),
                clientSock->peerPort(), versionCheckMs_);
        fflush(stderr);
        dropConnection();
    });

    // A client that sends requests and does not take the replies must not make
    // us read them all: what does not fit stays in the kernel, and TCP slows
    // the client down (serveRequests() adds the same for the replies)
    clientSock->setReadBufferSize(qint64(kRpcHeaderSizeV2) + kMaxRpcMsgLen);

    outStream = new google::protobuf::io::CopyingOutputStreamAdaptor(
                            new PbQtOutputStream(clientSock));
    outStream->SetOwnsCopyingStream(true);

    connect(clientSock, SIGNAL(readyRead()), 
        this, SLOT(on_clientSock_dataAvail()));
    connect(clientSock, &QAbstractSocket::bytesWritten,
        this, &RpcConnection::on_clientSock_bytesWritten);
    connect(clientSock, SIGNAL(disconnected()), 
        this, SLOT(on_clientSock_disconnected()));
    connect(clientSock, &QAbstractSocket::errorOccurred,
        this, &RpcConnection::on_clientSock_error);

    if (tlsMode_ != RpcTlsMode::Off) {
        // Encrypted bytes that are not out yet are replies too
        connect(clientSock, &QSslSocket::encryptedBytesWritten,
            this, &RpcConnection::on_clientSock_bytesWritten);
        connect(clientSock, &QSslSocket::encrypted,
            this, &RpcConnection::on_clientSock_encrypted);
        connect(clientSock, &QSslSocket::sslErrors, this,
            [this](const QList<QSslError> &errors) {
                // A client certificate is not asked for: any error is a
                // failed handshake
                QStringList texts;
                for (const QSslError &e : errors)
                    texts << e.errorString();
                fprintf(stderr, "Client %s:%d TLS handshake failed: %s\n",
                        qPrintable(clientSock->peerAddress().toString()),
                        clientSock->peerPort(),
                        qPrintable(texts.join("; ")));
                fflush(stderr);
                dropConnection();
            });

        handshakeTimer_ = new QTimer(this);
        handshakeTimer_->setSingleShot(true);
        connect(handshakeTimer_, &QTimer::timeout,
            this, &RpcConnection::on_handshakeTimer_timeout);
    }
}

int RpcConnection::writeHeader(char* header, quint16 type, quint16 method,
                               quint32 length, quint32 callId)
{
    RpcHeader h;
    h.type = type;
    h.method = method;
    h.length = length;
    h.callId = callId;
    writeRpcHeader(header, framing_, h);
    return rpcHeaderSize(framing_);
}

void RpcConnection::sendRpcReply(
        const ::google::protobuf::MethodDescriptor *method,
        PbRpcController *controller)
{
    google::protobuf::Message *response = controller->response();
    QIODevice *blob;
    char msgBuf[kRpcHeaderSizeV2];
    char* const msg = &msgBuf[0];
    int len;
    int hdrLen;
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
        hdrLen = writeHeader(msg, PB_MSG_TYPE_ERROR, pendingMethodId, len,
                             pendingCallId_);
        clientSock->write(msg, hdrLen);
        clientSock->write(err.constData(), len);

        goto _exit;
    }

    if (blob)
    {
        qDebug("is binary blob of len %lld", qlonglong(blobLen));

        hdrLen = writeHeader(msg, PB_MSG_TYPE_BINBLOB, pendingMethodId,
                             quint32(blobLen), pendingCallId_);
        clientSock->write(msg, hdrLen);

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
                rpcRedactedDebugString(*response).c_str(),
                response->InitializationErrorString().c_str());
        qFatal("exiting");
        goto _exit;
    }

    len = int(response->ByteSizeLong());
    hdrLen = writeHeader(msg, PB_MSG_TYPE_RESPONSE, pendingMethodId, len,
                         pendingCallId_);

    // Avoid printing stats since it happens once every couple of seconds
    if (pendingMethodId != 13)
    {
        qDebug("Server(%s): sending %d bytes to client <----",
            __FUNCTION__, len + hdrLen);
        BUFDUMP(msg, hdrLen);
        qDebug("method = %d:%s\nresp = %s\n%s---->",
            pendingMethodId, method ? std::string(method->name()).c_str() : "",
            method ? std::string(method->output_type()->name()).c_str() : "",
            rpcRedactedDebugString(*response).c_str());
    }

    clientSock->write(msg, hdrLen);
    (void)response->SerializeToZeroCopyStream(outStream);
    (void)outStream->Flush();

    if (pendingMethodId == 15) {
        // A refused client (the reply closes the connection) never gets
        // past the gate, even if it sent more requests before the close
        const bool wasCheckDone = isCompatCheckDone;
        isCompatCheckDone = !controller->Disconnect();
        if (isCompatCheckDone && !wasCheckDone)
            emit versionChecked();
        isNotifEnabled = controller->NotifEnabled();

        // The reply above is the last frame in v1: if it accepts v2, what
        // follows (the notifications, the replies) is in v2
        if (isCompatCheckDone && (rpcFeaturesOf(*response) & kRpcFeatureCallId))
            framing_ = RpcFraming::V2;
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

    // A service that replied after CallMethod() returned: the requests that
    // waited for this reply can go on
    if (!serving_)
        QMetaObject::invokeMethod(this, &RpcConnection::serveRequests,
                                  Qt::QueuedConnection);
}

void RpcConnection::sendNotification(int notifType,
        SharedProtobufMessage notifData)
{
    char msgBuf[kRpcHeaderSizeV2];
    char* const msg = &msgBuf[0];
    int len;
    int hdrLen;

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
    hdrLen = writeHeader(msg, PB_MSG_TYPE_NOTIFY, notifType, len, 0);

    qDebug("Server(%s): sending %d bytes to client <----",
        __FUNCTION__, len + hdrLen);
    BUFDUMP(msg, hdrLen);
    qDebug("notif = %d\ndata = \n%s---->", 
        notifType, notifData->DebugString().c_str());

    clientSock->write(msg, hdrLen);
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

    // A handshake that fails: said on stderr, and the connection closes
    if (tlsStarted_ && !tlsEncrypted_) {
        fprintf(stderr, "Client %s:%d TLS handshake failed: %s\n",
                qPrintable(clientSock->peerAddress().toString()),
                clientSock->peerPort(), qPrintable(clientSock->errorString()));
        fflush(stderr);
        dropConnection();
    }
}

void RpcConnection::on_clientSock_encrypted()
{
    tlsEncrypted_ = true;
    handshakeTimer_->stop();
    qDebug("TLS connection with %s: %d, protocol %d",
            qPrintable(clientSock->peerAddress().toString()),
            clientSock->peerPort(), int(clientSock->sessionProtocol()));
}

void RpcConnection::on_handshakeTimer_timeout()
{
    if (tlsEncrypted_)
        return;

    fprintf(stderr, "Client %s:%d TLS handshake did not end in %d ms: closing "
            "the connection\n", qPrintable(clientSock->peerAddress().toString()),
            clientSock->peerPort(), tlsHandshakeMs_);
    fflush(stderr);
    dropConnection();
}

// Looked at here, in the thread of the connection: the server may not know yet
// that it has passed
void RpcConnection::onPlaceNeeded(quint64 connectionId)
{
    if (connectionId == peer_.connectionId && !isCompatCheckDone)
        dropConnection();
}

// Closes now, without waiting for the client: on_clientSock_disconnected() ends
// the connection. A socket that is already down ends it here.
void RpcConnection::dropConnection()
{
    if (handshakeTimer_)
        handshakeTimer_->stop();

    if (clientSock->state() != QAbstractSocket::UnconnectedState)
        clientSock->abort();
}

// The replies that are not on the wire. A socket that encrypts has them in two
// places: bytesToWrite() counts what is not encrypted yet, and
// encryptedBytesToWrite() what is, in the buffer of the socket underneath.
qint64 RpcConnection::unsentBytes() const
{
    qint64 n = clientSock->bytesToWrite();
    if (clientSock->isEncrypted())
        n += clientSock->encryptedBytesToWrite();
    return n;
}

// The first byte of the connection says what it is: 0x16 starts a TLS
// handshake, and a frame of the RPC starts with 0x00 (the high byte of its
// type). Returns false to wait for that byte, or when the handshake has
// started (the requests come encrypted, later).
bool RpcConnection::decideTls()
{
    if (tlsMode_ == RpcTlsMode::Off || tlsDecided_)
        return true;

    char first;
    if (clientSock->peek(&first, 1) != 1)
        return false;
    tlsDecided_ = true;

    if (static_cast<unsigned char>(first) == 0x16) {
        startTls();
        return false;
    }

    // Clear text: serveOneRequest() refuses it where TLS is required
    tlsRequiredRefusal_ = tlsMode_ == RpcTlsMode::Required;
    return true;
}

void RpcConnection::startTls()
{
    tlsStarted_ = true;
    handshakeTimer_->start(tlsHandshakeMs_);
    clientSock->setSslConfiguration(tlsConfig_);
    clientSock->startServerEncryption();
}

void RpcConnection::on_clientSock_dataAvail()
{
    serveRequests();
}

// The replies the client has not taken yet are going out: serving can go on
void RpcConnection::on_clientSock_bytesWritten()
{
    serveRequests();
}

// Serves every complete request that is in the socket, one after the other,
// and stops when
//  - the socket is not connected (a reply that disconnects, or the client);
//  - a request is not complete: readyRead() will come with the rest;
//  - a service has not replied yet. In v1 the next request is still read, to
//    refuse it as 1.3.0 does; in v2 it waits in the socket, and the reply
//    (see sendRpcReply()) starts this again;
//  - drone holds more than kMaxUnsentReplyBytes of replies that the client
//    has not taken (bytesWritten() starts it again). Without this a client
//    that does not read could make drone's write buffer grow without limit.
void RpcConnection::serveRequests()
{
    // Writing a reply can emit bytesWritten(): the loop that is serving
    // takes care of what is left
    if (serving_)
        return;

    serving_ = true;
    while (clientSock->state() == QAbstractSocket::ConnectedState
            && decideTls()
            && unsentBytes() <= kMaxUnsentReplyBytes
            && (framing_ == RpcFraming::V1 || !isPending)
            && serveOneRequest())
        ;
    serving_ = false;
}

// Reads and serves the first request of the socket. Returns false if there is
// none (or not all of it yet), true if it has consumed one.
bool RpcConnection::serveOneRequest()
{
    char     msg[kRpcHeaderSizeV2];
    const int hdrSize = rpcHeaderSize(framing_);
    const ::google::protobuf::MethodDescriptor    *methodDesc = nullptr;
    ::google::protobuf::Message    *req, *resp;
    PbRpcController *controller;
    QString error;

    // Do we have enough bytes for a msg header?
    // If yes, peek into the header and get msg length
    if (clientSock->bytesAvailable() < hdrSize)
        return false;

    if (clientSock->peek(msg, hdrSize) != hdrSize) {
        qWarning("asked to peek %d bytes, was given less", hdrSize);
        return false;
    }

    const RpcHeader hdr = readRpcHeader(msg, framing_);
    const quint16 method = hdr.method;
    const quint32 len = hdr.length;

    // Clear text where TLS is required: the request, as far as its header
    // says, gets the error, and the connection closes
    if (tlsRequiredRefusal_) {
        // The version check prints why it refused (sendRpcReply())
        if (method != 15) {
            fprintf(stderr, "Client %s:%d refused: %s\n",
                    qPrintable(clientSock->peerAddress().toString()),
                    clientSock->peerPort(), kRpcTlsRequiredError);
            fflush(stderr);
        }
        replyError(method, hdr.callId, kRpcTlsRequiredError, true);
        return false;
    }

    // The length comes from an unauthenticated peer: reject a msg that is too
    // large now, without waiting for (and buffering) its body. The body has
    // not been read, so we cannot skip it: the error reply disconnects
    // instead. The rejected header stays in the buffer (it was only peeked),
    // but the socket is closing: serveRequests() does not come back.
    if (!rpcMessageLengthAcceptable(len, isCompatCheckDone)) {
        const quint32 limit = rpcMaxMessageLength(isCompatCheckDone);
        qWarning("server(%s): RPC message too large (%u bytes; limit %u bytes)"
                 ", closing connection", __FUNCTION__, len, limit);
        replyError(method, hdr.callId,
                   QString("RPC message too large (%1 bytes; limit %2 bytes)")
                        .arg(len).arg(limit), true);
        return false;
    }

    // Is the full msg available to read? If not, wait till such time
    // (64 bit: header+len must not wrap around)
    if (clientSock->bytesAvailable() < (qint64(hdrSize) + len))
        return false;

    // All of it, and nothing more: the next request starts right after
    clientSock->read(msg, hdrSize);
    const QByteArray body = len ? clientSock->read(len) : QByteArray();
    if (quint32(body.size()) != len) {
        qWarning("server(%s): short read of a request body", __FUNCTION__);
        replyError(method, hdr.callId, "error reading the request", true);
        return false;
    }

    if (hdr.type != PB_MSG_TYPE_REQUEST)
    {
        qDebug("server(%s): unexpected msg type %d (expected %d)", __FUNCTION__,
            hdr.type, PB_MSG_TYPE_REQUEST);
        replyError(method, hdr.callId,
                   QString("unexpected msg type %1; expected %2")
                        .arg(hdr.type).arg(PB_MSG_TYPE_REQUEST), false);
        return true;
    }

    // If RPC is not checkVersion, ensure compat check is already done
    if (!isCompatCheckDone && method != 15) {
        qDebug("server(%s): version compatibility check pending", 
                __FUNCTION__);
        replyError(method, hdr.callId, "version compatibility check pending",
                   true);
        return true;
    }

    if (method >= service->GetDescriptor()->method_count())
    {
        qDebug("server(%s): invalid method id %d", __FUNCTION__, method);
        replyError(method, hdr.callId, QString("invalid RPC method %1")
                        .arg(method), false);
        return true;
    }

    methodDesc = service->GetDescriptor()->method(method);
    if (!methodDesc)
    {
        qDebug("server(%s): invalid method id %d", __FUNCTION__, method);
        replyError(method, hdr.callId, QString("invalid RPC method %1")
                        .arg(method), false);
        return true;
    }

    // Only in v1: in v2 serveRequests() leaves this request in the socket
    // until the reply is sent. It is refused without touching the state of the
    // call that is pending.
    if (isPending)
    {
        qDebug("server(%s): rpc pending, try again", __FUNCTION__);
        replyError(method, hdr.callId,
                   QString("RPC %1() is pending; only one RPC allowed at a "
                           "time; try again!").arg(QString::fromUtf8(
                               service->GetDescriptor()->method(
                                   pendingMethodId)->name())), false);
        return true;
    }

    req = service->GetRequestPrototype(methodDesc).New();
    resp = service->GetResponsePrototype(methodDesc).New();

    if (len) {
        // len is bounded by kMaxRpcMsgLen (checked above): fits an int
        if (!req->ParseFromArray(body.constData(), int(len)))
            qWarning("ParseFromArray fail "
                     "for method %d:%s and len %d",
                     method, std::string(methodDesc->name()).c_str(), len);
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
                    .arg(QString::fromUtf8(methodDesc->name()),
                        QString(req->InitializationErrorString().c_str()));
        delete req;
        delete resp;

        replyError(method, hdr.callId, error, false);
        return true;
    }

    pendingMethodId = method;
    pendingCallId_ = hdr.callId;
    isPending = true;

    if (method != 13) {
        qDebug("Server(%s): successfully received/parsed msg <----", __FUNCTION__);
        qDebug("method = %d:%s\n"
               "req = %s\n%s---->",
                method, std::string(methodDesc->name()).c_str(),
                std::string(methodDesc->input_type()->name()).c_str(),
                rpcRedactedDebugString(*req).c_str());
    }

    controller = new PbRpcController(req, resp);
    controller->setPeer(peer_);

    //qDebug("before service->callmethod()");

    service->CallMethod(methodDesc, controller, req, resp,
        google::protobuf::NewCallback(this, &RpcConnection::sendRpcReply, 
                                      methodDesc, controller));

    return true;
}

// The reply to a request that never reached the service: an ERROR (that
// disconnects, if asked to). The call that is pending, if any, is not touched.
void RpcConnection::replyError(quint16 method, quint32 callId,
                               const QString &error, bool disconnect)
{
    qDebug("server(%s): return error %s for msg from client", __FUNCTION__,
            qPrintable(error));

    const bool wasPending = isPending;
    const int pendingMethod = pendingMethodId;
    const quint32 pendingId = pendingCallId_;

    pendingMethodId = method;
    pendingCallId_ = callId;
    isPending = true;
    PbRpcController *controller = new PbRpcController(NULL, NULL);
    controller->SetFailed(error);
    if (disconnect)
        controller->TriggerDisconnect();
    sendRpcReply(nullptr, controller);

    isPending = wasPending;
    pendingMethodId = pendingMethod;
    pendingCallId_ = pendingId;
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
