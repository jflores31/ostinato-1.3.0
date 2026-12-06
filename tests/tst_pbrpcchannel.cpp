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

// One checkVersion call: the controller owns the request and the response
class Call
{
public:
    Call()
        : controller(newRequest(), new OstProto::VersionCompatibility)
    {
    }

    void start(PbRpcChannel *channel)
    {
        channel->CallMethod(method(), &controller, controller.request(),
                            controller.response(), &closure);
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

private:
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

QTEST_GUILESS_MAIN(TestPbRpcChannel)
#include "tst_pbrpcchannel.moc"
