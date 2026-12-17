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

#include "pbrpcchannel.h"
#include "pbqtio.h"
#include "rpcmsglimit.h"
#include "rpctoken.h"

#include <QtGlobal>
#include <qendian.h>

#include <memory>

PbRpcChannel::PbRpcChannel(QString serverName, quint16 port,
                           const ::google::protobuf::Message &notifProto)
    : notifPrototype(notifProto)
{
    isPending = false;
    pendingMethodId = -1;    // don't care as long as isPending is false

    method = NULL;
    controller = NULL;
    done = NULL;
    response = NULL;

    mServerHost = serverName;
    mServerPort = port;
    mpSocket = new QTcpSocket(this);

    outStream = new google::protobuf::io::CopyingOutputStreamAdaptor(
            new PbQtOutputStream(mpSocket));
    outStream->SetOwnsCopyingStream(true);

    // FIXME: Not quite sure why this ain't working!
    // QMetaObject::connectSlotsByName(this);

    connect(mpSocket, SIGNAL(connected()),
        this, SLOT(on_mpSocket_connected()));
    connect(mpSocket, SIGNAL(disconnected()),
        this, SLOT(on_mpSocket_disconnected()));
    connect(mpSocket, SIGNAL(stateChanged(QAbstractSocket::SocketState)),
        this, SLOT(on_mpSocket_stateChanged(QAbstractSocket::SocketState)));
    connect(mpSocket, &QAbstractSocket::errorOccurred,
        this, &PbRpcChannel::on_mpSocket_error);

    connect(mpSocket, SIGNAL(readyRead()),
        this, SLOT(on_mpSocket_readyRead()));
    connect(mpSocket, &QAbstractSocket::bytesWritten,
        this, &PbRpcChannel::on_mpSocket_bytesWritten);

    callTimer_ = new QTimer(this);
    callTimer_->setSingleShot(true);
    connect(callTimer_, &QTimer::timeout,
        this, &PbRpcChannel::on_callTimer_timeout);
}

PbRpcChannel::~PbRpcChannel()
{
    // The socket may emit disconnected() while it is deleted: the slot must
    // not run on streams that are already gone
    mpSocket->disconnect(this);
    delete outStream;
    delete mpSocket;
}

void PbRpcChannel::setCallTimeout(int msecs)
{
    callTimeoutMs_ = qMax(0, msecs);
    if (callTimeoutMs_ == 0)
        callTimer_->stop();
}

// Progress of the pending call (a byte written or read): the timer runs
// again from zero
void PbRpcChannel::restartCallTimer()
{
    if (isPending && callTimeoutMs_ > 0)
        callTimer_->start(callTimeoutMs_);
}

// There's no way to reset a stream adaptor, so we delete-create
void PbRpcChannel::resetStreams()
{
    delete outStream;
    outStream = new google::protobuf::io::CopyingOutputStreamAdaptor(
                    new PbQtOutputStream(mpSocket));
    outStream->SetOwnsCopyingStream(true);
}

// Nothing of a connection (the call in flight, the queue, the bytes of a
// message half received) may survive into the next one. Safe to call twice.
void PbRpcChannel::resetConnectionState()
{
    connectionResets_++;
    callTimer_->stop();

    pendingMethodId = -1;
    method = NULL;
    controller = NULL;
    done = NULL;
    response = NULL;
    isPending = false;
    parsing = false;
    pendingCallList.clear();

    cumLen = 0;
    type = 0;
    methodId = 0;
    len = 0;

    resetStreams();
}

// Data we cannot make sense of: report it and drop the connection
void PbRpcChannel::abortBadData()
{
    qWarning("aborting %s:%u", qPrintable(mServerHost), mServerPort);
    // emit a error for user reporting; we are not a SSL socket,
    // so we overload a SSL error to indicate abort
    emit error(QAbstractSocket::SslInvalidUserDataError);
    mpSocket->abort();

    // Normally on_mpSocket_disconnected() has done it already
    resetConnectionState();
}

void PbRpcChannel::establish()
{
    qDebug("In %s", __FUNCTION__);

    mpSocket->connectToHost(mServerHost, mServerPort);
}

void PbRpcChannel::establish(QString serverName, quint16 port)
{
    mServerHost = serverName;
    mServerPort = port;
    establish();
}

void PbRpcChannel::tearDown()
{
    qDebug("In %s", __FUNCTION__);

    mpSocket->disconnectFromHost();
}

