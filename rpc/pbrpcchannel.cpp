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
#include "rpcmsglimit.h"
#include "rpctls.h"
#include "rpctoken.h"

#include <QMetaObject>
#include <QtGlobal>

#include <climits>
#include <memory>
#include <utility>

namespace {

// 'rpc_features' of a checkVersion message (the request or the reply), by
// reflection: the channel does not depend on the message types. 0 if absent.
quint32 rpcFeaturesOf(const ::google::protobuf::Message &m)
{
    using ::google::protobuf::FieldDescriptor;
    const FieldDescriptor *f = m.GetDescriptor()->FindFieldByName("rpc_features");
    if (!f || f->is_repeated()
            || f->cpp_type() != FieldDescriptor::CPPTYPE_UINT32)
        return 0;

    const ::google::protobuf::Reflection *r = m.GetReflection();
    return r->HasField(m, f) ? r->GetUInt32(m, f) : 0;
}

QString text(const char *reason)
{
    return QString::fromLatin1(reason);
}

} // namespace

PbRpcChannel::PbRpcChannel(QString serverName, quint16 port,
                           const ::google::protobuf::Message &notifProto)
    : notifPrototype(notifProto)
{
    mServerHost = serverName;
    mServerPort = port;
    mpSocket = new QSslSocket(this);

    clock_.start();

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
    connect(mpSocket, &QSslSocket::sslErrors,
        this, &PbRpcChannel::on_mpSocket_sslErrors);
    connect(mpSocket, &QSslSocket::encrypted,
        this, &PbRpcChannel::on_mpSocket_encrypted);

    connect(mpSocket, SIGNAL(readyRead()),
        this, SLOT(on_mpSocket_readyRead()));

    callTimer_ = new QTimer(this);
    callTimer_->setSingleShot(true);
    connect(callTimer_, &QTimer::timeout,
        this, &PbRpcChannel::on_callTimer_timeout);

    handshakeTimer_ = new QTimer(this);
    handshakeTimer_->setSingleShot(true);
    connect(handshakeTimer_, &QTimer::timeout,
        this, &PbRpcChannel::on_handshakeTimer_timeout);
}

PbRpcChannel::~PbRpcChannel()
{
    // The socket may emit disconnected() while it is deleted: the slot must
    // not run on state that is already gone
    mpSocket->disconnect(this);
    callTimer_->stop();
    handshakeTimer_->stop();
    mpSocket->abort();      // a done() that calls us again finds no connection

    loseFinished(kRpcCallChannelClosed);
    // Every call ends, and every done() that has not run yet runs now: a
    // queued invocation does not outlive the channel (Qt drops it with its
    // context). This is the only case in which a done() runs inside a method
    // of the channel.
    finishAllCalls(kRpcCallChannelClosed);
    while (!finished_.isEmpty())
        runNextDone();

    delete mpSocket;
}

void PbRpcChannel::setCallTimeout(int msecs)
{
    callTimeoutMs_ = qMax(0, msecs);
    updateDeadline();
}

int PbRpcChannel::maxCallsInFlight() const
{
    return framing_ == RpcFraming::V2 ? kMaxCallsInFlight : 1;
}

PbRpcChannel::RpcCall *PbRpcChannel::findInFlight(quint32 id)
{
    for (RpcCall &call : inFlight_)
        if (call.id == id)
            return &call;
    return nullptr;
}

// checkVersion goes alone: nothing is sent after it until its reply, which may
// change the frame
bool PbRpcChannel::checkVersionInFlight() const
{
    for (const RpcCall &call : inFlight_)
        if (call.isCheckVersion)
            return true;
    return false;
}

// The deadline of a call is that of the first one in flight (drone serves in
// order: the others cannot be blamed for what is ahead of them). It starts
// when that call becomes the first.
void PbRpcChannel::updateDeadline()
{
    if (inFlight_.isEmpty()) {
        callTimer_->stop();
        return;
    }

    RpcCall &first = inFlight_.first();
    if (first.start < 0)
        first.start = clock_.elapsed();

    if (callTimeoutMs_ <= 0) {
        callTimer_->stop();
        return;
    }

    const qint64 budget = qMax(qint64(callTimeoutMs_),
                               qMax(first.requestBudgetMs, first.replyBudgetMs));
    const qint64 left = first.start + budget - clock_.elapsed();
    callTimer_->start(int(qBound(qint64(0), left, qint64(INT_MAX))));
}

