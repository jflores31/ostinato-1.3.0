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

#include <QtGlobal>
#include <qendian.h>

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

    inStream = new google::protobuf::io::CopyingInputStreamAdaptor(
            new PbQtInputStream(mpSocket));
    inStream->SetOwnsCopyingStream(true);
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
    delete inStream;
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
    delete inStream;
    inStream = new google::protobuf::io::CopyingInputStreamAdaptor(
                    new PbQtInputStream(mpSocket));
    inStream->SetOwnsCopyingStream(true);

    delete outStream;
    outStream = new google::protobuf::io::CopyingOutputStreamAdaptor(
                    new PbQtOutputStream(mpSocket));
    outStream->SetOwnsCopyingStream(true);
}

// Nothing of a connection (the call in flight, the queue, the bytes of a
// message half received) may survive into the next one. Safe to call twice.
void PbRpcChannel::resetConnectionState()
{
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
    buffer.clear();
    errorBuf.clear();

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
                method->name().c_str());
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
                    method->name().c_str());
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
                pendingMethodId, method->index(), method->name().c_str(),
                req->DebugString().c_str());

        call.method = method;
        call.controller = controller;
        call.request = req;
        call.response = response;
        call.done = done;

        pendingCallList.append(call);
	qDebug("pendingCallList size = %d", pendingCallList.size());

        return;
    }

    if (!req->IsInitialized())
    {
        qWarning("RpcChannel: missing required fields in request <----");
        qDebug("req = %s\n%s", method->input_type()->name().c_str(),
                req->DebugString().c_str());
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

    len = req->ByteSize();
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
                method->index(), method->name().c_str(),
                method->input_type()->name().c_str(),
                req->DebugString().c_str());
    }

    mpSocket->write(msg, PB_HDR_SIZE);
    ret = req->SerializeToZeroCopyStream(outStream);
    if (!ret)
        qWarning("RpcChannel: failed to write request of method %d",
                pendingMethodId);
    outStream->Flush();

    // From now on drone has to keep advancing on this call
    if (callTimeoutMs_ > 0)
        callTimer_->start(callTimeoutMs_);
}