void PbRpcChannel::CallMethod(
    const ::google::protobuf::MethodDescriptor *method,
    ::google::protobuf::RpcController *controller,
    const ::google::protobuf::Message *req,
    ::google::protobuf::Message *response,
    ::google::protobuf::Closure* done)
{
    char* msg = (char*) &sendBuffer_[0];
    int     len;
    bool    ret;

    // Nothing can be sent (and no reply will ever come) without a connection;
    // leaving the call pending would block the channel for good
    if (mpSocket->state() != QAbstractSocket::ConnectedState)
    {
        qWarning("RpcChannel: method %s called while not connected",
                std::string(method->name()).c_str());
        controller->SetFailed("Not connected to drone");
        done->Run();
        return;
    }

    if (isPending)
    {
        if (pendingCallList.size() >= kMaxPendingRpcCalls)
        {
            qWarning("RpcChannel: %d calls already waiting for drone; "
                    "dropping method %s", int(pendingCallList.size()),
                    std::string(method->name()).c_str());
            controller->SetFailed(QString("Call not sent: %1 calls are "
                    "already waiting for drone")
                    .arg(pendingCallList.size()).toStdString());
            done->Run();
            return;
        }

        RpcCall call;
        qDebug("RpcChannel: queueing rpc since method %d is pending;<----\n "
                "queued method = %d:%s\n"
                "queued message = \n%s\n---->", 
                pendingMethodId, method->index(), std::string(method->name()).c_str(),
                rpcRedactedDebugString(*req).c_str());

        call.method = method;
        call.controller = controller;
        call.request = req;
        call.response = response;
        call.done = done;

        pendingCallList.append(call);
	qDebug("pendingCallList size = %lld", qlonglong(pendingCallList.size()));

        return;
    }

    if (!req->IsInitialized())
    {
        qWarning("RpcChannel: missing required fields in request <----");
        qDebug("req = %s\n%s", std::string(method->input_type()->name()).c_str(),
                rpcRedactedDebugString(*req).c_str());
        qDebug("error = \n%s\n--->", req->InitializationErrorString().c_str());

        controller->SetFailed("Required fields missing");
        done->Run();
        return;
    }

    pendingMethodId = method->index();
    this->method=method;
    this->controller=controller;
    this->done=done;
    this->response=response;
    isPending = true;

    len = int(req->ByteSizeLong());
    *((quint16*)(msg+0)) = qToBigEndian(quint16(PB_MSG_TYPE_REQUEST)); // type
    *((quint16*)(msg+2)) = qToBigEndian(quint16(method->index())); // method id
    *((quint32*)(msg+4)) = qToBigEndian(quint32(len)); // len

    // Avoid printing stats since it happens every couple of seconds
    if (pendingMethodId != 13)
    {
        qDebug("client(%s) sending %d bytes <----", __FUNCTION__, 
                PB_HDR_SIZE + len);
        BUFDUMP(msg, PB_HDR_SIZE);
        qDebug("method = %d:%s\n req = %s\n%s\n---->",
                method->index(), std::string(method->name()).c_str(),
                std::string(method->input_type()->name()).c_str(),
                rpcRedactedDebugString(*req).c_str());
    }

    mpSocket->write(msg, PB_HDR_SIZE);
    ret = req->SerializeToZeroCopyStream(outStream);
    if (!ret)
        qWarning("RpcChannel: failed to write request of method %d",
                pendingMethodId);
    (void)outStream->Flush();

    // From now on drone has to keep advancing on this call
    if (callTimeoutMs_ > 0)
        callTimer_->start(callTimeoutMs_);
}

// Checks the header just read, before waiting for the body. Anything that
// makes no sense drops the connection (and returns false).
bool PbRpcChannel::headerAcceptable()
{
    //BUFDUMP(msg, PB_HDR_SIZE);
    //qDebug("type = %hu, method = %hu, len = %u", type, methodId, len);

    // Only these types can come from drone; anything else would make us wait
    // for a body of up to 4 GiB
    if (type != PB_MSG_TYPE_RESPONSE && type != PB_MSG_TYPE_BINBLOB
            && type != PB_MSG_TYPE_ERROR && type != PB_MSG_TYPE_NOTIFY)
    {
        qWarning("%s: unexpected type %d", Q_FUNC_INFO, type);
        abortBadData();
        return false;
    }

    // Whatever drone declares, we never accumulate more than the limit
    // (a binary blob goes to the device of the controller, not to memory)
    if ((type == PB_MSG_TYPE_RESPONSE || type == PB_MSG_TYPE_ERROR
                || type == PB_MSG_TYPE_NOTIFY)
            && !rpcMessageLengthAcceptable(len, true))
    {
        qWarning("RPC message from %s:%u too large (%u bytes; limit %u "
                "bytes)", qPrintable(mServerHost), mServerPort, len,
                kMaxRpcMsgLen);
        abortBadData();
        return false;
    }

    // A response, an error or a binary blob only make sense as the answer to
    // the call in flight
    if (type != PB_MSG_TYPE_NOTIFY
            && (!isPending || pendingMethodId != methodId))
    {
        qWarning("unexpected message type %d for method %d (pending = %d)",
                type, methodId, isPending ? pendingMethodId : -1);
        abortBadData();
        return false;
    }

    // ... and a blob needs a device to go to
    if (type == PB_MSG_TYPE_BINBLOB
            && static_cast<PbRpcController*>(controller)->binaryBlob() == NULL)
    {
        qWarning("binary blob for method %d, which has no device to "
                "receive it", methodId);
        abortBadData();
        return false;
    }

    return true;
}

