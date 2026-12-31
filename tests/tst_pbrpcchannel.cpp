/*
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

// Unit tests for the RPC client channel (rpc/pbrpcchannel.cpp): the frame (v1
// and v2), the call deadlines, the message length limit, unexpected messages,
// the bounded queue, the calls in flight, cancellation, and a done() that runs
// exactly once and deferred. The "drone" is a QTcpServer on 127.0.0.1 (no real
// traffic); the calls are real checkVersion and getPortIdList calls.

#include "pbrpcchannel.h"
#include "pbrpccontroller.h"
#include "rpcframe.h"
#include "rpcmsglimit.h"
#include "protocol.pb.h"

#include <QHostAddress>
#include <QBuffer>
#include <QEventLoop>
#include <QScopeGuard>
#include <QTcpServer>
#include <QTcpSocket>
#include <QtEndian>
#include <QtTest>

#include <functional>
#include <memory>
#include <vector>

static_assert(kRpcHeaderSizeV1 == PB_HDR_SIZE, "rpcframe.h and pbrpccommon.h");

namespace {

// Closure of a call: counts how many times the call completed. It never
// deletes itself.
class CountingClosure : public ::google::protobuf::Closure
{
public:
    void Run() override { runs++; }
    int runs{0};
};

// Closure that drops the connection when the call completes
class TearDownClosure : public ::google::protobuf::Closure
{
public:
    explicit TearDownClosure(PbRpcChannel *channel) : channel_(channel) {}
    void Run() override { runs++; channel_->tearDown(); }
    int runs{0};

private:
    PbRpcChannel *channel_;
};

// Closure that runs a function when the call completes (it may spin the event
// loop, as a modal dialog does)
class FunctionClosure : public ::google::protobuf::Closure
{
public:
    explicit FunctionClosure(std::function<void()> fn) : fn_(std::move(fn)) {}
    void Run() override { runs++; if (fn_) fn_(); }
    int runs{0};

private:
    std::function<void()> fn_;
};

// One call: the controller owns the request and the response. checkVersion by
// default (with the features it offers, if any); any other method has an empty
// request. The destructor cancels what is still pending and lets the closures
// that this runs, so that a channel that outlives the call never runs the
// closure of a call that is gone.
class Call
{
public:
    explicit Call(const char *methodName = "checkVersion", quint32 features = 0)
        : method_(findMethod(methodName)),
          controller(newRequest(method_, features), newResponse(method_))
    {
    }

    ~Call()
    {
        controller.StartCancel();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    }

    // 'other' replaces the closure of the call, if given
    void start(PbRpcChannel *channel,
               ::google::protobuf::Closure *other = nullptr)
    {
        channel->CallMethod(method_, &controller, controller.request(),
                            controller.response(),
                            other ? other : &closure);
    }

    // Only for checkVersion
    const OstProto::VersionCompatibility &response()
    {
        return *static_cast<OstProto::VersionCompatibility*>(
                    controller.response());
    }

    // Only for getPortIdList
    const OstProto::PortIdList &portIds()
    {
        return *static_cast<OstProto::PortIdList*>(controller.response());
    }

    int methodIndex() const { return method_->index(); }

    static const ::google::protobuf::MethodDescriptor *findMethod(
            const char *name)
    {
        return OstProto::OstService::descriptor()->FindMethodByName(name);
    }

    static const ::google::protobuf::MethodDescriptor *method()
    {
        return findMethod("checkVersion");
    }

    static quint16 methodId(const char *name)
    {
        return quint16(findMethod(name)->index());
    }

    const ::google::protobuf::MethodDescriptor *method_;
    PbRpcController controller;
    CountingClosure closure;

private:
    static ::google::protobuf::Message *newRequest(
            const ::google::protobuf::MethodDescriptor *m, quint32 features)
    {
        ::google::protobuf::Message *req =
            ::google::protobuf::MessageFactory::generated_factory()
                ->GetPrototype(m->input_type())->New();
        if (auto *info = dynamic_cast<OstProto::VersionInfo*>(req)) {
            info->set_version("1.3.0");
            if (features)
                info->set_rpc_features(features);
        }
        return req;
    }

    static ::google::protobuf::Message *newResponse(
            const ::google::protobuf::MethodDescriptor *m)
    {
        return ::google::protobuf::MessageFactory::generated_factory()
                ->GetPrototype(m->output_type())->New();
    }
};

// A message as drone sends it in v1: type, method and length (big endian) and
// the body. 'declaredLen' < 0 declares the real length of the body.
QByteArray frame(quint16 type, quint16 methodId, const QByteArray &body,
                 qint64 declaredLen = -1)
{
    QByteArray f(PB_HDR_SIZE, 0);
    qToBigEndian<quint16>(type, f.data() + 0);
    qToBigEndian<quint16>(methodId, f.data() + 2);
    qToBigEndian<quint32>(
        declaredLen < 0 ? quint32(body.size()) : quint32(declaredLen),
        f.data() + 4);
    return f + body;
}

// The same in v2: with the id of the call
QByteArray frameV2(quint16 type, quint16 methodId, const QByteArray &body,
                   quint32 callId, qint64 declaredLen = -1)
{
    QByteArray f(kRpcHeaderSizeV2, 0);
    RpcHeader h;
    h.type = type;
    h.method = methodId;
    h.length = declaredLen < 0 ? quint32(body.size()) : quint32(declaredLen);
    h.callId = callId;
    writeRpcHeader(f.data(), RpcFraming::V2, h);
    return f + body;
}

// 'features' < 0: the reply does not carry rpc_features
QByteArray compatibleBody(const QByteArray &notes = QByteArray(),
                          qint64 features = -1)
{
    OstProto::VersionCompatibility r;
    r.set_result(OstProto::VersionCompatibility::kCompatible);
    if (!notes.isEmpty())
        r.set_notes(notes.constData(), notes.size());
    if (features >= 0)
        r.set_rpc_features(quint32(features));
    return QByteArray::fromStdString(r.SerializeAsString());
}

QByteArray portIdsBody(std::initializer_list<quint32> ids)
{
    OstProto::PortIdList l;
    for (quint32 id : ids)
        l.add_port_id()->set_id(id);
    return QByteArray::fromStdString(l.SerializeAsString());
}

// A portConfigChanged notification for 'ports' ports
QByteArray notificationBody(int ports)
{
    OstProto::Notification n;
    n.set_notif_type(OstProto::portConfigChanged);
    for (int i = 0; i < ports; i++)
        n.mutable_port_id_list()->add_port_id()->set_id(quint32(i));
    return QByteArray::fromStdString(n.SerializeAsString());
}

// Not protobuf: a varint that never ends
QByteArray garbageBody()
{
    return QByteArray(5, '\xff');
}

quint16 checkVersionId()
{
    return quint16(Call::method()->index());
}

QString text(const char *reason)
{
    return QString::fromLatin1(reason);
}

} // namespace

class TestPbRpcChannel : public QObject
{
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    // The frame
    void headerRoundTrip_data();
    void headerRoundTrip();
    void transferBudget();
    void callIdSkipsZero();
    void controllerConnectionLost();

    // done() exactly once, and deferred
    void doneRunsOnceOnDisconnect();
    void doneRunsOnceOnTimeout();
    void doneRunsOnceOnBadData();
    void doneRunsOnceOnDestruction();
    void doneIsDeferred();
    void replyThenDisconnectBeforeDoneIsLost();
    void errorThenDisconnectBeforeDoneIsLost();
    void checkVersionReplyThenDisconnectIsKept();
    void modalInDoneDoesNotStallNextCall();

    // Deadlines
    void slowServerCannotKeepCallAlive();
    void blobDeadlineScalesWithLength();
    void deadlineStartsWhenPreviousEnds();

    // v2
    void checkVersionAloneOnTheWire();
    void v1PeerStaysV1();
    void leaseIdOfAReplyIsNotLogged();
    void capabilitiesBitAloneStaysV1();
    void responsesMatchedById();
    void unknownCallIdAborts_data();
    void unknownCallIdAborts();
    void pipelinedCallsKeepOrder();
    void cancelledCallDropsLateResponse();
    void cancelledInFlightStillCountsUntilReply();
    void cancelledCheckVersionStillSwitchesFraming();
    void cancelBeforeSendRemovesFromQueue();
    void cancelOfFinishedCallDoesNothing();
    void framingGoesBackToV1OnDisconnect();

    void silentServerTimesOut();
    void normalReplyStopsTimer();
    void steadyReplyDoesNotTimeOut();
    void oversizedMessageAborts_data();
    void oversizedMessageAborts();
    void messageLimitCanBeLowered_data();
    void messageLimitCanBeLowered();
    void binaryBlobIsNotLengthLimited();
    void unexpectedMessageAborts_data();
    void unexpectedMessageAborts();
    void pendingQueueIsBounded();
    void callWhileUnconnectedFailsAtOnce();
    void timeoutMidResponseLeavesNoStaleState();

    void splitHeaderIsReassembled_data();
    void splitHeaderIsReassembled();
    void replyByteByByte();
    void messageAndNextHeaderInOneWrite();
    void notificationInPieces();
    void errorInPieces();
    void blobInPieces();
    void blobWriteFailureFailsCall();
    void emptyBlobCompletesCall();
    void blobBeyond2GiB();
    void unexpectedResponseAborts_data();
    void unexpectedResponseAborts();
    void unknownTypeAbortsAtHeader();
    void malformedReplyFailsCall();
    void malformedNotificationIsDropped();
    void doneThatTearsDownLeavesNoStaleState();
    void resetDuringDoneKeepsTheNewCall();
    void longDoneDoesNotStallReading();

private:
    // What a notification slot gets (the channel deletes it after the emit)
    struct Notif {
        int type;
        int ports;
    };

    // What the server has read of the requests of the channel
    struct Seen {
        RpcHeader h;
        QByteArray body;
    };

    void collectNotifications()
    {
        connect(channel_, &PbRpcChannel::notification, this,
            [this](int type, ::google::protobuf::Message *m) {
                auto *n = static_cast<OstProto::Notification*>(m);
                notifs_.push_back({type, n->port_id_list().port_id_size()});
            }, Qt::DirectConnection);
    }

    // Writes a piece and lets it arrive in a read of its own
    void sendPiece(const QByteArray &piece)
    {
        peer_->write(piece);
        peer_->flush();
        QTest::qWait(100);
    }

    std::vector<Notif> notifs_;

    // Connects the channel to the test server and takes the server side
    void connectChannel()
    {
        channel_->establish();
        QTRY_VERIFY(server_.hasPendingConnections());
        peer_ = server_.nextPendingConnection();
        QVERIFY(peer_ != nullptr);
        peer_->setSocketOption(QAbstractSocket::LowDelayOption, 1);
        QTRY_COMPARE(channel_->state(), QAbstractSocket::ConnectedState);
    }

    // Waits for the request of a call to arrive to the server
    void waitForRequest()
    {
        QTRY_VERIFY(peer_->bytesAvailable() > 0);
    }

    // Reads what the server has received and adds the whole requests to
    // seen_, with the header of 'framing'. Returns how many it has seen.
    int pollSeen(RpcFraming framing)
    {
        peerBuf_ += peer_->readAll();
        for (;;) {
            const int hs = rpcHeaderSize(framing);
            if (peerBuf_.size() < hs)
                break;
            const RpcHeader h = readRpcHeader(peerBuf_.constData(), framing);
            if (peerBuf_.size() < hs + qsizetype(h.length))
                break;
            seen_.push_back({h, peerBuf_.mid(hs, qsizetype(h.length))});
            peerBuf_.remove(0, hs + qsizetype(h.length));
        }
        return int(seen_.size());
    }

    // The server answers 'request' (seen_[i]) with a v2 RESPONSE
    void replyV2(const Seen &request, const QByteArray &body)
    {
        peer_->write(frameV2(PB_MSG_TYPE_RESPONSE, request.h.method, body,
                             request.h.callId));
        peer_->flush();
    }

    // Connects and negotiates v2: checkVersion with rpc_features = 1, answered
    // in v1 with rpc_features = 1. Leaves the channel in v2 and seen_ empty.
    void negotiateV2()
    {
        connectChannel();
        Call cv("checkVersion", kRpcFeatureCallId);
        cv.start(channel_);
        QTRY_COMPARE(pollSeen(RpcFraming::V1), 1);
        QCOMPARE(int(seen_[0].h.method), int(checkVersionId()));
        peer_->write(frame(PB_MSG_TYPE_RESPONSE, checkVersionId(),
                           compatibleBody(QByteArray(), kRpcFeatureCallId)));
        peer_->flush();
        QTRY_COMPARE(cv.closure.runs, 1);
        QVERIFY(!cv.controller.Failed());
        QCOMPARE(int(channel_->framing()), int(RpcFraming::V2));
        seen_.clear();
        peerBuf_.clear();
    }

    QTcpServer server_;
    PbRpcChannel *channel_{nullptr};
    QTcpSocket *peer_{nullptr};
    std::vector<Seen> seen_;
    QByteArray peerBuf_;
};

void TestPbRpcChannel::init()
{
    QVERIFY(server_.listen(QHostAddress::LocalHost, 0));
    channel_ = new PbRpcChannel("127.0.0.1", server_.serverPort(),
                                OstProto::Notification::default_instance());
    peer_ = nullptr;
    notifs_.clear();
    seen_.clear();
    peerBuf_.clear();
}

void TestPbRpcChannel::cleanup()
{
    delete channel_;
    channel_ = nullptr;
    server_.close();
}

// ---------------------------------------------------------------- the frame

void TestPbRpcChannel::headerRoundTrip_data()
{
    QTest::addColumn<int>("framing");
    QTest::addColumn<int>("type");
    QTest::addColumn<int>("method");
    QTest::addColumn<quint32>("length");
    QTest::addColumn<quint32>("callId");
    QTest::addColumn<QByteArray>("bytes");

    QTest::newRow("v1")
        << int(RpcFraming::V1) << 2 << 15 << quint32(5) << quint32(7)
        << QByteArray::fromHex("0002000f00000005");
    QTest::newRow("v2")
        << int(RpcFraming::V2) << 2 << 15 << quint32(5) << quint32(7)
        << QByteArray::fromHex("0002000f0000000500000007");
    QTest::newRow("v2 largest values")
        << int(RpcFraming::V2) << 65535 << 65535 << quint32(0xFFFFFFFF)
        << quint32(0xFFFFFFFF)
        << QByteArray::fromHex("ffffffffffffffffffffffff");
}

void TestPbRpcChannel::headerRoundTrip()
{
    QFETCH(int, framing);
    QFETCH(int, type);
    QFETCH(int, method);
    QFETCH(quint32, length);
    QFETCH(quint32, callId);
    QFETCH(QByteArray, bytes);
    const RpcFraming f = RpcFraming(framing);

    QCOMPARE(rpcHeaderSize(f), int(bytes.size()));

    RpcHeader h;
    h.type = quint16(type);
    h.method = quint16(method);
    h.length = length;
    h.callId = callId;

    // Bytes after the header are not touched (v1 does not write the call id)
    QByteArray out(kRpcHeaderSizeV2, '\xAA');
    writeRpcHeader(out.data(), f, h);
    QCOMPARE(out.left(bytes.size()), bytes);
    QCOMPARE(out.mid(bytes.size()),
             QByteArray(kRpcHeaderSizeV2 - bytes.size(), '\xAA'));

    const RpcHeader back = readRpcHeader(bytes.constData(), f);
    QCOMPARE(int(back.type), type);
    QCOMPARE(int(back.method), method);
    QCOMPARE(back.length, length);
    QCOMPARE(back.callId, f == RpcFraming::V2 ? callId : 0u);
}

void TestPbRpcChannel::transferBudget()
{
    QCOMPARE(rpcTransferBudgetMs(0), qint64(0));
    QCOMPARE(rpcTransferBudgetMs(1), qint64(1));
    QCOMPARE(rpcTransferBudgetMs(256 * 1024), qint64(1000));
    QCOMPARE(rpcTransferBudgetMs(256 * 1024 + 1), qint64(1001));
    QCOMPARE(rpcTransferBudgetMs(4 * 1024 * 1024), qint64(16000));
    // A 4 GiB blob: 4096 * 4 s, no overflow on the way
    QCOMPARE(rpcTransferBudgetMs(quint64(4) * 1024 * 1024 * 1024),
             qint64(16384000));
}

void TestPbRpcChannel::callIdSkipsZero()
{
    QCOMPARE(rpcNextCallId(1), 2u);
    QCOMPARE(rpcNextCallId(0xFFFFFFFEu), 0xFFFFFFFFu);
    QCOMPARE(rpcNextCallId(0xFFFFFFFFu), 1u);
}

void TestPbRpcChannel::controllerConnectionLost()
{
    PbRpcController c(new OstProto::Void, new OstProto::Void);
    QVERIFY(!c.Failed());
    QVERIFY(!c.ConnectionLost());

    c.SetFailed(QString("an error of drone"));
    QVERIFY(c.Failed());
    QVERIFY(!c.ConnectionLost());

    // Lost as well, with the first reason
    c.SetConnectionLost(text(kRpcCallDisconnected));
    QVERIFY(c.Failed());
    QVERIFY(c.ConnectionLost());
    QCOMPARE(c.ErrorString(), QString("an error of drone"));

    c.Reset();
    c.SetConnectionLost(text(kRpcCallDisconnected));
    QVERIFY(c.Failed());
    QVERIFY(c.ConnectionLost());
    QCOMPARE(c.ErrorString(), text(kRpcCallDisconnected));

    c.Reset();
    QVERIFY(!c.Failed());
    QVERIFY(!c.ConnectionLost());

    // Nothing to cancel without a channel
    c.StartCancel();
    QVERIFY(!c.Failed());
}

// ------------------------------------------------ done() once, and deferred

void TestPbRpcChannel::doneRunsOnceOnDisconnect()
{
    connectChannel();

    Call inFlight, queued1, queued2;
    inFlight.start(channel_);
    queued1.start(channel_);
    queued2.start(channel_);
    waitForRequest();

    peer_->disconnectFromHost();

    Call *calls[] = {&inFlight, &queued1, &queued2};
    for (Call *c : calls)
        QTRY_COMPARE(c->closure.runs, 1);
    QTest::qWait(100);
    for (Call *c : calls) {
        QCOMPARE(c->closure.runs, 1);
        QVERIFY(c->controller.Failed());
        QVERIFY(c->controller.ConnectionLost());
        QCOMPARE(c->controller.ErrorString(), text(kRpcCallDisconnected));
    }
}

void TestPbRpcChannel::doneRunsOnceOnTimeout()
{
    channel_->setCallTimeout(200);
    connectChannel();
    QSignalSpy timedOut(channel_, &PbRpcChannel::callTimedOut);

    Call inFlight, queued1, queued2;
    inFlight.start(channel_);
    queued1.start(channel_);
    queued2.start(channel_);
    waitForRequest();       // the server reads and says nothing

    Call *calls[] = {&inFlight, &queued1, &queued2};
    for (Call *c : calls)
        QTRY_COMPARE_WITH_TIMEOUT(c->closure.runs, 1, 2000);
    QTest::qWait(300);
    for (Call *c : calls) {
        QCOMPARE(c->closure.runs, 1);
        QVERIFY(c->controller.Failed());
        QVERIFY(c->controller.ConnectionLost());
    }
    QCOMPARE(inFlight.controller.ErrorString(), text(kRpcCallTimedOut));
    QCOMPARE(queued1.controller.ErrorString(), text(kRpcCallDisconnected));
    QCOMPARE(queued2.controller.ErrorString(), text(kRpcCallDisconnected));
    QCOMPARE(timedOut.count(), 1);
    QCOMPARE(timedOut.at(0).at(0).toInt(), int(checkVersionId()));
}

void TestPbRpcChannel::doneRunsOnceOnBadData()
{
    connectChannel();
    QSignalSpy errors(channel_, &PbRpcChannel::error);

    Call inFlight, queued1, queued2;
    inFlight.start(channel_);
    queued1.start(channel_);
    queued2.start(channel_);
    waitForRequest();

    peer_->write(frame(7, checkVersionId(), QByteArray(), 1000));

    Call *calls[] = {&inFlight, &queued1, &queued2};
    for (Call *c : calls)
        QTRY_COMPARE_WITH_TIMEOUT(c->closure.runs, 1, 2000);
    QTest::qWait(100);
    QVERIFY(errors.count() >= 1);
    for (Call *c : calls) {
        QCOMPARE(c->closure.runs, 1);
        QVERIFY(c->controller.Failed());
        QVERIFY(c->controller.ConnectionLost());
        QCOMPARE(c->controller.ErrorString(), text(kRpcCallDisconnected));
    }
}

void TestPbRpcChannel::doneRunsOnceOnDestruction()
{
    connectChannel();

    Call inFlight, queued1, queued2, cancelled;
    inFlight.start(channel_);
    queued1.start(channel_);
    queued2.start(channel_);
    cancelled.start(channel_);
    waitForRequest();

    // A call that has ended, with its done() still waiting its turn
    cancelled.controller.StartCancel();
    QCOMPARE(cancelled.closure.runs, 0);

    delete channel_;
    channel_ = nullptr;

    // The channel runs them as it goes: a queued invocation does not outlive it
    Call *calls[] = {&inFlight, &queued1, &queued2, &cancelled};
    for (Call *c : calls) {
        QCOMPARE(c->closure.runs, 1);
        QVERIFY(c->controller.Failed());
    }
    for (Call *c : {&inFlight, &queued1, &queued2}) {
        QVERIFY(c->controller.ConnectionLost());
        QCOMPARE(c->controller.ErrorString(), text(kRpcCallChannelClosed));
    }
    // Its done() had not run: lost with the channel, with its first reason
    QVERIFY(cancelled.controller.ConnectionLost());
    QCOMPARE(cancelled.controller.ErrorString(), text(kRpcCallCancelled));

    QTest::qWait(100);
    for (Call *c : calls)
        QCOMPARE(c->closure.runs, 1);
}

void TestPbRpcChannel::doneIsDeferred()
{
    // A call that fails inside CallMethod()
    QCOMPARE(channel_->state(), QAbstractSocket::UnconnectedState);
    {
        Call early;
        early.start(channel_);
        QCOMPARE(early.closure.runs, 0);
        QVERIFY(early.controller.Failed());
        QVERIFY(early.controller.ConnectionLost());
        QCOMPARE(early.controller.ErrorString(), text(kRpcCallNotConnected));
        QTRY_COMPARE(early.closure.runs, 1);
    }

    // A reply: done() has not run when the slot of readyRead gets back. The
    // notification that follows the reply is read by the same slot, after the
    // call has ended.
    connectChannel();
    Call call;
    int runsInNotification = -1;
    connect(channel_, &PbRpcChannel::notification, this,
            [&](int, ::google::protobuf::Message *) {
                runsInNotification = call.closure.runs;
            }, Qt::DirectConnection);
    call.start(channel_);
    waitForRequest();
    peer_->write(frame(PB_MSG_TYPE_RESPONSE, checkVersionId(),
                       compatibleBody())
                 + frame(PB_MSG_TYPE_NOTIFY, OstProto::portConfigChanged,
                         notificationBody(1)));
    peer_->flush();

    QTRY_COMPARE(runsInNotification, 0);
    QTRY_COMPARE(call.closure.runs, 1);
    QVERIFY(!call.controller.Failed());
    QVERIFY(!call.controller.ConnectionLost());
}

// A reply is in, and the connection is lost before its done() gets to run (the
// slot of a notification that follows the reply closes it): the state the
// done() works on goes with the connection, so the call counts as lost
void TestPbRpcChannel::replyThenDisconnectBeforeDoneIsLost()
{
    connectChannel();
    QSignalSpy disconnected(channel_, &PbRpcChannel::disconnected);
    connect(channel_, &PbRpcChannel::notification, this,
            [this](int, ::google::protobuf::Message *) {
                // No data waits to be written: it disconnects at once
                channel_->tearDown();
            }, Qt::DirectConnection);

    Call call("getPortIdList");
    call.start(channel_);
    waitForRequest();
    peer_->write(frame(PB_MSG_TYPE_RESPONSE, Call::methodId("getPortIdList"),
                       portIdsBody({1}))
                 + frame(PB_MSG_TYPE_NOTIFY, OstProto::portConfigChanged,
                         notificationBody(1)));
    peer_->flush();

    QTRY_VERIFY(disconnected.count() >= 1);
    QTRY_COMPARE(call.closure.runs, 1);
    QVERIFY(call.controller.Failed());
    QVERIFY(call.controller.ConnectionLost());
    QCOMPARE(call.controller.ErrorString(), text(kRpcCallDisconnected));
}

// The same with an error of drone: the callback must not take its failure path,
// which works on the ports that went with the connection
void TestPbRpcChannel::errorThenDisconnectBeforeDoneIsLost()
{
    connectChannel();
    QSignalSpy disconnected(channel_, &PbRpcChannel::disconnected);
    connect(channel_, &PbRpcChannel::notification, this,
            [this](int, ::google::protobuf::Message *) {
                channel_->tearDown();
            }, Qt::DirectConnection);

    Call call("getPortIdList");
    call.start(channel_);
    waitForRequest();
    peer_->write(frame(PB_MSG_TYPE_ERROR, Call::methodId("getPortIdList"),
                       "drone says no")
                 + frame(PB_MSG_TYPE_NOTIFY, OstProto::portConfigChanged,
                         notificationBody(1)));
    peer_->flush();

    QTRY_VERIFY(disconnected.count() >= 1);
    QTRY_COMPARE(call.closure.runs, 1);
    QVERIFY(call.controller.Failed());
    QVERIFY(call.controller.ConnectionLost());
    QCOMPARE(call.controller.ErrorString(), QString("drone says no"));
}

// checkVersion is the exception: its reply works on no state of the connection,
// and drone closes right after refusing a token, so the reply must reach done()
void TestPbRpcChannel::checkVersionReplyThenDisconnectIsKept()
{
    connectChannel();
    QSignalSpy disconnected(channel_, &PbRpcChannel::disconnected);
    connect(channel_, &PbRpcChannel::notification, this,
            [this](int, ::google::protobuf::Message *) {
                channel_->tearDown();
            }, Qt::DirectConnection);

    Call call;
    call.start(channel_);
    waitForRequest();
    peer_->write(frame(PB_MSG_TYPE_RESPONSE, checkVersionId(),
                       compatibleBody())
                 + frame(PB_MSG_TYPE_NOTIFY, OstProto::portConfigChanged,
                         notificationBody(1)));
    peer_->flush();

    QTRY_VERIFY(disconnected.count() >= 1);
    QTRY_COMPARE(call.closure.runs, 1);
    QVERIFY(!call.controller.Failed());
    QVERIFY(!call.controller.ConnectionLost());
}

// The done() of a call that opens a modal dialog (an event loop) does not stop
// the next call: it has already been sent, and its done() runs inside that loop
void TestPbRpcChannel::modalInDoneDoesNotStallNextCall()
{
    connectChannel();

    QElapsedTimer clock;
    qint64 secondDoneAt = -1;
    FunctionClosure secondDone([&]() { secondDoneAt = clock.elapsed(); });
    FunctionClosure firstDone([&]() {
        QEventLoop loop;
        QTimer::singleShot(1000, &loop, &QEventLoop::quit);
        // drone answers the second call while the dialog is open
        QTimer::singleShot(100, peer_, [this]() {
            peer_->write(frame(PB_MSG_TYPE_RESPONSE, checkVersionId(),
                               compatibleBody()));
            peer_->flush();
        });
        loop.exec();
    });

    Call first, second;
    first.start(channel_, &firstDone);
    second.start(channel_, &secondDone);
    waitForRequest();

    peer_->write(frame(PB_MSG_TYPE_RESPONSE, checkVersionId(),
                       compatibleBody()));
    peer_->flush();
    clock.start();

    QTRY_COMPARE_WITH_TIMEOUT(secondDone.runs, 1, 3000);
    QVERIFY2(secondDoneAt >= 0 && secondDoneAt < 900,
             qPrintable(QString::number(secondDoneAt)));
    QVERIFY(!second.controller.Failed());
    QTRY_COMPARE_WITH_TIMEOUT(firstDone.runs, 1, 3000);
    QCOMPARE(secondDone.runs, 1);
}

// ---------------------------------------------------------------- deadlines

// Nothing but the headers of the reply extends the deadline: a drone that sends
// a byte now and then does not keep the call alive
void TestPbRpcChannel::slowServerCannotKeepCallAlive()
{
    channel_->setCallTimeout(500);
    connectChannel();

    // From the send: the deadline starts there
    QElapsedTimer clock;
    qint64 doneAt = -1;
    FunctionClosure done([&]() { doneAt = clock.elapsed(); });
    Call call;
    clock.start();
    call.start(channel_, &done);
    waitForRequest();

    const QByteArray message = frame(PB_MSG_TYPE_RESPONSE, checkVersionId(),
                                     compatibleBody(QByteArray(60, 'n')));
    peer_->write(message.left(PB_HDR_SIZE));
    peer_->flush();
    for (int i = PB_HDR_SIZE; i < message.size() && done.runs == 0
                              && clock.elapsed() < 3000; i++) {
        peer_->write(message.mid(i, 1));
        peer_->flush();
        QTest::qWait(100);
    }

    QTRY_COMPARE_WITH_TIMEOUT(done.runs, 1, 2000);
    // 500 ms of budget; the bytes, if they extended it, would take 6 s
    QVERIFY2(doneAt >= 400 && doneAt < 1500, qPrintable(QString::number(doneAt)));
    QVERIFY(call.controller.Failed());
    QVERIFY(call.controller.ConnectionLost());
    QCOMPARE(call.controller.ErrorString(), text(kRpcCallTimedOut));
}

// The header of a binary blob extends the deadline to the time its body needs
// at kMinBlobRate (4 MiB: 16 s), which a call timeout of 1 s would not allow
void TestPbRpcChannel::blobDeadlineScalesWithLength()
{
    channel_->setCallTimeout(1000);
    connectChannel();
    QSignalSpy timedOut(channel_, &PbRpcChannel::callTimedOut);

    QBuffer blob;
    QVERIFY(blob.open(QIODevice::WriteOnly));
    Call call;
    call.controller.setBinaryBlob(&blob);
    call.start(channel_);
    waitForRequest();

    const int total = 4 * 1024 * 1024;
    peer_->write(frame(PB_MSG_TYPE_BINBLOB, checkVersionId(), QByteArray(),
                       total));
    // 1 MiB/s
    const QByteArray piece(256 * 1024, 'z');
    for (int i = 0; i < total / piece.size(); i++) {
        peer_->write(piece);
        peer_->flush();
        QTest::qWait(250);
    }

    QTRY_COMPARE_WITH_TIMEOUT(call.closure.runs, 1, 3000);
    QVERIFY(!call.controller.Failed());
    QCOMPARE(blob.data().size(), qsizetype(total));
    QCOMPARE(timedOut.count(), 0);
}

// Only the first call in flight has a deadline, and it starts when the call
// before it ends: drone serves in order, so the third of three slow calls does
// not expire waiting for the other two
void TestPbRpcChannel::deadlineStartsWhenPreviousEnds()
{
    channel_->setCallTimeout(1000);
    negotiateV2();
    QSignalSpy timedOut(channel_, &PbRpcChannel::callTimedOut);

    Call a("getPortIdList"), b("getPortIdList"), c("getPortIdList");
    a.start(channel_);
    b.start(channel_);
    c.start(channel_);
    QTRY_COMPARE(pollSeen(RpcFraming::V2), 3);

    // 700 ms for each one: 2.1 s in all, over the 1 s of a single call
    for (int i = 0; i < 3; i++) {
        QTest::qWait(700);
        replyV2(seen_[size_t(i)], portIdsBody({quint32(i)}));
    }

    QTRY_COMPARE(c.closure.runs, 1);
    for (Call *call : {&a, &b, &c}) {
        QCOMPARE(call->closure.runs, 1);
        QVERIFY(!call->controller.Failed());
    }
    QCOMPARE(timedOut.count(), 0);
    QCOMPARE(channel_->state(), QAbstractSocket::ConnectedState);
}

// ----------------------------------------------------------------------- v2

// checkVersion goes alone: what is called while it is in flight does not leave
// until its reply has switched the frame, and then it leaves in v2
void TestPbRpcChannel::checkVersionAloneOnTheWire()
{
    connectChannel();

    Call cv("checkVersion", kRpcFeatureCallId);
    Call other("getPortIdList");
    cv.start(channel_);
    other.start(channel_);

    QTRY_COMPARE(pollSeen(RpcFraming::V1), 1);
    QTest::qWait(150);
    QCOMPARE(pollSeen(RpcFraming::V1), 1);
    QVERIFY(peerBuf_.isEmpty());
    QCOMPARE(int(seen_[0].h.method), int(checkVersionId()));

    peer_->write(frame(PB_MSG_TYPE_RESPONSE, checkVersionId(),
                       compatibleBody(QByteArray(), kRpcFeatureCallId)));
    peer_->flush();
    QTRY_COMPARE(cv.closure.runs, 1);
    QCOMPARE(int(channel_->framing()), int(RpcFraming::V2));

    QTRY_COMPARE(pollSeen(RpcFraming::V2), 2);
    QCOMPARE(int(seen_[1].h.type), PB_MSG_TYPE_REQUEST);
    QCOMPARE(int(seen_[1].h.method), int(other.methodIndex()));
    QCOMPARE(seen_[1].h.length, 0u);
    QVERIFY(seen_[1].h.callId != 0);
    QVERIFY(peerBuf_.isEmpty());
}

// drone that does not answer rpc_features: the connection stays in v1, and the
// requests have the header of 8 bytes and nothing else
void TestPbRpcChannel::v1PeerStaysV1()
{
    connectChannel();

    Call cv("checkVersion", kRpcFeatureCallId);
    cv.start(channel_);
    QTRY_COMPARE(pollSeen(RpcFraming::V1), 1);
    peer_->write(frame(PB_MSG_TYPE_RESPONSE, checkVersionId(),
                       compatibleBody()));
    peer_->flush();
    QTRY_COMPARE(cv.closure.runs, 1);
    QCOMPARE(int(channel_->framing()), int(RpcFraming::V1));

    Call next("getPortIdList");
    next.start(channel_);
    QTRY_COMPARE(peer_->bytesAvailable(), qint64(PB_HDR_SIZE));
    QTest::qWait(100);
    QCOMPARE(peer_->bytesAvailable(), qint64(PB_HDR_SIZE));
    const QByteArray raw = peer_->readAll();
    QCOMPARE(raw, frame(PB_MSG_TYPE_REQUEST, quint16(next.methodIndex()),
                        QByteArray()));
    QCOMPARE(int(channel_->framing()), int(RpcFraming::V1));
}

// The secret of a lease does not reach the log of the client
void TestPbRpcChannel::leaseIdOfAReplyIsNotLogged()
{
    static QStringList logged;
    logged.clear();
    const auto previous = qInstallMessageHandler(
        [](QtMsgType, const QMessageLogContext &, const QString &text) {
            logged << text;
        });
    const auto restore = qScopeGuard([previous]() {
        qInstallMessageHandler(previous);
    });

    connectChannel();
    Call acquire("acquireLease");
    acquire.start(channel_);
    QTRY_COMPARE(pollSeen(RpcFraming::V1), 1);
    OstProto::LeaseReply reply;
    reply.set_lease_id("s3cret-lease-0123");
    reply.set_ttl_ms(30000);
    peer_->write(frame(PB_MSG_TYPE_RESPONSE, quint16(acquire.methodIndex()),
                       QByteArray::fromStdString(reply.SerializeAsString())));
    peer_->flush();
    QTRY_COMPARE(acquire.closure.runs, 1);
    QVERIFY(!acquire.controller.Failed());

    const QString all = logged.join('\n');
    QVERIFY(all.contains("ttl_ms: 30000"));
    QVERIFY(!all.contains("s3cret"));
    QVERIFY(all.contains("lease_id: \"<redacted>\""));
}

// The capabilities bit does not ask for the v2 frame
void TestPbRpcChannel::capabilitiesBitAloneStaysV1()
{
    connectChannel();

    Call cv("checkVersion", kRpcFeatureCallId | kRpcFeatureCapabilities);
    cv.start(channel_);
    QTRY_COMPARE(pollSeen(RpcFraming::V1), 1);
    peer_->write(frame(PB_MSG_TYPE_RESPONSE, checkVersionId(),
                       compatibleBody(QByteArray(), kRpcFeatureCapabilities)));
    peer_->flush();
    QTRY_COMPARE(cv.closure.runs, 1);
    QVERIFY(!cv.controller.Failed());
    QCOMPARE(int(channel_->framing()), int(RpcFraming::V1));

    Call next("getPortIdList");
    next.start(channel_);
    QTRY_COMPARE(pollSeen(RpcFraming::V1), 2);
    QCOMPARE(int(seen_[1].h.method), int(next.methodIndex()));
    QCOMPARE(seen_[1].h.length, 0u);
    QTest::qWait(100);
    QCOMPARE(pollSeen(RpcFraming::V1), 2);
    QVERIFY(peerBuf_.isEmpty());
}

void TestPbRpcChannel::responsesMatchedById()
{
    negotiateV2();

    Call a("getPortIdList"), b("getPortIdList");
    a.start(channel_);
    b.start(channel_);
    QTRY_COMPARE(pollSeen(RpcFraming::V2), 2);
    QVERIFY(seen_[0].h.callId != 0);
    QVERIFY(seen_[0].h.callId != seen_[1].h.callId);

    // In the reverse order, each one with its own content
    replyV2(seen_[1], portIdsBody({20}));
    QTRY_COMPARE(b.closure.runs, 1);
    QCOMPARE(a.closure.runs, 0);
    replyV2(seen_[0], portIdsBody({10}));
    QTRY_COMPARE(a.closure.runs, 1);

    QVERIFY(!a.controller.Failed());
    QVERIFY(!b.controller.Failed());
    QCOMPARE(a.portIds().port_id_size(), 1);
    QCOMPARE(a.portIds().port_id(0).id(), 10u);
    QCOMPARE(b.portIds().port_id_size(), 1);
    QCOMPARE(b.portIds().port_id(0).id(), 20u);
}

void TestPbRpcChannel::unknownCallIdAborts_data()
{
    QTest::addColumn<int>("type");
    QTest::addColumn<quint32>("callId");

    QTest::newRow("id without a call") << int(PB_MSG_TYPE_RESPONSE)
                                       << quint32(99);
    QTest::newRow("id 0 in a response") << int(PB_MSG_TYPE_RESPONSE)
                                        << quint32(0);
    QTest::newRow("notification with an id") << int(PB_MSG_TYPE_NOTIFY)
                                             << quint32(5);
}

void TestPbRpcChannel::unknownCallIdAborts()
{
    QFETCH(int, type);
    QFETCH(quint32, callId);

    negotiateV2();
    QSignalSpy errors(channel_, &PbRpcChannel::error);
    QSignalSpy disconnected(channel_, &PbRpcChannel::disconnected);

    Call call("getPortIdList");
    call.start(channel_);
    QTRY_COMPARE(pollSeen(RpcFraming::V2), 1);

    if (type == PB_MSG_TYPE_NOTIFY)
        peer_->write(frameV2(PB_MSG_TYPE_NOTIFY, OstProto::portConfigChanged,
                             notificationBody(1), callId));
    else
        peer_->write(frameV2(PB_MSG_TYPE_RESPONSE, seen_[0].h.method,
                             portIdsBody({1}), callId));
    peer_->flush();

    QTRY_VERIFY_WITH_TIMEOUT(errors.count() >= 1, 2000);
    QCOMPARE(errors.at(0).at(0).value<QAbstractSocket::SocketError>(),
             QAbstractSocket::SslInvalidUserDataError);
    QTRY_VERIFY_WITH_TIMEOUT(disconnected.count() >= 1, 2000);
    QTRY_COMPARE(call.closure.runs, 1);
    QVERIFY(call.controller.Failed());
    QVERIFY(call.controller.ConnectionLost());
    QCOMPARE(call.controller.ErrorString(), text(kRpcCallDisconnected));
    QCOMPARE(int(channel_->framing()), int(RpcFraming::V1));
}

// 8 requests leave without waiting for replies, the rest wait; every reply
// lets one more out, and the done()s run in the order the calls ended
void TestPbRpcChannel::pipelinedCallsKeepOrder()
{
    negotiateV2();

    std::vector<int> order;
    std::vector<std::unique_ptr<FunctionClosure>> closures;
    std::vector<std::unique_ptr<Call>> calls;
    for (int i = 0; i < 10; i++) {
        closures.push_back(std::make_unique<FunctionClosure>(
            [&order, i]() { order.push_back(i); }));
        calls.push_back(std::make_unique<Call>("getPortIdList"));
        calls.back()->start(channel_, closures.back().get());
    }

    QTRY_COMPARE(pollSeen(RpcFraming::V2), 8);
    QTest::qWait(150);
    QCOMPARE(pollSeen(RpcFraming::V2), 8);
    for (int i = 1; i < 8; i++)
        QCOMPARE(seen_[size_t(i)].h.callId, seen_[0].h.callId + quint32(i));

    // The first reply frees a place for the ninth, and the next one for the
    // tenth (and no more)
    replyV2(seen_[0], portIdsBody({0}));
    QTRY_COMPARE(pollSeen(RpcFraming::V2), 9);
    replyV2(seen_[1], portIdsBody({1}));
    QTRY_COMPARE(pollSeen(RpcFraming::V2), 10);
    QCOMPARE(seen_[8].h.callId, seen_[0].h.callId + 8);
    QCOMPARE(seen_[9].h.callId, seen_[0].h.callId + 9);

    for (int i = 2; i < 10; i++)
        replyV2(seen_[size_t(i)], portIdsBody({quint32(i)}));

    QTRY_COMPARE(int(order.size()), 10);
    for (int i = 0; i < 10; i++) {
        QCOMPARE(order[size_t(i)], i);
        QVERIFY(!calls[size_t(i)]->controller.Failed());
        QCOMPARE(calls[size_t(i)]->portIds().port_id(0).id(), quint32(i));
    }
}

// A call cancelled while in flight ends at once, and its reply, when it comes,
// is read and dropped: it is not taken for the reply of another call
void TestPbRpcChannel::cancelledCallDropsLateResponse()
{
    negotiateV2();
    QSignalSpy errors(channel_, &PbRpcChannel::error);

    Call a("getPortIdList"), b("getPortIdList");
    a.start(channel_);
    b.start(channel_);
    QTRY_COMPARE(pollSeen(RpcFraming::V2), 2);

    a.controller.StartCancel();
    QCOMPARE(a.closure.runs, 0);            // deferred, like any other
    QTRY_COMPARE(a.closure.runs, 1);
    QVERIFY(a.controller.Failed());
    QVERIFY(!a.controller.ConnectionLost());
    QCOMPARE(a.controller.ErrorString(), text(kRpcCallCancelled));

    replyV2(seen_[0], portIdsBody({1, 2, 3}));      // the late reply
    replyV2(seen_[1], portIdsBody({7}));
    QTRY_COMPARE(b.closure.runs, 1);
    QVERIFY(!b.controller.Failed());
    QCOMPARE(b.portIds().port_id_size(), 1);
    QCOMPARE(b.portIds().port_id(0).id(), 7u);
    QCOMPARE(a.portIds().port_id_size(), 0);        // never written
    QCOMPARE(a.closure.runs, 1);

    // The next call gets its own reply
    Call c("getPortIdList");
    c.start(channel_);
    QTRY_COMPARE(pollSeen(RpcFraming::V2), 3);
    replyV2(seen_[2], portIdsBody({9, 9}));
    QTRY_COMPARE(c.closure.runs, 1);
    QCOMPARE(c.portIds().port_id_size(), 2);
    QCOMPARE(a.closure.runs, 1);
    QCOMPARE(errors.count(), 0);
    QCOMPARE(channel_->state(), QAbstractSocket::ConnectedState);
}

// The place of a cancelled call in the window is free only when its reply has
// come (the limit stays honest)
void TestPbRpcChannel::cancelledInFlightStillCountsUntilReply()
{
    negotiateV2();

    std::vector<std::unique_ptr<Call>> calls;
    for (int i = 0; i < kMaxCallsInFlight + 1; i++) {
        calls.push_back(std::make_unique<Call>("getPortIdList"));
        calls.back()->start(channel_);
    }
    QTRY_COMPARE(pollSeen(RpcFraming::V2), kMaxCallsInFlight);

    calls[0]->controller.StartCancel();
    QTRY_COMPARE(calls[0]->closure.runs, 1);
    QTest::qWait(150);
    QCOMPARE(pollSeen(RpcFraming::V2), kMaxCallsInFlight);

    replyV2(seen_[0], portIdsBody({}));
    QTRY_COMPARE(pollSeen(RpcFraming::V2), kMaxCallsInFlight + 1);
    QCOMPARE(calls[0]->closure.runs, 1);
}

// If the reply to a cancelled checkVersion switches the frame (drone has
// switched when it sent it), the channel must still follow
void TestPbRpcChannel::cancelledCheckVersionStillSwitchesFraming()
{
    connectChannel();
    QSignalSpy errors(channel_, &PbRpcChannel::error);

    Call cv("checkVersion", kRpcFeatureCallId);
    cv.start(channel_);
    QTRY_COMPARE(pollSeen(RpcFraming::V1), 1);
    cv.controller.StartCancel();
    QTRY_COMPARE(cv.closure.runs, 1);
    QVERIFY(!cv.controller.ConnectionLost());

    peer_->write(frame(PB_MSG_TYPE_RESPONSE, checkVersionId(),
                       compatibleBody(QByteArray(), kRpcFeatureCallId)));
    peer_->flush();
    QTRY_COMPARE(int(channel_->framing()), int(RpcFraming::V2));

    Call next("getPortIdList");
    next.start(channel_);
    QTRY_COMPARE(pollSeen(RpcFraming::V2), 2);
    replyV2(seen_[1], portIdsBody({5}));
    QTRY_COMPARE(next.closure.runs, 1);
    QCOMPARE(next.portIds().port_id(0).id(), 5u);
    QCOMPARE(cv.closure.runs, 1);
    QCOMPARE(errors.count(), 0);
}

void TestPbRpcChannel::cancelBeforeSendRemovesFromQueue()
{
    connectChannel();

    Call first, queued;
    first.start(channel_);
    queued.start(channel_);
    waitForRequest();
    QCOMPARE(peer_->readAll().size(), qsizetype(PB_HDR_SIZE) +
             qsizetype(first.controller.request()->ByteSizeLong()));

    queued.controller.StartCancel();
    QTRY_COMPARE(queued.closure.runs, 1);
    QVERIFY(queued.controller.Failed());
    QVERIFY(!queued.controller.ConnectionLost());
    QCOMPARE(queued.controller.ErrorString(), text(kRpcCallCancelled));

    // The reply to the first call frees the place: the queue is empty
    peer_->write(frame(PB_MSG_TYPE_RESPONSE, checkVersionId(),
                       compatibleBody()));
    peer_->flush();
    QTRY_COMPARE(first.closure.runs, 1);
    QTest::qWait(200);
    QCOMPARE(peer_->bytesAvailable(), qint64(0));
    QCOMPARE(queued.closure.runs, 1);
}

void TestPbRpcChannel::cancelOfFinishedCallDoesNothing()
{
    connectChannel();

    Call call;
    call.start(channel_);
    waitForRequest();
    peer_->write(frame(PB_MSG_TYPE_RESPONSE, checkVersionId(),
                       compatibleBody()));
    peer_->flush();
    QTRY_COMPARE(call.closure.runs, 1);

    call.controller.StartCancel();
    QTest::qWait(100);
    QCOMPARE(call.closure.runs, 1);
    QVERIFY(!call.controller.Failed());
}

void TestPbRpcChannel::framingGoesBackToV1OnDisconnect()
{
    negotiateV2();
    QSignalSpy disconnected(channel_, &PbRpcChannel::disconnected);

    peer_->disconnectFromHost();
    QTRY_VERIFY(disconnected.count() >= 1);
    QCOMPARE(int(channel_->framing()), int(RpcFraming::V1));

    // The next connection starts in v1: checkVersion is a v1 frame
    peer_ = nullptr;
    peerBuf_.clear();
    seen_.clear();
    connectChannel();
    Call cv("checkVersion", kRpcFeatureCallId);
    cv.start(channel_);
    QTRY_COMPARE(pollSeen(RpcFraming::V1), 1);
    QCOMPARE(int(seen_[0].h.method), int(checkVersionId()));
}

// -------------------------------------------------- the rest, as it was (or
// with the new way a call ends)

void TestPbRpcChannel::silentServerTimesOut()
{
    QCOMPARE(channel_->callTimeout(), 0);   // default: no limit
    channel_->setCallTimeout(-5);
    QCOMPARE(channel_->callTimeout(), 0);   // negative means no limit
    channel_->setCallTimeout(200);
    QCOMPARE(channel_->callTimeout(), 200);

    connectChannel();
    QSignalSpy timedOut(channel_, &PbRpcChannel::callTimedOut);
    QSignalSpy disconnected(channel_, &PbRpcChannel::disconnected);

    Call call;
    call.start(channel_);
    waitForRequest();       // the server reads and says nothing

    QTRY_COMPARE_WITH_TIMEOUT(timedOut.count(), 1, 2000);
    QCOMPARE(timedOut.at(0).at(0).toInt(), int(checkVersionId()));
    QTRY_VERIFY(disconnected.count() >= 1);
    QTRY_COMPARE(call.closure.runs, 1);
    QVERIFY(call.controller.Failed());
    QVERIFY(call.controller.ConnectionLost());
    QCOMPARE(call.controller.ErrorString(), text(kRpcCallTimedOut));
    QCOMPARE(channel_->state(), QAbstractSocket::UnconnectedState);
}

void TestPbRpcChannel::normalReplyStopsTimer()
{
    channel_->setCallTimeout(300);
    connectChannel();
    QSignalSpy timedOut(channel_, &PbRpcChannel::callTimedOut);

    Call call;
    call.start(channel_);
    waitForRequest();
    peer_->write(frame(PB_MSG_TYPE_RESPONSE, checkVersionId(),
                       compatibleBody()));

    QTRY_COMPARE(call.closure.runs, 1);
    QVERIFY(!call.controller.Failed());
    QCOMPARE(call.response().result(),
             OstProto::VersionCompatibility::kCompatible);

    QTest::qWait(900);      // 3x the timeout
    QCOMPARE(timedOut.count(), 0);
    QCOMPARE(channel_->state(), QAbstractSocket::ConnectedState);
}

// A reply that arrives in pieces, as long as it is all in before the deadline
// of the call (the bytes no longer restart it: see slowServerCannotKeepCallAlive)
void TestPbRpcChannel::steadyReplyDoesNotTimeOut()
{
    channel_->setCallTimeout(1000);
    connectChannel();
    QSignalSpy timedOut(channel_, &PbRpcChannel::callTimedOut);

    Call call;
    call.start(channel_);
    waitForRequest();

    // The reply arrives in 6 pieces 100 ms apart (half a second in all)
    const QByteArray notes(60, 'n');
    const QByteArray message = frame(PB_MSG_TYPE_RESPONSE, checkVersionId(),
                                     compatibleBody(notes));
    const int pieces = 6;
    const int pieceSize = (message.size() + pieces - 1) / pieces;
    QElapsedTimer elapsed;
    elapsed.start();
    for (int i = 0; i < pieces; i++) {
        peer_->write(message.mid(i * pieceSize, pieceSize));
        peer_->flush();
        if (i < pieces - 1)
            QTest::qWait(100);
    }

    QTRY_COMPARE(call.closure.runs, 1);
    QVERIFY(elapsed.elapsed() >= 500);
    QCOMPARE(timedOut.count(), 0);
    QVERIFY(!call.controller.Failed());
    QCOMPARE(QByteArray::fromStdString(call.response().notes()), notes);
}

void TestPbRpcChannel::oversizedMessageAborts_data()
{
    QTest::addColumn<int>("type");
    QTest::addColumn<bool>("withCall");

    QTest::newRow("response") << int(PB_MSG_TYPE_RESPONSE) << true;
    QTest::newRow("error") << int(PB_MSG_TYPE_ERROR) << true;
    QTest::newRow("notify") << int(PB_MSG_TYPE_NOTIFY) << false;
}

void TestPbRpcChannel::oversizedMessageAborts()
{
    QFETCH(int, type);
    QFETCH(bool, withCall);

    connectChannel();
    QSignalSpy errors(channel_, &PbRpcChannel::error);
    QSignalSpy disconnected(channel_, &PbRpcChannel::disconnected);

    Call call;
    if (withCall) {
        call.start(channel_);
        waitForRequest();
    }

    // Only the header, declaring one byte more than the limit: no body
    peer_->write(frame(quint16(type), checkVersionId(), QByteArray(),
                       qint64(kMaxRpcMsgLen) + 1));

    QTRY_VERIFY_WITH_TIMEOUT(errors.count() >= 1, 2000);
    QCOMPARE(errors.at(0).at(0).value<QAbstractSocket::SocketError>(),
             QAbstractSocket::SslInvalidUserDataError);
    QTRY_VERIFY(disconnected.count() >= 1);
    if (withCall) {
        QTRY_COMPARE(call.closure.runs, 1);
        QVERIFY(call.controller.Failed());
        QVERIFY(call.controller.ConnectionLost());
    }
    else {
        QCOMPARE(call.closure.runs, 0);
    }
}

void TestPbRpcChannel::messageLimitCanBeLowered_data()
{
    QTest::addColumn<quint32>("limit");
    QTest::addColumn<qint64>("length");
    QTest::addColumn<bool>("accepted");

    QTest::newRow("atTheLimit") << 100u << qint64(100) << true;
    QTest::newRow("overIt") << 100u << qint64(101) << false;
    // It never raises the one of every client
    QTest::newRow("raised") << 0xFFFFFFFFu << qint64(kMaxRpcMsgLen) + 1
                            << false;
}

void TestPbRpcChannel::messageLimitCanBeLowered()
{
    QFETCH(quint32, limit);
    QFETCH(qint64, length);
    QFETCH(bool, accepted);

    channel_->setMaxMessageLength(limit);
    connectChannel();
    QSignalSpy errors(channel_, &PbRpcChannel::error);
    Call call;
    call.start(channel_);
    waitForRequest();

    OstProto::VersionCompatibility reply;
    reply.set_result(OstProto::VersionCompatibility::kCompatible);
    reply.set_notes(std::string(96, 'n'));      // 100 bytes in all
    const QByteArray body = QByteArray::fromStdString(
        reply.SerializeAsString());
    QCOMPARE(body.size(), qsizetype(100));
    peer_->write(frame(PB_MSG_TYPE_RESPONSE, checkVersionId(),
                       accepted ? body : QByteArray(), length));

    QTRY_COMPARE_WITH_TIMEOUT(call.closure.runs, 1, 5000);
    QCOMPARE(call.controller.ConnectionLost(), !accepted);
    QCOMPARE(errors.count(), accepted ? 0 : 1);
}

void TestPbRpcChannel::binaryBlobIsNotLengthLimited()
{
    connectChannel();
    QSignalSpy errors(channel_, &PbRpcChannel::error);
    QSignalSpy disconnected(channel_, &PbRpcChannel::disconnected);

    QBuffer blob;
    QVERIFY(blob.open(QIODevice::WriteOnly));
    Call call;
    call.controller.setBinaryBlob(&blob);
    call.start(channel_);
    waitForRequest();

    // A capture can be larger than any message: it goes to the device of the
    // controller, never to memory
    const QByteArray data(100, 'b');
    peer_->write(frame(PB_MSG_TYPE_BINBLOB, checkVersionId(), data,
                       qint64(kMaxRpcMsgLen) + 1));

    QTRY_COMPARE(blob.data().size(), qsizetype(100));
    QTest::qWait(500);
    QCOMPARE(blob.data(), data);
    QCOMPARE(errors.count(), 0);
    QCOMPARE(disconnected.count(), 0);
    QCOMPARE(channel_->state(), QAbstractSocket::ConnectedState);
    QCOMPARE(call.closure.runs, 0);     // the blob is not complete
}

void TestPbRpcChannel::unexpectedMessageAborts_data()
{
    QTest::addColumn<int>("type");
    QTest::addColumn<bool>("withCall");
    QTest::addColumn<bool>("otherMethod");

    QTest::newRow("errorWithoutCall")
        << int(PB_MSG_TYPE_ERROR) << false << false;
    QTest::newRow("errorOtherMethod")
        << int(PB_MSG_TYPE_ERROR) << true << true;
    QTest::newRow("blobWithoutCall")
        << int(PB_MSG_TYPE_BINBLOB) << false << false;
    QTest::newRow("blobWithoutDevice")
        << int(PB_MSG_TYPE_BINBLOB) << true << false;
}

void TestPbRpcChannel::unexpectedMessageAborts()
{
    QFETCH(int, type);
    QFETCH(bool, withCall);
    QFETCH(bool, otherMethod);

    connectChannel();
    QSignalSpy errors(channel_, &PbRpcChannel::error);
    QSignalSpy disconnected(channel_, &PbRpcChannel::disconnected);

    Call call;      // its controller has no binary blob
    if (withCall) {
        call.start(channel_);
        waitForRequest();
    }

    const quint16 id = otherMethod ? quint16(checkVersionId() + 1)
                                   : checkVersionId();
    peer_->write(frame(quint16(type), id, QByteArray(100, 'x')));

    QTRY_VERIFY_WITH_TIMEOUT(errors.count() >= 1, 2000);
    QCOMPARE(errors.at(0).at(0).value<QAbstractSocket::SocketError>(),
             QAbstractSocket::SslInvalidUserDataError);
    QTRY_VERIFY(disconnected.count() >= 1);
    if (withCall) {
        // The call ends with the connection, not with that message
        QTRY_COMPARE(call.closure.runs, 1);
        QVERIFY(call.controller.ConnectionLost());
        QCOMPARE(call.controller.ErrorString(), text(kRpcCallDisconnected));
    }
    else {
        QCOMPARE(call.closure.runs, 0);
        QVERIFY(!call.controller.Failed());
    }
}

void TestPbRpcChannel::pendingQueueIsBounded()
{
    connectChannel();     // call timeout 0: the server stays silent

    // One call on the wire and kMaxPendingRpcCalls waiting behind it
    std::vector<std::unique_ptr<Call>> calls;
    for (int i = 0; i < kMaxPendingRpcCalls + 1; i++) {
        calls.push_back(std::make_unique<Call>());
        calls.back()->start(channel_);
        QCOMPARE(calls.back()->closure.runs, 0);
    }

    // The next one does not fit: it fails inside CallMethod() (its done() runs
    // deferred, like all of them)
    Call extra;
    extra.start(channel_);
    QCOMPARE(extra.closure.runs, 0);
    QVERIFY(extra.controller.Failed());
    QVERIFY(!extra.controller.ConnectionLost());
    QVERIFY(!extra.controller.ErrorString().isEmpty());
    QTRY_COMPARE(extra.closure.runs, 1);

    for (const auto &c : calls)
        QCOMPARE(c->closure.runs, 0);
    QCOMPARE(channel_->state(), QAbstractSocket::ConnectedState);
}

void TestPbRpcChannel::callWhileUnconnectedFailsAtOnce()
{
    QCOMPARE(channel_->state(), QAbstractSocket::UnconnectedState);

    Call early;
    early.start(channel_);
    QVERIFY(early.controller.Failed());
    QTRY_COMPARE(early.closure.runs, 1);

    // The channel is not left blocked by that call
    connectChannel();
    Call call;
    call.start(channel_);
    waitForRequest();
    peer_->write(frame(PB_MSG_TYPE_RESPONSE, checkVersionId(),
                       compatibleBody()));

    QTRY_COMPARE(call.closure.runs, 1);
    QVERIFY(!call.controller.Failed());
    QCOMPARE(call.response().result(),
             OstProto::VersionCompatibility::kCompatible);
}

void TestPbRpcChannel::timeoutMidResponseLeavesNoStaleState()
{
    channel_->setCallTimeout(200);
    connectChannel();
    QSignalSpy timedOut(channel_, &PbRpcChannel::callTimedOut);
    QSignalSpy disconnected(channel_, &PbRpcChannel::disconnected);

    Call first;
    first.start(channel_);
    waitForRequest();

    // The header and half of the body, and then silence
    const QByteArray notes(60, 'o');
    const QByteArray message = frame(PB_MSG_TYPE_RESPONSE, checkVersionId(),
                                     compatibleBody(notes));
    peer_->write(message.left(PB_HDR_SIZE + (message.size() - PB_HDR_SIZE) / 2));
    peer_->flush();

    QTRY_COMPARE_WITH_TIMEOUT(timedOut.count(), 1, 2000);
    QTRY_VERIFY(disconnected.count() >= 1);
    QTRY_COMPARE(first.closure.runs, 1);
    QVERIFY(first.controller.Failed());
    QCOMPARE(first.controller.ErrorString(), text(kRpcCallTimedOut));

    // Same channel, same server: nothing of the old connection survives
    connectChannel();
    Call second;
    second.start(channel_);
    waitForRequest();
    const QByteArray otherNotes(40, 'p');
    peer_->write(frame(PB_MSG_TYPE_RESPONSE, checkVersionId(),
                       compatibleBody(otherNotes)));

    QTRY_COMPARE(second.closure.runs, 1);
    QVERIFY(!second.controller.Failed());
    QCOMPARE(second.response().result(),
             OstProto::VersionCompatibility::kCompatible);
    QCOMPARE(QByteArray::fromStdString(second.response().notes()), otherNotes);
    QCOMPARE(first.closure.runs, 1);
}

void TestPbRpcChannel::splitHeaderIsReassembled_data()
{
    QTest::addColumn<int>("cut");

    QTest::newRow("1") << 1;
    QTest::newRow("4") << 4;
    QTest::newRow("7") << 7;
    QTest::newRow("8") << 8;
    QTest::newRow("9") << 9;
}

void TestPbRpcChannel::splitHeaderIsReassembled()
{
    QFETCH(int, cut);

    connectChannel();
    QSignalSpy errors(channel_, &PbRpcChannel::error);

    Call call;
    call.start(channel_);
    waitForRequest();

    const QByteArray notes(60, 'n');
    const QByteArray message = frame(PB_MSG_TYPE_RESPONSE, checkVersionId(),
                                     compatibleBody(notes));
    sendPiece(message.left(cut));
    QCOMPARE(call.closure.runs, 0);
    sendPiece(message.mid(cut));

    QTRY_COMPARE(call.closure.runs, 1);
    QVERIFY(!call.controller.Failed());
    QCOMPARE(QByteArray::fromStdString(call.response().notes()), notes);
    QCOMPARE(errors.count(), 0);
    QCOMPARE(channel_->state(), QAbstractSocket::ConnectedState);
}

void TestPbRpcChannel::replyByteByByte()
{
    connectChannel();
    QSignalSpy errors(channel_, &PbRpcChannel::error);

    Call call;
    call.start(channel_);
    waitForRequest();

    const QByteArray notes(20, 'n');
    const QByteArray message = frame(PB_MSG_TYPE_RESPONSE, checkVersionId(),
                                     compatibleBody(notes));
    for (int i = 0; i < message.size(); i++) {
        peer_->write(message.mid(i, 1));
        peer_->flush();
        QTest::qWait(10);
    }

    QTRY_COMPARE(call.closure.runs, 1);
    QVERIFY(!call.controller.Failed());
    QCOMPARE(QByteArray::fromStdString(call.response().notes()), notes);
    QCOMPARE(errors.count(), 0);
}

void TestPbRpcChannel::messageAndNextHeaderInOneWrite()
{
    connectChannel();
    collectNotifications();
    QSignalSpy errors(channel_, &PbRpcChannel::error);

    Call call;
    call.start(channel_);
    waitForRequest();

    const QByteArray reply = frame(PB_MSG_TYPE_RESPONSE, checkVersionId(),
                                   compatibleBody());
    sendPiece(frame(PB_MSG_TYPE_NOTIFY, OstProto::portConfigChanged,
                    notificationBody(3)) + reply.left(3));
    QCOMPARE(call.closure.runs, 0);
    sendPiece(reply.mid(3));

    QTRY_COMPARE(call.closure.runs, 1);
    QVERIFY(!call.controller.Failed());
    QCOMPARE(int(notifs_.size()), 1);
    QCOMPARE(notifs_[0].type, int(OstProto::portConfigChanged));
    QCOMPARE(notifs_[0].ports, 3);
    QCOMPARE(errors.count(), 0);
}

void TestPbRpcChannel::notificationInPieces()
{
    connectChannel();
    collectNotifications();
    QSignalSpy errors(channel_, &PbRpcChannel::error);

    Call call;
    call.start(channel_);
    waitForRequest();

    const QByteArray notif = frame(PB_MSG_TYPE_NOTIFY,
                                   OstProto::portConfigChanged,
                                   notificationBody(300));
    const int half = PB_HDR_SIZE + (notif.size() - PB_HDR_SIZE) / 2;
    sendPiece(notif.left(half));
    QCOMPARE(int(notifs_.size()), 0);

    sendPiece(notif.mid(half) + frame(PB_MSG_TYPE_RESPONSE, checkVersionId(),
                                      compatibleBody()));

    QTRY_COMPARE(call.closure.runs, 1);
    QVERIFY(!call.controller.Failed());
    QCOMPARE(int(notifs_.size()), 1);
    QCOMPARE(notifs_[0].ports, 300);
    QCOMPARE(errors.count(), 0);
}

void TestPbRpcChannel::errorInPieces()
{
    connectChannel();
    QSignalSpy errors(channel_, &PbRpcChannel::error);

    Call call;
    call.start(channel_);
    waitForRequest();

    const QByteArray message = frame(PB_MSG_TYPE_ERROR, checkVersionId(),
                                     "drone says no");
    sendPiece(message.left(5));
    sendPiece(message.mid(5, PB_HDR_SIZE + 4 - 5));
    QCOMPARE(call.closure.runs, 0);
    sendPiece(message.mid(PB_HDR_SIZE + 4));

    QTRY_COMPARE(call.closure.runs, 1);
    QVERIFY(call.controller.Failed());
    QVERIFY(!call.controller.ConnectionLost());     // an answer of drone
    QCOMPARE(call.controller.ErrorString(), QString("drone says no"));
    QCOMPARE(errors.count(), 0);
}

void TestPbRpcChannel::blobInPieces()
{
    connectChannel();
    QSignalSpy errors(channel_, &PbRpcChannel::error);

    QBuffer blob;
    QVERIFY(blob.open(QIODevice::WriteOnly));
    Call call;
    call.controller.setBinaryBlob(&blob);
    call.start(channel_);
    waitForRequest();
    peer_->readAll();

    QByteArray data(1000, 0);
    for (int i = 0; i < data.size(); i++)
        data[i] = char(i % 251);
    const QByteArray message = frame(PB_MSG_TYPE_BINBLOB, checkVersionId(),
                                     data);
    sendPiece(message.left(6));
    sendPiece(message.mid(6, 400));
    QCOMPARE(call.closure.runs, 0);
    sendPiece(message.mid(406));

    QTRY_COMPARE(call.closure.runs, 1);
    QVERIFY(!call.controller.Failed());
    QCOMPARE(blob.data(), data);

    // Nothing of the blob is left to be read as a header
    Call next;
    next.start(channel_);
    waitForRequest();
    peer_->write(frame(PB_MSG_TYPE_RESPONSE, checkVersionId(),
                       compatibleBody()));
    QTRY_COMPARE(next.closure.runs, 1);
    QVERIFY(!next.controller.Failed());
    QCOMPARE(call.closure.runs, 1);
    QCOMPARE(errors.count(), 0);
}

void TestPbRpcChannel::blobWriteFailureFailsCall()
{
    connectChannel();
    QSignalSpy errors(channel_, &PbRpcChannel::error);

    // A device that cannot be written to
    QBuffer blob;
    QVERIFY(blob.open(QIODevice::ReadOnly));
    Call call;
    call.controller.setBinaryBlob(&blob);
    call.start(channel_);
    waitForRequest();
    peer_->readAll();

    QByteArray data(1000, 0);
    for (int i = 0; i < data.size(); i++)
        data[i] = char(i % 251);
    const QByteArray message = frame(PB_MSG_TYPE_BINBLOB, checkVersionId(),
                                     data);
    // Qt warns about the write; the call failure is logged once
    QTest::ignoreMessage(QtWarningMsg,
                         "QIODevice::write (QBuffer): ReadOnly device");
    QTest::ignoreMessage(QtWarningMsg,
        QRegularExpression("^Failed to write the data received from drone"));
    sendPiece(message.left(6));
    sendPiece(message.mid(6, 400));
    QCOMPARE(call.closure.runs, 0);
    sendPiece(message.mid(406));

    QTRY_COMPARE(call.closure.runs, 1);
    QVERIFY(call.controller.Failed());
    QVERIFY(!call.controller.ErrorString().isEmpty());
    QCOMPARE(errors.count(), 0);

    // The rest of the blob was read: the next call gets its own reply
    Call next;
    next.start(channel_);
    waitForRequest();
    peer_->write(frame(PB_MSG_TYPE_RESPONSE, checkVersionId(),
                       compatibleBody()));
    QTRY_COMPARE(next.closure.runs, 1);
    QVERIFY(!next.controller.Failed());
    QCOMPARE(call.closure.runs, 1);
    QCOMPARE(errors.count(), 0);
}

void TestPbRpcChannel::emptyBlobCompletesCall()
{
    connectChannel();
    QSignalSpy errors(channel_, &PbRpcChannel::error);

    QBuffer blob;
    QVERIFY(blob.open(QIODevice::WriteOnly));
    Call call;
    call.controller.setBinaryBlob(&blob);
    call.start(channel_);
    waitForRequest();

    peer_->write(frame(PB_MSG_TYPE_BINBLOB, checkVersionId(), QByteArray()));

    QTRY_COMPARE(call.closure.runs, 1);
    QVERIFY(!call.controller.Failed());
    QCOMPARE(blob.data().size(), qsizetype(0));
    QCOMPARE(errors.count(), 0);
}

void TestPbRpcChannel::blobBeyond2GiB()
{
    connectChannel();
    QSignalSpy errors(channel_, &PbRpcChannel::error);
    QSignalSpy disconnected(channel_, &PbRpcChannel::disconnected);

    QBuffer blob;
    QVERIFY(blob.open(QIODevice::WriteOnly));
    Call call;
    call.controller.setBinaryBlob(&blob);
    call.start(channel_);
    waitForRequest();

    const QByteArray data(100, 'b');
    peer_->write(frame(PB_MSG_TYPE_BINBLOB, checkVersionId(), data,
                       qint64(0x80000000LL) + 100));

    QTRY_COMPARE(blob.data().size(), qsizetype(100));
    QTest::qWait(500);
    QCOMPARE(blob.data(), data);
    QCOMPARE(errors.count(), 0);
    QCOMPARE(disconnected.count(), 0);
    QCOMPARE(channel_->state(), QAbstractSocket::ConnectedState);
    QCOMPARE(call.closure.runs, 0);     // the blob is not complete
}

void TestPbRpcChannel::unexpectedResponseAborts_data()
{
    QTest::addColumn<bool>("withCall");
    QTest::addColumn<bool>("otherMethod");

    QTest::newRow("withoutCall") << false << false;
    QTest::newRow("otherMethod") << true << true;
}

void TestPbRpcChannel::unexpectedResponseAborts()
{
    QFETCH(bool, withCall);
    QFETCH(bool, otherMethod);

    connectChannel();
    QSignalSpy errors(channel_, &PbRpcChannel::error);
    QSignalSpy disconnected(channel_, &PbRpcChannel::disconnected);

    Call call;
    if (withCall) {
        call.start(channel_);
        waitForRequest();
    }

    const quint16 id = otherMethod ? quint16(checkVersionId() + 1)
                                   : checkVersionId();
    peer_->write(frame(PB_MSG_TYPE_RESPONSE, id, compatibleBody()));

    QTRY_VERIFY_WITH_TIMEOUT(errors.count() >= 1, 2000);
    QCOMPARE(errors.at(0).at(0).value<QAbstractSocket::SocketError>(),
             QAbstractSocket::SslInvalidUserDataError);
    QTRY_VERIFY_WITH_TIMEOUT(disconnected.count() >= 1, 2000);
    if (withCall) {
        QTRY_COMPARE(call.closure.runs, 1);
        QVERIFY(call.controller.ConnectionLost());
    }
    else {
        QCOMPARE(call.closure.runs, 0);
    }
}

void TestPbRpcChannel::unknownTypeAbortsAtHeader()
{
    connectChannel();
    QSignalSpy errors(channel_, &PbRpcChannel::error);
    QSignalSpy disconnected(channel_, &PbRpcChannel::disconnected);

    // Only a header of an unknown type that declares a body: it must not wait
    peer_->write(frame(7, checkVersionId(), QByteArray(), 1000));

    QTRY_VERIFY_WITH_TIMEOUT(errors.count() >= 1, 2000);
    QCOMPARE(errors.at(0).at(0).value<QAbstractSocket::SocketError>(),
             QAbstractSocket::SslInvalidUserDataError);
    QTRY_VERIFY_WITH_TIMEOUT(disconnected.count() >= 1, 2000);
}

void TestPbRpcChannel::malformedReplyFailsCall()
{
    connectChannel();
    QSignalSpy errors(channel_, &PbRpcChannel::error);

    Call call;
    call.start(channel_);
    waitForRequest();
    // A valid required field and then garbage: a parser that ignores its
    // result leaves a reply that looks complete
    peer_->write(frame(PB_MSG_TYPE_RESPONSE, checkVersionId(),
                       compatibleBody() + garbageBody()));

    QTRY_COMPARE(call.closure.runs, 1);
    QVERIFY(call.controller.Failed());
    QVERIFY(call.controller.ErrorString().contains("Malformed"));
    QCOMPARE(channel_->state(), QAbstractSocket::ConnectedState);

    Call next;
    next.start(channel_);
    peer_->readAll();
    QTest::qWait(50);
    peer_->write(frame(PB_MSG_TYPE_RESPONSE, checkVersionId(),
                       compatibleBody()));
    QTRY_COMPARE(next.closure.runs, 1);
    QVERIFY(!next.controller.Failed());
    QCOMPARE(call.closure.runs, 1);
    QCOMPARE(errors.count(), 0);
}

void TestPbRpcChannel::malformedNotificationIsDropped()
{
    connectChannel();
    collectNotifications();
    QSignalSpy errors(channel_, &PbRpcChannel::error);

    peer_->write(frame(PB_MSG_TYPE_NOTIFY, OstProto::portConfigChanged,
                       garbageBody())
                 + frame(PB_MSG_TYPE_NOTIFY, OstProto::portConfigChanged,
                         notificationBody(2)));

    QTRY_COMPARE(int(notifs_.size()), 1);
    QTest::qWait(200);
    QCOMPARE(int(notifs_.size()), 1);
    QCOMPARE(notifs_[0].ports, 2);
    QCOMPARE(errors.count(), 0);
    QCOMPARE(channel_->state(), QAbstractSocket::ConnectedState);
}

// The done() of a call drops the connection (it runs deferred, with the next
// call already sent): nothing of the old connection is left for the next one
void TestPbRpcChannel::doneThatTearsDownLeavesNoStaleState()
{
    connectChannel();
    QSignalSpy errors(channel_, &PbRpcChannel::error);
    QSignalSpy disconnected(channel_, &PbRpcChannel::disconnected);

    TearDownClosure tearDown(channel_);
    Call call, queued;
    call.start(channel_, &tearDown);
    queued.start(channel_);
    waitForRequest();
    peer_->readAll();

    peer_->write(frame(PB_MSG_TYPE_RESPONSE, checkVersionId(),
                       compatibleBody()));

    QTRY_VERIFY_WITH_TIMEOUT(disconnected.count() >= 1, 2000);
    QTest::qWait(200);
    QCOMPARE(tearDown.runs, 1);
    QCOMPARE(errors.count(), 0);
    QCOMPARE(channel_->state(), QAbstractSocket::UnconnectedState);

    // The call that had already been sent ended with the connection
    QTRY_COMPARE(queued.closure.runs, 1);
    QVERIFY(queued.controller.ConnectionLost());

    // A new connection is a clean one
    peer_ = nullptr;
    connectChannel();
    Call fresh;
    fresh.start(channel_);
    waitForRequest();
    peer_->write(frame(PB_MSG_TYPE_RESPONSE, checkVersionId(),
                       compatibleBody()));
    QTRY_COMPARE(fresh.closure.runs, 1);
    QVERIFY(!fresh.controller.Failed());
    QCOMPARE(tearDown.runs, 1);
    QCOMPARE(queued.closure.runs, 1);
    QCOMPARE(errors.count(), 0);
}

// A done() that spins the event loop (a modal dialog) sees the connection
// drop and come back with a new call in flight: finishing the old call must
// leave that new call alone
void TestPbRpcChannel::resetDuringDoneKeepsTheNewCall()
{
    connectChannel();
    QSignalSpy errors(channel_, &PbRpcChannel::error);

    Call second;
    QTcpSocket *newPeer = nullptr;
    bool doneFinished = false;
    FunctionClosure firstDone([&]() {
        channel_->tearDown();
        QTRY_COMPARE_WITH_TIMEOUT(channel_->state(),
                                  QAbstractSocket::UnconnectedState, 2000);

        channel_->establish();
        QTRY_VERIFY_WITH_TIMEOUT(server_.hasPendingConnections(), 2000);
        newPeer = server_.nextPendingConnection();
        QVERIFY(newPeer != nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(channel_->state(),
                                  QAbstractSocket::ConnectedState, 2000);

        second.start(channel_);
        QTRY_VERIFY_WITH_TIMEOUT(newPeer->bytesAvailable() > 0, 2000);
        newPeer->readAll();
        doneFinished = true;
    });

    Call first;
    first.start(channel_, &firstDone);
    waitForRequest();
    peer_->write(frame(PB_MSG_TYPE_RESPONSE, checkVersionId(),
                       compatibleBody()));

    QTRY_VERIFY_WITH_TIMEOUT(doneFinished, 5000);
    QCOMPARE(firstDone.runs, 1);
    QVERIFY(newPeer != nullptr);

    // Now drone answers the call of the new connection
    newPeer->write(frame(PB_MSG_TYPE_RESPONSE, checkVersionId(),
                         compatibleBody()));
    newPeer->flush();

    QTRY_COMPARE_WITH_TIMEOUT(second.closure.runs, 1, 2000);
    QVERIFY(!second.controller.Failed());
    QCOMPARE(errors.count(), 0);
    QCOMPARE(firstDone.runs, 1);
    QCOMPARE(channel_->state(), QAbstractSocket::ConnectedState);
}

// A done() that takes long does not stall the channel (it runs from the event
// loop, not from the read), and the timer of the call that has ended does not
// cut the connection
void TestPbRpcChannel::longDoneDoesNotStallReading()
{
    channel_->setCallTimeout(100);
    connectChannel();
    collectNotifications();
    QSignalSpy errors(channel_, &PbRpcChannel::error);
    QSignalSpy timedOut(channel_, &PbRpcChannel::callTimedOut);
    QSignalSpy disconnected(channel_, &PbRpcChannel::disconnected);

    int during = -1;
    bool doneFinished = false;
    FunctionClosure longDone([&]() {
        QTimer::singleShot(50, peer_, [this]() {
            peer_->write(frame(PB_MSG_TYPE_NOTIFY, OstProto::portConfigChanged,
                               notificationBody(1)));
            peer_->flush();
        });
        QTest::qWait(400);      // 4x the call timeout
        during = int(notifs_.size());
        doneFinished = true;
    });

    Call call;
    call.start(channel_, &longDone);
    waitForRequest();
    peer_->write(frame(PB_MSG_TYPE_RESPONSE, checkVersionId(),
                       compatibleBody()));

    QTRY_VERIFY_WITH_TIMEOUT(doneFinished, 5000);
    QCOMPARE(during, 1);        // read while done() was running
    QCOMPARE(longDone.runs, 1);
    QCOMPARE(int(notifs_.size()), 1);
    QCOMPARE(notifs_[0].type, int(OstProto::portConfigChanged));
    QCOMPARE(notifs_[0].ports, 1);
    QCOMPARE(timedOut.count(), 0);
    QCOMPARE(disconnected.count(), 0);
    QCOMPARE(errors.count(), 0);
    QCOMPARE(channel_->state(), QAbstractSocket::ConnectedState);
}

QTEST_GUILESS_MAIN(TestPbRpcChannel)
#include "tst_pbrpcchannel.moc"