void PbRpcChannel::on_mpSocket_readyRead()
{
    const uchar      *msg;
    int               msgLen;

    // drone is making progress on the call
    restartCallTimer();

_top:
    //qDebug("%s(entry): bytesAvail = %d", __FUNCTION__, mpSocket->bytesAvailable());

    if (!parsing)
    {
        // Do we have an entire header? If not, we'll wait ...
        if (inStream->Next((const void**)&msg, &msgLen) == false) {
            qDebug("No more data or stream error");
            goto _exit;
        }

        if (msgLen < PB_HDR_SIZE) {
            qDebug("read less than PB_HDR_SIZE bytes; putting back");
            inStream->BackUp(msgLen);
            goto _exit;
        }

        type = qFromBigEndian<quint16>(msg+0);
        methodId = qFromBigEndian<quint16>(msg+2);
        len = qFromBigEndian<quint32>(msg+4);

        if (msgLen > PB_HDR_SIZE)
            inStream->BackUp(msgLen - PB_HDR_SIZE);

        //BUFDUMP(msg, PB_HDR_SIZE);
        //qDebug("type = %hu, method = %hu, len = %u", type, method, len);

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
            goto _exit2;
        }

        // An error or a binary blob only make sense as the answer to the
        // call in flight, and a blob needs a device to go to
        if ((type == PB_MSG_TYPE_ERROR || type == PB_MSG_TYPE_BINBLOB)
                && (!isPending || pendingMethodId != methodId))
        {
            qWarning("unexpected message type %d for method %d (pending = %d)",
                    type, methodId, isPending ? pendingMethodId : -1);
            abortBadData();
            goto _exit2;
        }
        if (type == PB_MSG_TYPE_BINBLOB
                && static_cast<PbRpcController*>(controller)->binaryBlob()
                    == NULL)
        {
            qWarning("binary blob for method %d, which has no device to "
                    "receive it", methodId);
            abortBadData();
            goto _exit2;
        }

        parsing = true;
    }

    switch (type)
    {
        case PB_MSG_TYPE_BINBLOB:
        {
            QIODevice *blob;
            int l = 0;

            // The header check made sure of a pending call with a blob
            blob = static_cast<PbRpcController*>(controller)->binaryBlob();

            msgLen = 0;
            while (cumLen < len)
            {
                if (inStream->Next((const void**)&msg, &msgLen) == false) {
                    //qDebug("No more data or stream error");
                    goto _exit;
                }

                l = qMin(msgLen, int(len - cumLen));
                blob->write((char*)msg, l);
                cumLen += l;
                //qDebug("%s: bin blob rcvd %d/%d/%d", Q_FUNC_INFO, l, cumLen, len);
            }

            if (l < msgLen) {
                qDebug("read extra bytes after blob; putting back");
                inStream->BackUp(msgLen - l);
            }

            qDebug("%s: bin blob rcvd %d/%d", Q_FUNC_INFO, cumLen, len);

            if (cumLen < len)
                goto _exit;

            cumLen = 0;

            break;
        }

        case PB_MSG_TYPE_RESPONSE:
        {
            int l = 0;

            if (!isPending)
            {
                qWarning("not waiting for response");
                goto _error_exit;
            }

            if (pendingMethodId != methodId)
            {
                qWarning("invalid method id %d (expected = %d)", methodId,
                    pendingMethodId);
                goto _error_exit;
            }

            msgLen = 0;
            while (cumLen < len)
            {
                if (inStream->Next((const void**)&msg, &msgLen) == false) {
                    //qDebug("No more data or stream error");
                    goto _exit;
                }

                l = qMin(msgLen, int(len - cumLen));
                buffer.append(QByteArray((char*)msg, l));
                cumLen += l;
                //qDebug("%s: buffer rcvd %d/%d/%d", Q_FUNC_INFO, l, cumLen, len);
            }

            if (l < msgLen) {
                qDebug("read extra bytes after response; putting back");
                inStream->BackUp(msgLen - l);
            }

#if 0 // not needed?
            if (cumLen < len)
                goto _exit;
#endif

            if (len)
                response->ParseFromArray((const void*)buffer, len);

            cumLen = 0;
            buffer.resize(0);

            // Avoid printing stats
            if (methodId != 13)
            {
                qDebug("client(%s): Received Msg <---- ", __FUNCTION__);
                qDebug("method = %d:%s\nresp = %s\n%s\n---->",
                        methodId, this->method->name().c_str(),
                        this->method->output_type()->name().c_str(),
                        response->DebugString().c_str());
            }

            if (!response->IsInitialized())
            {
                qWarning("RpcChannel: missing required fields in response <----");
                qDebug("resp = %s\n%s",
                        this->method->output_type()->name().c_str(),
                        response->DebugString().c_str());
                qDebug("error = \n%s\n--->", 
                        response->InitializationErrorString().c_str());

                controller->SetFailed("Required fields missing");
            }
            break;
        }
        case PB_MSG_TYPE_ERROR:
        {
            int l = 0;

            msgLen = 0;
            while (cumLen < len)
            {
                if (inStream->Next((const void**)&msg, &msgLen) == false) {
                    //qDebug("No more data or stream error");
                    goto _exit;
                }

                l = qMin(msgLen, int(len - cumLen));
                errorBuf.append(QByteArray((char*)msg, l));
                cumLen += l;
                //qDebug("%s: error rcvd %d/%d/%d", Q_FUNC_INFO, l, cumLen, len);
            }

            if (l < msgLen) {
                qDebug("read extra bytes after error; putting back");
                inStream->BackUp(msgLen - l);
            }

            qDebug("%s: error rcvd %d/%d", Q_FUNC_INFO, cumLen, len);

            if (cumLen < len)
                goto _exit;

            // The header check made sure of a pending call for this method
            static_cast<PbRpcController*>(controller)->SetFailed(
                    QString::fromUtf8(errorBuf, len));

            cumLen = 0;
            errorBuf.resize(0);

            break;
        }

        case PB_MSG_TYPE_NOTIFY: 
        {
            notif = notifPrototype.New();
            if (!notif)
            {
                qWarning("failed to alloc notify");
                goto _error_exit;
            }

            if (len)
                notif->ParseFromBoundedZeroCopyStream(inStream, len);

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
                emit notification(methodId, notif);

            delete notif;
            notif = NULL;

            parsing = false;
            goto _exit;

            break;
        }

        default:
            qWarning("%s: unexpected type %d", Q_FUNC_INFO, type);
            abortBadData();
            goto _exit2;

    }

    // done may send the next call: the timer of this one is over
    callTimer_->stop();
    done->Run();

    pendingMethodId = -1;
    this->method = NULL;
    controller = NULL;
    response = NULL;
    isPending = false;
    parsing = false;

    if (pendingCallList.size())
    {
        RpcCall call = pendingCallList.takeFirst();
        qDebug("RpcChannel: executing queued method <----\n"
               "method = %d:%s\n"
               "req = %s\n%s\n---->",
                call.method->index(), call.method->name().c_str(),
                call.method->input_type()->name().c_str(),
                call.request->DebugString().c_str());
        CallMethod(call.method, call.controller, call.request, call.response,
                call.done);
    }

    goto _exit;

_error_exit:
    inStream->Skip(len);
    parsing = false;
    qDebug("client(%s) discarding received msg <----", __FUNCTION__);
    qDebug("method = %d\n---->", methodId);
_exit:
    // If we have some data still available continue reading/parsing
    if (inStream->Next((const void**)&msg, &msgLen)) {
        if (msgLen >= PB_HDR_SIZE) {
            inStream->BackUp(msgLen);
            qDebug("===>> MORE DATA PENDING (%d bytes)... CONTINUE", msgLen);
            goto _top;
        }
    }
    if (mpSocket->bytesAvailable())
        qDebug("%s (exit): bytesAvail = %lld", __FUNCTION__, mpSocket->bytesAvailable());
_exit2:
    return;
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
            method ? method->name().c_str() : "?",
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