// Writes the body of a binary blob to the device of the call, as it arrives.
// Returns true when the whole body is in.
bool PbRpcChannel::receiveBlobBody()
{
    // The header check made sure of a pending call with a blob
    QIODevice *blob = static_cast<PbRpcController*>(controller)->binaryBlob();

    while (cumLen < len)
    {
        qint64 avail = mpSocket->bytesAvailable();
        if (avail <= 0)
            return false;

        qint64 n = qMin(qMin(avail, qint64(len - cumLen)), qint64(64 * 1024));
        QByteArray chunk = mpSocket->read(n);
        if (chunk.isEmpty())
            return false;

        // A write that fails fails the call, once; the rest of the blob is
        // still read, so that the next message starts where it should
        if (!static_cast<PbRpcController*>(controller)->Failed()
                && blob->write(chunk) != chunk.size())
        {
            static_cast<PbRpcController*>(controller)->SetFailed(
                QString("Failed to write the data received from drone: %1")
                    .arg(blob->errorString()));
        }
        cumLen += quint64(chunk.size());
        //qDebug("%s: bin blob rcvd %d/%llu/%u", Q_FUNC_INFO, chunk.size(), cumLen, len);
    }

    qDebug("%s: bin blob rcvd %llu/%u", Q_FUNC_INFO, cumLen, len);
    return true;
}

// The body of a response, an error or a notification has arrived entire.
// Returns true if the message completes the call in flight.
bool PbRpcChannel::handleBody(const QByteArray &body)
{
    switch (type)
    {
        case PB_MSG_TYPE_RESPONSE:
        {
            // The header check made sure of a pending call for this method
            bool ok = (len == 0) || response->ParsePartialFromArray(
                                        body.constData(), int(len));
            if (!ok)
            {
                qWarning("RpcChannel: malformed response for method %d",
                        methodId);
                controller->SetFailed("Malformed reply from drone");
                return true;
            }

            // Avoid printing stats
            if (methodId != 13)
            {
                qDebug("client(%s): Received Msg <---- ", __FUNCTION__);
                qDebug("method = %d:%s\nresp = %s\n%s\n---->",
                        methodId, std::string(this->method->name()).c_str(),
                        std::string(this->method->output_type()->name()).c_str(),
                        response->DebugString().c_str());
            }

            if (!response->IsInitialized())
            {
                qWarning("RpcChannel: missing required fields in response <----");
                qDebug("resp = %s\n%s",
                        std::string(this->method->output_type()->name()).c_str(),
                        response->DebugString().c_str());
                qDebug("error = \n%s\n--->",
                        response->InitializationErrorString().c_str());

                controller->SetFailed("Required fields missing");
            }
            return true;
        }

        case PB_MSG_TYPE_ERROR:
            // The header check made sure of a pending call for this method
            static_cast<PbRpcController*>(controller)->SetFailed(
                    QString::fromUtf8(body));
            return true;

        case PB_MSG_TYPE_NOTIFY:
        {
            std::unique_ptr< ::google::protobuf::Message> notif(
                    notifPrototype.New());
            if (!notif)
            {
                qWarning("failed to alloc notify");
                return false;
            }

            if (len && !notif->ParsePartialFromArray(body.constData(),
                                                     int(len)))
            {
                qWarning("RpcChannel: malformed notify (type %d); dropped",
                        methodId);
                return false;
            }

            qDebug("client(%s): Received Notif Msg <---- ", __FUNCTION__);
            qDebug("type = %d\nnotif = \n%s\n---->",
                    methodId, notif->DebugString().c_str());

            if (!notif->IsInitialized())
            {
                qWarning("RpcChannel: missing required fields in notify <----");
                qDebug("notify = \n%s", notif->DebugString().c_str());
                qDebug("error = \n%s\n--->",
                        notif->InitializationErrorString().c_str());
            }
            else
                emit notification(methodId, notif.get());

            return false;
        }
    }

    return false;
}