// Every state of a connection ends here: the calls that have not got their
// reply (the ones in flight and then the queue, each in its order) fail
// because the connection is lost. Nothing of a connection may survive into the
// next one. Safe to call twice.
void PbRpcChannel::resetConnectionState()
{
    callTimer_->stop();

    parsing = false;
    cumLen = 0;
    type = 0;
    methodId = 0;
    len = 0;
    callId_ = 0;
    rxCallId_ = 0;

    framing_ = RpcFraming::V1;
    nextCallId_ = 1;

    loseFinished(kRpcCallDisconnected);
    finishAllCalls(kRpcCallDisconnected);
}

// Ends every call that has no reply, the ones in flight first and then the
// queue, each list in its order
void PbRpcChannel::finishAllCalls(const char *reason)
{
    QList<RpcCall> inFlight;
    QList<RpcCall> queued;
    inFlight.swap(inFlight_);
    queued.swap(queue_);

    for (RpcCall &call : inFlight)
        finishCall(call, reason, true);
    for (RpcCall &call : queued)
        finishCall(call, reason, true);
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

void PbRpcChannel::setTls(bool on, const QByteArray &pinnedFingerprint)
{
    tls_ = on;
    pinnedFingerprint_ = pinnedFingerprint;
}

void PbRpcChannel::establish()
{
    qDebug("In %s", __FUNCTION__);

    // An attempt in course goes on as it started (Qt ignores a new one)
    if (mpSocket->state() != QAbstractSocket::UnconnectedState)
        return;

    tlsActive_ = tls_;
    tlsReported_ = false;
    tlsVerified_ = false;
    handshakeError_.clear();
    attempt_++;

    if (!tlsActive_) {
        mpSocket->connectToHost(mServerHost, mServerPort);
        return;
    }

    QSslConfiguration config = QSslConfiguration::defaultConfiguration();
    config.setProtocol(QSsl::TlsV1_2OrLater);
    mpSocket->setSslConfiguration(config);
    mpSocket->connectToHostEncrypted(mServerHost, mServerPort);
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

// Queues the done() of a call that has ended: it runs from the event loop, in
// the order the calls ended, one invocation for each (a done() that runs an
// event loop lets the next ones run inside it)
void PbRpcChannel::deferDone(::google::protobuf::Closure *done,
                             PbRpcController *controller, bool keepsReply)
{
    finished_.append({done, controller, keepsReply});
    QMetaObject::invokeMethod(this, &PbRpcChannel::runNextDone,
                              Qt::QueuedConnection);
}

void PbRpcChannel::runNextDone()
{
    if (finished_.isEmpty())
        return;

    // Out of the list before it runs: it may call us
    ::google::protobuf::Closure *done = finished_.takeFirst().done;
    done->Run();
}

// A call that has ended, with its done() still waiting for the event loop, when
// the connection is lost: the state the done() works on (the ports, ...) goes
// with the connection, so from then on that call is a lost one too, even if it
// failed already (an error of drone, which keeps its text). The reply of
// checkVersion keeps itself: it works on no state of the connection, and it is
// what tells the user that drone refused the token, which drone does by closing
// right after the reply.
void PbRpcChannel::loseFinished(const char *reason)
{
    for (const Finished &f : std::as_const(finished_))
        if (f.controller && !f.keepsReply)
            f.controller->SetConnectionLost(text(reason));
}

// The call is over: takes the hook of its controller away, marks the failure
// (a null 'reason': the call got its reply) and hands its done() to the
// event loop
void PbRpcChannel::finishCall(RpcCall &call, const char *reason,
                              bool connectionLost)
{
    if (call.controller) {
        call.controller->setCancelHook(nullptr);
        if (reason) {
            if (connectionLost)
                call.controller->SetConnectionLost(text(reason));
            else
                call.controller->SetFailed(text(reason));
        }
    }

    if (call.done) {
        deferDone(call.done, call.controller, call.isCheckVersion && !reason);
        call.done = nullptr;
    }
}

void PbRpcChannel::CallMethod(
    const ::google::protobuf::MethodDescriptor *method,
    ::google::protobuf::RpcController *controller,
    const ::google::protobuf::Message *req,
    ::google::protobuf::Message *response,
    ::google::protobuf::Closure* done)
{
    PbRpcController *ctl = static_cast<PbRpcController*>(controller);

    // Nothing can be sent (and no reply will ever come) without a connection;
    // leaving the call pending would block the channel for good. With TLS
    // the connection is there once the certificate is the pinned one.
    if (mpSocket->state() != QAbstractSocket::ConnectedState
            || (tlsActive_ && !tlsVerified_))
    {
        qWarning("RpcChannel: method %s called while not connected",
                std::string(method->name()).c_str());
        ctl->SetConnectionLost(text(kRpcCallNotConnected));
        deferDone(done, ctl);
        return;
    }

    if (queue_.size() >= kMaxPendingRpcCalls)
    {
        qWarning("RpcChannel: %d calls already waiting for drone; "
                "dropping method %s", int(queue_.size()),
                std::string(method->name()).c_str());
        ctl->SetFailed(QString("Call not sent: %1 calls are "
                "already waiting for drone").arg(queue_.size()));
        deferDone(done, ctl);
        return;
    }

    if (!req->IsInitialized())
    {
        qWarning("RpcChannel: missing required fields in request <----");
        qDebug("req = %s\n%s", std::string(method->input_type()->name()).c_str(),
                rpcRedactedDebugString(*req).c_str());
        qDebug("error = \n%s\n--->", req->InitializationErrorString().c_str());

        ctl->SetFailed(QString("Required fields missing"));
        deferDone(done, ctl);
        return;
    }

    RpcCall call;
    call.method = method;
    call.controller = ctl;
    call.request = req;
    call.response = response;
    call.done = done;
    call.isCheckVersion = method->name() == "checkVersion";
    if (call.isCheckVersion)
        call.offeredFeatures = rpcFeaturesOf(*req);

    // From now on the controller can cancel the call, until it ends
    ctl->setCancelHook([this, ctl]() { cancelCall(ctl); });

    queue_.append(call);
    sendQueued();
}

// Sends from the queue as long as there is room on the wire. The next call
// leaves before the done() of the one that ended runs.
void PbRpcChannel::sendQueued()
{
    while (!queue_.isEmpty()
            && mpSocket->state() == QAbstractSocket::ConnectedState
            && inFlight_.size() < maxCallsInFlight()
            && !checkVersionInFlight()
            && (!queue_.first().isCheckVersion || inFlight_.isEmpty()))
        sendCall(queue_.takeFirst());

    updateDeadline();
}

void PbRpcChannel::sendCall(RpcCall call)
{
    const quint64 bodyLen = call.request->ByteSizeLong();
    if (bodyLen > quint64(INT_MAX - kRpcHeaderSizeV2))
    {
        qWarning("RpcChannel: request of method %s is too large (%llu bytes)",
                std::string(call.method->name()).c_str(),
                static_cast<unsigned long long>(bodyLen));
        call.controller->SetFailed(QString("Request too large (%1 bytes)")
                                       .arg(bodyLen));
        finishCall(call, nullptr, false);
        return;
    }

    call.id = nextCallId_;
    nextCallId_ = rpcNextCallId(nextCallId_);

    const int headerSize = rpcHeaderSize(framing_);
    QByteArray msg(headerSize + int(bodyLen), Qt::Uninitialized);

    RpcHeader h;
    h.type = PB_MSG_TYPE_REQUEST;
    h.method = quint16(call.method->index());
    h.length = quint32(bodyLen);
    h.callId = call.id;
    writeRpcHeader(msg.data(), framing_, h);
    if (!call.request->SerializeToArray(msg.data() + headerSize, int(bodyLen)))
        qWarning("RpcChannel: failed to write request of method %d",
                call.method->index());

    // Avoid printing stats since it happens every couple of seconds
    if (call.method->index() != 13)
    {
        qDebug("client(%s) sending %d bytes (call %u) <----", __FUNCTION__,
                int(msg.size()), call.id);
        BUFDUMP(msg.constData(), headerSize);
        qDebug("method = %d:%s\n req = %s\n%s\n---->",
                call.method->index(), std::string(call.method->name()).c_str(),
                std::string(call.method->input_type()->name()).c_str(),
                rpcRedactedDebugString(*call.request).c_str());
    }

    if (mpSocket->write(msg) != msg.size())
        qWarning("RpcChannel: failed to write request of method %d",
                call.method->index());

    call.requestBudgetMs = rpcTransferBudgetMs(bodyLen);
    call.start = -1;
    inFlight_.append(call);
}

// A call is cancelled by its controller (StartCancel())
void PbRpcChannel::cancelCall(PbRpcController *controller)
{
    // Not sent yet: it just leaves the queue
    for (int i = 0; i < queue_.size(); i++) {
        if (queue_.at(i).controller == controller) {
            RpcCall call = queue_.takeAt(i);
            finishCall(call, kRpcCallCancelled, false);
            return;
        }
    }

    // On the wire: it ends now, and stays in flight without a controller
    // until its reply comes (and is dropped), so that the window stays honest
    // and the reply is not taken for another call's
    for (RpcCall &inFlight : inFlight_) {
        if (inFlight.controller == controller) {
            RpcCall ended = inFlight;
            inFlight.controller = nullptr;
            inFlight.response = nullptr;
            inFlight.done = nullptr;
            finishCall(ended, kRpcCallCancelled, false);
            return;
        }
    }
}

// The call has its reply: it ends and the next ones leave
void PbRpcChannel::completeInFlight(quint32 id)
{
    for (int i = 0; i < inFlight_.size(); i++) {
        if (inFlight_.at(i).id == id) {
            RpcCall call = inFlight_.takeAt(i);
            finishCall(call, nullptr, false);
            break;
        }
    }

    sendQueued();
}

// The reply of checkVersion decides the frame from the next header on, which
// is why it is applied while the reply is parsed, and not in done() (deferred,
// and drone sends its notifications in v2 as soon as it has answered)
void PbRpcChannel::applyNegotiation(const RpcCall &call,
                                    const ::google::protobuf::Message &reply)
{
    const quint32 accepted = call.offeredFeatures & rpcFeaturesOf(reply)
                                & kRpcFeaturesSupported;
    if (accepted & kRpcFeatureCallId) {
        qDebug("RpcChannel: v2 frame with %s:%u", qPrintable(mServerHost),
                mServerPort);
        framing_ = RpcFraming::V2;
    }
}

// Checks the header just read, before waiting for the body. Anything that
// makes no sense drops the connection (and returns false).
bool PbRpcChannel::headerAcceptable()
{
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
            && (!rpcMessageLengthAcceptable(len, true)
                || len > maxMessageLength_))
    {
        qWarning("RPC message from %s:%u too large (%u bytes; limit %u "
                "bytes)", qPrintable(mServerHost), mServerPort, len,
                qMin(maxMessageLength_, kMaxRpcMsgLen));
        abortBadData();
        return false;
    }

    rxCallId_ = 0;

    // A notification belongs to no call
    if (type == PB_MSG_TYPE_NOTIFY)
    {
        if (callId_ != 0)
        {
            qWarning("notification %d with call id %u", methodId, callId_);
            abortBadData();
            return false;
        }
        return true;
    }

    // A response, an error or a binary blob only make sense as the answer to
    // a call in flight: in v1 the first one, in v2 the one with that id
    RpcCall *call = nullptr;
    if (framing_ == RpcFraming::V1)
    {
        if (!inFlight_.isEmpty())
            call = &inFlight_.first();
    }
    else
    {
        call = findInFlight(callId_);
    }

    if (!call || call->method->index() != methodId)
    {
        qWarning("unexpected message type %d for method %d (call %u, "
                "in flight = %d)", type, methodId, callId_,
                int(inFlight_.size()));
        abortBadData();
        return false;
    }

    // ... and a blob needs a device to go to (the reply to a cancelled call
    // has no one to go to: it is dropped)
    if (type == PB_MSG_TYPE_BINBLOB && call->controller
            && call->controller->binaryBlob() == NULL)
    {
        qWarning("binary blob for method %d, which has no device to "
                "receive it", methodId);
        abortBadData();
        return false;
    }

    rxCallId_ = call->id;

    // The header of its reply says how long drone will need
    if ((type == PB_MSG_TYPE_RESPONSE || type == PB_MSG_TYPE_BINBLOB)
            && call == &inFlight_.first())
    {
        call->replyBudgetMs = qMax(call->replyBudgetMs,
                                   rpcTransferBudgetMs(len));
        updateDeadline();
    }

    return true;
}

// Writes the body of a binary blob to the device of the call, as it arrives
// (or drops it, if the call was cancelled). Returns true when the whole body
// is in.
bool PbRpcChannel::receiveBlobBody()
{
    while (cumLen < len)
    {
        qint64 avail = mpSocket->bytesAvailable();
        if (avail <= 0)
            return false;

        qint64 n = qMin(qMin(avail, qint64(len - cumLen)), qint64(64 * 1024));
        QByteArray chunk = mpSocket->read(n);
        if (chunk.isEmpty())
            return false;

        // The call may have been cancelled since the last piece: then its
        // controller (and its device) are not ours to touch
        RpcCall *call = findInFlight(rxCallId_);
        PbRpcController *controller = call ? call->controller : nullptr;
        QIODevice *blob = controller ? controller->binaryBlob() : nullptr;

        // A write that fails fails the call, once; the rest of the blob is
        // still read, so that the next message starts where it should
        if (blob && !controller->Failed()
                && blob->write(chunk) != chunk.size())
        {
            controller->SetFailed(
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
// Returns true if the message completes the call it belongs to.
bool PbRpcChannel::handleBody(const QByteArray &body)
{
    switch (type)
    {
        case PB_MSG_TYPE_RESPONSE:
        {
            // The header check made sure of the call in flight
            RpcCall *call = findInFlight(rxCallId_);
            if (!call)
                return false;

            // The reply to a cancelled call is dropped, except that of
            // checkVersion, which drone may have changed the frame with:
            // that one is read into a message of our own
            ::google::protobuf::Message *target = call->response;
            std::unique_ptr< ::google::protobuf::Message> scratch;
            if (!target)
            {
                if (!call->isCheckVersion)
                    return true;
                scratch.reset(::google::protobuf::MessageFactory
                        ::generated_factory()->GetPrototype(
                            call->method->output_type())->New());
                target = scratch.get();
            }

            bool ok = (len == 0) || target->ParsePartialFromArray(
                                        body.constData(), int(len));
            if (!ok)
            {
                qWarning("RpcChannel: malformed response for method %d",
                        methodId);
                if (call->controller)
                    call->controller->SetFailed(
                            QString("Malformed reply from drone"));
                return true;
            }

            // Avoid printing stats
            if (methodId != 13)
            {
                qDebug("client(%s): Received Msg <---- ", __FUNCTION__);
                qDebug("method = %d:%s\nresp = %s\n%s\n---->",
                        methodId, std::string(call->method->name()).c_str(),
                        std::string(call->method->output_type()->name()).c_str(),
                        rpcRedactedDebugString(*target).c_str());
            }

            if (!target->IsInitialized())
            {
                qWarning("RpcChannel: missing required fields in response <----");
                qDebug("resp = %s\n%s",
                        std::string(call->method->output_type()->name()).c_str(),
                        rpcRedactedDebugString(*target).c_str());
                qDebug("error = \n%s\n--->",
                        target->InitializationErrorString().c_str());

                if (call->controller)
                    call->controller->SetFailed(
                            QString("Required fields missing"));
            }
            else if (call->isCheckVersion)
                applyNegotiation(*call, *target);

            return true;
        }

        case PB_MSG_TYPE_ERROR:
        {
            // The header check made sure of the call in flight
            RpcCall *call = findInFlight(rxCallId_);
            if (call && call->controller)
                call->controller->SetFailed(QString::fromUtf8(body));
            return call != nullptr;
        }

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

// Reads whole messages as long as the data lasts. What is left of a message
// stays in the socket until the rest arrives (a header split across two
// reads, a body in pieces).
void PbRpcChannel::on_mpSocket_readyRead()
{
    // A notification slot may close the connection: look again after each
    // message
    while (mpSocket->state() == QAbstractSocket::ConnectedState)
    {
        if (!parsing)
        {
            // Do we have an entire header? If not, we'll wait ...
            const int headerSize = rpcHeaderSize(framing_);
            if (mpSocket->bytesAvailable() < headerSize)
                return;

            char hdr[kRpcHeaderSizeV2];
            if (mpSocket->read(hdr, headerSize) != headerSize)
            {
                qWarning("RpcChannel: failed to read the message header");
                abortBadData();
                return;
            }

            const RpcHeader h = readRpcHeader(hdr, framing_);
            type = h.type;
            methodId = h.method;
            len = h.length;
            callId_ = h.callId;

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
            completeInFlight(rxCallId_);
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

    // With TLS this is only the TCP connection: nothing is sent before the
    // handshake has ended and the certificate is the pinned one
    // (on_mpSocket_encrypted())
    if (tlsActive_) {
        handshakeTimer_->start(handshakeTimeoutMs_);
        return;
    }

    emit connected();
}

// Is this the certificate pinned for drone? If it is not, the connection is
// aborted and the user is told (once, later, from the event loop): nothing is
// pinned yet (first use), or what is pinned is another certificate.
bool PbRpcChannel::peerIsPinned(const QSslCertificate &certificate)
{
    const QByteArray presented = rpcCertificateFingerprint(certificate);
    if (!presented.isEmpty() && presented == pinnedFingerprint_)
        return true;

    if (!tlsReported_) {
        tlsReported_ = true;
        const QByteArray pinned = pinnedFingerprint_;
        if (pinned.isEmpty())
            QMetaObject::invokeMethod(this, [this, presented]() {
                emit tlsCertificateUnknown(presented);
            }, Qt::QueuedConnection);
        else
            QMetaObject::invokeMethod(this, [this, pinned, presented]() {
                emit tlsCertificateMismatch(pinned, presented);
            }, Qt::QueuedConnection);
    }

    mpSocket->abort();
    return false;
}

// The certificate of drone is self signed: it is accepted if it is the pinned
// one, and only then. The check does not change if a backend emits this twice
// in a handshake (schannel does).
void PbRpcChannel::on_mpSocket_sslErrors(const QList<QSslError> &errors)
{
    QSslCertificate certificate = mpSocket->peerCertificate();
    if (certificate.isNull() && !errors.isEmpty())
        certificate = errors.first().certificate();

    if (peerIsPinned(certificate))
        mpSocket->ignoreSslErrors(errors);
}

// The handshake ended: the certificate is checked again, so that one that the
// system trusts but is not the pinned one is refused too
void PbRpcChannel::on_mpSocket_encrypted()
{
    qDebug("In %s", __FUNCTION__);

    handshakeTimer_->stop();
    if (tlsActive_ && peerIsPinned(mpSocket->peerCertificate())) {
        tlsVerified_ = true;
        emit connected();
    }
}

void PbRpcChannel::on_mpSocket_disconnected()
{
    qDebug("In %s", __FUNCTION__);

    // This can run inside on_mpSocket_readyRead() (abort of bad data, or a
    // notification slot that calls tearDown()), which uses only the members
    // afterwards
    handshakeTimer_->stop();
    resetConnectionState();

    emit disconnected();
}

void PbRpcChannel::on_callTimer_timeout()
{
    if (inFlight_.isEmpty())
        return;

    RpcCall first = inFlight_.takeFirst();
    const int timedOutMethod = first.method->index();
    qWarning("RpcChannel: no reply to method %d:%s from %s:%u in time (%d ms "
            "of budget); aborting", timedOutMethod,
            std::string(first.method->name()).c_str(),
            qPrintable(mServerHost), mServerPort, callTimeoutMs_);

    // That call is the one that timed out; the others are lost with the
    // connection
    finishCall(first, kRpcCallTimedOut, true);

    // Not error(): that one is for bad data and stops the reconnection
    emit callTimedOut(timedOutMethod);
    mpSocket->abort();

    // abort() emits no disconnected() if the socket was not connected
    resetConnectionState();
}

// drone took the connection and never ended the handshake
void PbRpcChannel::on_handshakeTimer_timeout()
{
    handshakeError_ = QString("the TLS handshake did not end in %1 s")
                          .arg(handshakeTimeoutMs_ / 1000.0);
    qWarning("RpcChannel: %s:%u: %s; aborting", qPrintable(mServerHost),
             mServerPort, qPrintable(handshakeError_));
    const quint32 attempt = attempt_;
    emit error(QAbstractSocket::SslHandshakeFailedError);
    if (attempt == attempt_)    // a slot may have started another one
        mpSocket->abort();
}

void PbRpcChannel::on_mpSocket_error(QAbstractSocket::SocketError socketError)
{
    qDebug("In %s", __FUNCTION__);
    emit error(socketError);
}
