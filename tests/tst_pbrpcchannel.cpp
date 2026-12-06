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

// Unit tests for the RPC client channel (rpc/pbrpcchannel.cpp): call timeout,
// message length limit, unexpected messages, bounded queue and clean state
// on every connection. The "drone" is a QTcpServer on 127.0.0.1 (no real
// traffic); the calls are real checkVersion calls.

#include "pbrpcchannel.h"
#include "pbrpccontroller.h"
#include "rpcmsglimit.h"
#include "protocol.pb.h"

#include <QHostAddress>
#include <QBuffer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QtEndian>
#include <QtTest>

#include <functional>
#include <memory>
#include <vector>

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

// One checkVersion call: the controller owns the request and the response
class Call
{
public:
    Call()
        : controller(newRequest(), new OstProto::VersionCompatibility)
    {
    }

    // 'other' replaces the closure of the call, if given
    void start(PbRpcChannel *channel,
               ::google::protobuf::Closure *other = nullptr)
    {
        channel->CallMethod(method(), &controller, controller.request(),
                            controller.response(),
                            other ? other : &closure);
    }

    const OstProto::VersionCompatibility &response()
    {
        return *static_cast<OstProto::VersionCompatibility*>(
                    controller.response());
    }

    static const ::google::protobuf::MethodDescriptor *method()
    {
        return OstProto::OstService::descriptor()->FindMethodByName(
                    "checkVersion");
    }

    PbRpcController controller;
    CountingClosure closure;

private:
    static OstProto::VersionInfo *newRequest()
    {
        auto *req = new OstProto::VersionInfo;
        req->set_version("1.3.0");
        return req;
    }
};

// A message as drone sends it: type, method and length (big endian) and the
// body. 'declaredLen' < 0 declares the real length of the body.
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

QByteArray compatibleBody(const QByteArray &notes = QByteArray())
{
    OstProto::VersionCompatibility r;
    r.set_result(OstProto::VersionCompatibility::kCompatible);
    if (!notes.isEmpty())
        r.set_notes(notes.constData(), notes.size());
    return QByteArray::fromStdString(r.SerializeAsString());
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

} // namespace

class TestPbRpcChannel : public QObject
{
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    void silentServerTimesOut();
    void normalReplyStopsTimer();
    void steadyReplyDoesNotTimeOut();
    void oversizedMessageAborts_data();
    void oversizedMessageAborts();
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
    void doneThatTearsDownStopsReading();
    void resetDuringDoneKeepsTheNewCall();
    void longDoneReadsNothingMore();

private:
    // What a notification slot gets (the channel deletes it after the emit)
    struct Notif {
        int type;
        int ports;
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

    QTcpServer server_;
    PbRpcChannel *channel_{nullptr};
    QTcpSocket *peer_{nullptr};
};

void TestPbRpcChannel::init()
{
    QVERIFY(server_.listen(QHostAddress::LocalHost, 0));
    channel_ = new PbRpcChannel("127.0.0.1", server_.serverPort(),
                                OstProto::Notification::default_instance());
    peer_ = nullptr;
    notifs_.clear();
}

void TestPbRpcChannel::cleanup()
{
    delete channel_;
    channel_ = nullptr;
    server_.close();
}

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
    QCOMPARE(call.closure.runs, 0);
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

void TestPbRpcChannel::steadyReplyDoesNotTimeOut()
{
    channel_->setCallTimeout(1000);
    connectChannel();
    QSignalSpy timedOut(channel_, &PbRpcChannel::callTimedOut);

    Call call;
    call.start(channel_);
    waitForRequest();

    // The reply arrives in 6 pieces 200 ms apart (more than the timeout in
    // total), but it never stops advancing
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
            QTest::qWait(200);
    }

    QTRY_COMPARE(call.closure.runs, 1);
    QVERIFY(elapsed.elapsed() > 1000);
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
    QCOMPARE(call.closure.runs, 0);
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
    QCOMPARE(call.closure.runs, 0);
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
    QCOMPARE(call.closure.runs, 0);
    QVERIFY(!call.controller.Failed());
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

    // The next one does not fit: it fails inside CallMethod()
    Call extra;
    extra.start(channel_);
    QCOMPARE(extra.closure.runs, 1);
    QVERIFY(extra.controller.Failed());
    QVERIFY(!extra.controller.ErrorString().isEmpty());

    for (const auto &c : calls)
        QCOMPARE(c->closure.runs, 0);
    QCOMPARE(channel_->state(), QAbstractSocket::ConnectedState);
}

void TestPbRpcChannel::callWhileUnconnectedFailsAtOnce()
{
    QCOMPARE(channel_->state(), QAbstractSocket::UnconnectedState);

    Call early;
    early.start(channel_);
    QCOMPARE(early.closure.runs, 1);
    QVERIFY(early.controller.Failed());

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
    QCOMPARE(first.closure.runs, 0);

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
    QCOMPARE(first.closure.runs, 0);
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
    QCOMPARE(call.closure.runs, 0);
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
    QCOMPARE(call.closure.runs, 0);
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

void TestPbRpcChannel::doneThatTearsDownStopsReading()
{
    connectChannel();
    QSignalSpy errors(channel_, &PbRpcChannel::error);
    QSignalSpy disconnected(channel_, &PbRpcChannel::disconnected);

    TearDownClosure tearDown(channel_);
    Call call;
    call.start(channel_, &tearDown);
    waitForRequest();

    // The second reply would be unexpected, but nobody is left to read it
    const QByteArray reply = frame(PB_MSG_TYPE_RESPONSE, checkVersionId(),
                                   compatibleBody());
    peer_->write(reply + reply);

    QTRY_VERIFY_WITH_TIMEOUT(disconnected.count() >= 1, 2000);
    QTest::qWait(200);
    QCOMPARE(tearDown.runs, 1);
    QCOMPARE(errors.count(), 0);
    QCOMPARE(channel_->state(), QAbstractSocket::UnconnectedState);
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

// While a done() runs nothing more is read from the socket and the timer of
// the call does not cut it
void TestPbRpcChannel::longDoneReadsNothingMore()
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
    QCOMPARE(during, 0);
    QCOMPARE(longDone.runs, 1);

    // The notification waited in the socket and is read once done() is over
    QTRY_COMPARE_WITH_TIMEOUT(int(notifs_.size()), 1, 2000);
    QCOMPARE(notifs_[0].type, int(OstProto::portConfigChanged));
    QCOMPARE(notifs_[0].ports, 1);
    QCOMPARE(timedOut.count(), 0);
    QCOMPARE(disconnected.count(), 0);
    QCOMPARE(errors.count(), 0);
    QCOMPARE(channel_->state(), QAbstractSocket::ConnectedState);
}

QTEST_GUILESS_MAIN(TestPbRpcChannel)
#include "tst_pbrpcchannel.moc"