// The answer to the call in flight is complete: report it and go on with the
// next call of the queue
void PbRpcChannel::finishCall()
{
    // done may send the next call: the timer of this one is over
    callTimer_->stop();

    const quint64 resets = connectionResets_;
    done->Run();

    // A modal dialog inside done() runs the event loop: the connection may
    // have dropped and come back with a new call already sent. That state
    // (and that queue) belongs to the new connection: leave it alone.
    if (connectionResets_ != resets)
        return;

    pendingMethodId = -1;
    this->method = NULL;
    controller = NULL;
    done = NULL;
    response = NULL;
    isPending = false;

    if (pendingCallList.size())
    {
        RpcCall call = pendingCallList.takeFirst();
        qDebug("RpcChannel: executing queued method <----\n"
               "method = %d:%s\n"
               "req = %s\n%s\n---->",
                call.method->index(), std::string(call.method->name()).c_str(),
                std::string(call.method->input_type()->name()).c_str(),
                rpcRedactedDebugString(*call.request).c_str());
        CallMethod(call.method, call.controller, call.request, call.response,
                call.done);
    }
}

// Reads whole messages as long as the data lasts. What is left of a message
// stays in the socket until the rest arrives (a header split across two
// reads, a body in pieces).
void PbRpcChannel::on_mpSocket_readyRead()
{
    // drone is making progress on the call
    restartCallTimer();

    // A done() or a notification slot may close the connection: look again
    // after each message
    while (mpSocket->state() == QAbstractSocket::ConnectedState)
    {
        if (!parsing)
        {
            // Do we have an entire header? If not, we'll wait ...
            if (mpSocket->bytesAvailable() < PB_HDR_SIZE)
                return;

            uchar hdr[PB_HDR_SIZE];
            if (mpSocket->read(reinterpret_cast<char*>(hdr), PB_HDR_SIZE)
                    != PB_HDR_SIZE)
            {
                qWarning("RpcChannel: failed to read the message header");
                abortBadData();
                return;
            }

            type = qFromBigEndian<quint16>(hdr+0);
            methodId = qFromBigEndian<quint16>(hdr+2);
            len = qFromBigEndian<quint32>(hdr+4);

            if (!headerAcceptable())
                return;

            parsing = true;
            cumLen = 0;
        }

        bool endsCall;

        if (type == PB_MSG_TYPE_BINBLOB)
        {
            if (!receiveBlobBody())
                return;
            endsCall = true;
        }
        else
        {
            // Not more than kMaxRpcMsgLen (header check): it waits in the
            // buffer of the socket until it is all here
            if (mpSocket->bytesAvailable() < qint64(len))
                return;

            QByteArray body;
            if (len)
            {
                body = mpSocket->read(len);
                if (quint32(body.size()) != len)
                {
                    qWarning("RpcChannel: failed to read the message body");
                    abortBadData();
                    return;
                }
            }
            parsing = false;
            endsCall = handleBody(body);
        }

        parsing = false;
        cumLen = 0;
        if (endsCall)
            finishCall();
    }
}

void PbRpcChannel::on_mpSocket_stateChanged(
    QAbstractSocket::SocketState socketState)
{
    qDebug("In %s", __FUNCTION__);
    emit stateChanged(socketState);
}

void PbRpcChannel::on_mpSocket_connected()
{
    qDebug("In %s", __FUNCTION__);
    emit connected(); 
}

void PbRpcChannel::on_mpSocket_disconnected()
{
    qDebug("In %s", __FUNCTION__);

    // This can run inside on_mpSocket_readyRead() (abort of bad data, or a
    // done that calls tearDown()), which uses only the members afterwards
    resetConnectionState();

    emit disconnected();
}

void PbRpcChannel::on_mpSocket_bytesWritten()
{
    // A big request on a slow link keeps advancing
    restartCallTimer();
}

void PbRpcChannel::on_callTimer_timeout()
{
    if (!isPending)
        return;

    qWarning("RpcChannel: no progress on method %d:%s from %s:%u in %d ms; "
            "aborting", pendingMethodId,
            method ? std::string(method->name()).c_str() : "?",
            qPrintable(mServerHost), mServerPort, callTimeoutMs_);

    // Not error(): that one is for bad data and stops the reconnection
    emit callTimedOut(pendingMethodId);
    mpSocket->abort();

    // abort() emits no disconnected() if the socket was not connected
    resetConnectionState();
}

void PbRpcChannel::on_mpSocket_error(QAbstractSocket::SocketError socketError)
{
    qDebug("In %s", __FUNCTION__);
    emit error(socketError);
}

