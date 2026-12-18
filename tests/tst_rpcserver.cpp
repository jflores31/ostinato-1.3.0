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

// Unit tests for the RPC server connection count (rpc/rpcserver.cpp): the
// lastClientDisconnected() signal is emitted once when the last connection
// closes, whoever closes it, and also when the socket of a connection cannot
// be initialized. The server listens on 127.0.0.1 and the clients are
// QTcpSocket created by the test (no real traffic).

#include "pbrpcchannel.h"
#include "pbrpccontroller.h"
#include "rpcframe.h"
#include "rpcserver.h"
#include "rpctoken.h"
#include "versioncheck.h"
#include "protocol.pb.h"

#include <QHostAddress>
#include <QSignalSpy>
#include <QTcpSocket>
#include <QThread>
#include <QTimer>
#include <QtTest>

#include <atomic>
#include <chrono>
#include <vector>

namespace {

// Every method keeps its default implementation (error "Method not
// implemented"); the tests never get to call one
class EmptyService : public OstProto::OstService
{
};

// checkVersion() applies the version check of drone (checkClientVersion()) with
// a token, as MyService does; the other methods keep their default
// implementation
class VersionCheckService : public OstProto::OstService
{
public:
    void checkVersion(::google::protobuf::RpcController *controller,
                      const ::OstProto::VersionInfo *request,
                      ::OstProto::VersionCompatibility *response,
                      ::google::protobuf::Closure *done) override
    {
        applyVersionCheck(checkClientVersion(token, "1.3.0", *request,
                                             response),
                          *request, static_cast<PbRpcController*>(controller));
        done->Run();
    }

    QByteArray token;
};

// Counts the runs of the closure of a call
class CountClosure : public ::google::protobuf::Closure
{
public:
    void Run() override { runs++; }
    int runs{0};
};

// VersionCheckService with a getPortIdList() that answers {42}: at once, after
// 'delayMs' (in the thread of the connection, as a service that replies later
// would), or with a reply of about 64 KiB. It counts its calls.
class PortIdsService : public VersionCheckService
{
public:
    void getPortIdList(::google::protobuf::RpcController *,
                       const ::OstProto::Void *,
                       ::OstProto::PortIdList *response,
                       ::google::protobuf::Closure *done) override
    {
        calls++;
        if (bigReply)
            for (quint32 i = 0; i < 8192; i++)
                response->add_port_id()->set_id(0x10000000u + i);
        else
            response->add_port_id()->set_id(42);

        if (delayMs <= 0) {
            done->Run();
            return;
        }
        auto *context = new QObject;
        QTimer::singleShot(delayMs, context, [done, context]() {
            done->Run();
            delete context;
        });
    }

    std::atomic<int> calls{0};
    int delayMs{0};
    bool bigReply{false};
};

// What a client reads from drone
struct Reply {
    RpcHeader h;
    QByteArray body;
};

QByteArray serialized(const ::google::protobuf::Message &m)
{
    return QByteArray::fromStdString(m.SerializeAsString());
}

QByteArray requestFrame(RpcFraming framing, quint16 method,
                        const QByteArray &body, quint32 callId = 0)
{
    QByteArray out(rpcHeaderSize(framing), 0);
    RpcHeader h;
    h.type = PB_MSG_TYPE_REQUEST;
    h.method = method;
    h.length = quint32(body.size());
    h.callId = callId;
    writeRpcHeader(out.data(), framing, h);
    return out + body;
}

quint16 methodIndex(const char *name)
{
    return quint16(OstProto::OstService::descriptor()
                       ->FindMethodByName(name)->index());
}

// Waits for a whole message from drone
bool readReply(QTcpSocket *s, RpcFraming framing, Reply *out,
               int timeoutMs = 3000)
{
    const int hs = rpcHeaderSize(framing);
    QElapsedTimer clock;
    clock.start();
    while (clock.elapsed() < timeoutMs) {
        if (s->bytesAvailable() >= hs) {
            const RpcHeader h = readRpcHeader(s->peek(hs).constData(), framing);
            if (s->bytesAvailable() >= qint64(hs) + h.length) {
                s->read(hs);
                out->h = h;
                out->body = s->read(h.length);
                return true;
            }
        }
        s->waitForReadyRead(20);
        QCoreApplication::processEvents();
    }
    return false;
}

// incomingConnection() made public to feed it an invalid descriptor
class TestRpcServer : public RpcServer
{
public:
    TestRpcServer() : RpcServer(false) {}
    using RpcServer::incomingConnection;
};

} // namespace

class TestRpcServerCount : public QObject
{
    Q_OBJECT

private slots:
    void init()
    {
        server_ = new TestRpcServer;
        QVERIFY(server_->registerService(&service_, QHostAddress::LocalHost, 0));
    }

    void cleanup()
    {
        for (QTcpSocket *s : clients_) {
            s->abort();
            delete s;
        }
        clients_.clear();
        delete server_;
        server_ = nullptr;
    }

    void lastOfTwoClientsSignalsOnce()
    {
        QSignalSpy last(server_, &RpcServer::lastClientDisconnected);
        QTcpSocket *a = connectClient();
        QTcpSocket *b = connectClient();
        QTRY_COMPARE_WITH_TIMEOUT(server_->connectionCount(), 2, 5000);

        closeClient(a);
        QTRY_COMPARE_WITH_TIMEOUT(server_->connectionCount(), 1, 5000);
        QTest::qWait(200);
        QCOMPARE(last.count(), 0);

        closeClient(b);
        QTRY_COMPARE_WITH_TIMEOUT(server_->connectionCount(), 0, 5000);
        QTRY_COMPARE_WITH_TIMEOUT(last.count(), 1, 5000);
        QTest::qWait(200);
        QCOMPARE(last.count(), 1);
        QCOMPARE(server_->connectionCount(), 0);
    }

    void reconnectAfterLastSignalsAgain()
    {
        QSignalSpy last(server_, &RpcServer::lastClientDisconnected);

        QTcpSocket *a = connectClient();
        QTRY_COMPARE_WITH_TIMEOUT(server_->connectionCount(), 1, 5000);
        closeClient(a);
        QTRY_COMPARE_WITH_TIMEOUT(last.count(), 1, 5000);
        QTest::qWait(200);
        QCOMPARE(last.count(), 1);

        QTcpSocket *b = connectClient();
        QTRY_COMPARE_WITH_TIMEOUT(server_->connectionCount(), 1, 5000);
        closeClient(b);
        QTRY_COMPARE_WITH_TIMEOUT(last.count(), 2, 5000);
        QTest::qWait(200);
        QCOMPARE(last.count(), 2);
        QCOMPARE(server_->connectionCount(), 0);
    }

    void serverSideCloseSignals()
    {
        QSignalSpy last(server_, &RpcServer::lastClientDisconnected);
        QTcpSocket *a = connectClient();
        QTRY_COMPARE_WITH_TIMEOUT(server_->connectionCount(), 1, 5000);

        // Request (type 1) of method 0 (getPortIdList) with an empty body
        // before checkVersion: the server answers and closes the connection
        const char header[8] = { 0, 1, 0, 0, 0, 0, 0, 0 };
        a->write(header, sizeof(header));
        a->flush();

        QTRY_COMPARE_WITH_TIMEOUT(a->state(), QAbstractSocket::UnconnectedState,
                                  5000);
        QTRY_COMPARE_WITH_TIMEOUT(last.count(), 1, 5000);
        QTest::qWait(200);
        QCOMPARE(last.count(), 1);
        QCOMPARE(server_->connectionCount(), 0);
    }

    void failedSocketDoesNotStickCount()
    {
        QSignalSpy last(server_, &RpcServer::lastClientDisconnected);

        server_->incomingConnection(qintptr(-1));

        QTRY_COMPARE_WITH_TIMEOUT(last.count(), 1, 5000);
        QTest::qWait(200);
        QCOMPARE(last.count(), 1);
        QCOMPARE(server_->connectionCount(), 0);
    }

    // The token of drone: a client without it is refused and disconnected
    void authFailureClosesConnection()
    {
        VersionCheckService tokenService;
        tokenService.token = "0123456789abcdef";
        TestRpcServer server;
        QVERIFY(server.registerService(&tokenService, QHostAddress::LocalHost,
                                       0));

        PbRpcChannel channel("127.0.0.1", server.serverPort(),
                             OstProto::Notification::default_instance());
        QSignalSpy disconnected(&channel, &PbRpcChannel::disconnected);
        channel.establish();
        QTRY_COMPARE_WITH_TIMEOUT(channel.state(),
                                  QAbstractSocket::ConnectedState, 5000);

        OstProto::OstService::Stub stub(&channel);
        PbRpcController ctl(versionRequest("1.3.0", QByteArray()),
                            new OstProto::VersionCompatibility);
        CountClosure done;
        stub.checkVersion(&ctl, static_cast<OstProto::VersionInfo*>(
                              ctl.request()),
                          static_cast<OstProto::VersionCompatibility*>(
                              ctl.response()), &done);

        QTRY_COMPARE_WITH_TIMEOUT(done.runs, 1, 2000);
        QVERIFY(!ctl.Failed());
        auto *reply = static_cast<OstProto::VersionCompatibility*>(
                          ctl.response());
        QCOMPARE(reply->result(),
                 OstProto::VersionCompatibility::kIncompatible);
        QVERIFY(reply->auth_failed());
        QTRY_COMPARE_WITH_TIMEOUT(channel.state(),
                                  QAbstractSocket::UnconnectedState, 2000);
        QVERIFY(disconnected.count() >= 1);
    }

    void rightTokenKeepsConnection()
    {
        VersionCheckService tokenService;
        tokenService.token = "0123456789abcdef";
        TestRpcServer server;
        QVERIFY(server.registerService(&tokenService, QHostAddress::LocalHost,
                                       0));

        PbRpcChannel channel("127.0.0.1", server.serverPort(),
                             OstProto::Notification::default_instance());
        channel.establish();
        QTRY_COMPARE_WITH_TIMEOUT(channel.state(),
                                  QAbstractSocket::ConnectedState, 5000);

        OstProto::OstService::Stub stub(&channel);
        PbRpcController ctl(versionRequest("1.3.0", "0123456789abcdef"),
                            new OstProto::VersionCompatibility);
        CountClosure done;
        stub.checkVersion(&ctl, static_cast<OstProto::VersionInfo*>(
                              ctl.request()),
                          static_cast<OstProto::VersionCompatibility*>(
                              ctl.response()), &done);
        QTRY_COMPARE_WITH_TIMEOUT(done.runs, 1, 2000);
        QVERIFY(!ctl.Failed());
        auto *reply = static_cast<OstProto::VersionCompatibility*>(
                          ctl.response());
        QCOMPARE(reply->result(), OstProto::VersionCompatibility::kCompatible);
        QVERIFY(!reply->auth_failed());

        // A second call gets an answer (an error: the method is not
        // implemented), so it went through the gate, and the channel is
        // still connected
        PbRpcController ctl2(new OstProto::Void,
                             new OstProto::PortIdList);
        CountClosure done2;
        stub.getPortIdList(&ctl2, static_cast<OstProto::Void*>(ctl2.request()),
                           static_cast<OstProto::PortIdList*>(ctl2.response()),
                           &done2);
        QTRY_COMPARE_WITH_TIMEOUT(done2.runs, 1, 2000);
        QCOMPARE(channel.state(), QAbstractSocket::ConnectedState);
    }

    void invalidVersionClosesConnection()
    {
        VersionCheckService plainService;
        TestRpcServer server;
        QVERIFY(server.registerService(&plainService, QHostAddress::LocalHost,
                                       0));

        PbRpcChannel channel("127.0.0.1", server.serverPort(),
                             OstProto::Notification::default_instance());
        channel.establish();
        QTRY_COMPARE_WITH_TIMEOUT(channel.state(),
                                  QAbstractSocket::ConnectedState, 5000);

        OstProto::OstService::Stub stub(&channel);
        PbRpcController ctl(versionRequest("1", QByteArray()),
                            new OstProto::VersionCompatibility);
        CountClosure done;
        stub.checkVersion(&ctl, static_cast<OstProto::VersionInfo*>(
                              ctl.request()),
                          static_cast<OstProto::VersionCompatibility*>(
                              ctl.response()), &done);
        QTRY_COMPARE_WITH_TIMEOUT(done.runs, 1, 2000);
        QVERIFY(ctl.Failed());
        QTRY_COMPARE_WITH_TIMEOUT(channel.state(),
                                  QAbstractSocket::UnconnectedState, 2000);
    }

    // A client without rpc_features (1.3.0, python-ostinato) gets what it
    // always got: v1 frames, and no field 4 in the reply
    void v1ClientUnchanged()
    {
        VersionCheckService service;
        TestRpcServer server;
        QVERIFY(server.registerService(&service, QHostAddress::LocalHost, 0));
        QTcpSocket client;
        connectTo(&client, server);

        OstProto::VersionInfo info;
        info.set_version("1.3.0");
        client.write(requestFrame(RpcFraming::V1, methodIndex("checkVersion"),
                                  serialized(info)));
        Reply reply;
        QVERIFY(readReply(&client, RpcFraming::V1, &reply));
        QCOMPARE(int(reply.h.type), PB_MSG_TYPE_RESPONSE);
        QCOMPARE(int(reply.h.method), int(methodIndex("checkVersion")));
        // Exactly result = kCompatible: no other field
        QCOMPARE(reply.body, QByteArray::fromHex("0801"));
        QCOMPARE(client.bytesAvailable(), qint64(0));

        // Not implemented by VersionCheckService: an ERROR, v1 header
        client.write(requestFrame(RpcFraming::V1, methodIndex("getPortIdList"),
                                  QByteArray()));
        QVERIFY(readReply(&client, RpcFraming::V1, &reply));
        QCOMPARE(int(reply.h.type), PB_MSG_TYPE_ERROR);
        QCOMPARE(int(reply.h.method), int(methodIndex("getPortIdList")));
        QVERIFY2(reply.body.contains("not implemented"), reply.body.constData());
        QCOMPARE(reply.h.length, quint32(reply.body.size()));
        QTest::qWait(100);
        QCOMPARE(client.bytesAvailable(), qint64(0));
    }

    // checkVersion answered in v1 with rpc_features = 1; from the next request
    // on, 12-byte headers with the id of the call
    void v2FramesAfterNegotiation()
    {
        PortIdsService service;
        TestRpcServer server;
        QVERIFY(server.registerService(&service, QHostAddress::LocalHost, 0));
        QTcpSocket client;
        connectTo(&client, server);
        negotiate(&client, true);

        client.write(requestFrame(RpcFraming::V2, methodIndex("getPortIdList"),
                                  QByteArray(), 7));
        Reply reply;
        QVERIFY(readReply(&client, RpcFraming::V2, &reply));
        QCOMPARE(int(reply.h.type), PB_MSG_TYPE_RESPONSE);
        QCOMPARE(int(reply.h.method), int(methodIndex("getPortIdList")));
        QCOMPARE(reply.h.callId, 7u);
        OstProto::PortIdList ids;
        QVERIFY(ids.ParseFromString(reply.body.toStdString()));
        QCOMPARE(ids.port_id_size(), 1);
        QCOMPARE(ids.port_id(0).id(), 42u);
        QTest::qWait(100);
        QCOMPARE(client.bytesAvailable(), qint64(0));
    }

    // The ERROR of a request carries its id too
    void v2ErrorCarriesCallId()
    {
        VersionCheckService service;
        TestRpcServer server;
        QVERIFY(server.registerService(&service, QHostAddress::LocalHost, 0));
        QTcpSocket client;
        connectTo(&client, server);
        negotiate(&client, true);

        client.write(requestFrame(RpcFraming::V2, methodIndex("getPortIdList"),
                                  QByteArray(), 9));
        Reply reply;
        QVERIFY(readReply(&client, RpcFraming::V2, &reply));
        QCOMPARE(int(reply.h.type), PB_MSG_TYPE_ERROR);
        QCOMPARE(reply.h.callId, 9u);
    }

    // 8 requests in a single write: all are served, in order, with their ids,
    // without another write of the client
    void pipelinedRequestsAllServed()
    {
        PortIdsService service;
        TestRpcServer server;
        QVERIFY(server.registerService(&service, QHostAddress::LocalHost, 0));
        QTcpSocket client;
        connectTo(&client, server);
        negotiate(&client, true);

        QByteArray all;
        for (quint32 id = 1; id <= 8; id++)
            all += requestFrame(RpcFraming::V2, methodIndex("getPortIdList"),
                                QByteArray(), id);
        client.write(all);
        client.flush();

        for (quint32 id = 1; id <= 8; id++) {
            Reply reply;
            QVERIFY2(readReply(&client, RpcFraming::V2, &reply),
                     qPrintable(QString::number(id)));
            QCOMPARE(int(reply.h.type), PB_MSG_TYPE_RESPONSE);
            QCOMPARE(reply.h.callId, id);
        }
        QCOMPARE(service.calls.load(), 8);
    }

    // A service that replies later: a second request is refused in v1, as
    // always, and waits for its turn in v2
    void asyncReplyV1RefusesV2Waits_data()
    {
        QTest::addColumn<bool>("v2");
        QTest::newRow("v1") << false;
        QTest::newRow("v2") << true;
    }

    void asyncReplyV1RefusesV2Waits()
    {
        QFETCH(bool, v2);
        const RpcFraming framing = v2 ? RpcFraming::V2 : RpcFraming::V1;

        PortIdsService service;
        service.delayMs = 200;
        TestRpcServer server;
        QVERIFY(server.registerService(&service, QHostAddress::LocalHost, 0));
        QTcpSocket client;
        connectTo(&client, server);
        negotiate(&client, v2);

        client.write(requestFrame(framing, methodIndex("getPortIdList"),
                                  QByteArray(), 11)
                     + requestFrame(framing, methodIndex("getPortIdList"),
                                    QByteArray(), 12));
        client.flush();

        Reply first, second;
        QVERIFY(readReply(&client, framing, &first));
        QVERIFY(readReply(&client, framing, &second));

        OstProto::PortIdList ids;
        if (!v2) {
            // The refusal comes at once, the reply of the first when it is
            // ready; neither has its state touched by the other
            QCOMPARE(int(first.h.type), PB_MSG_TYPE_ERROR);
            QVERIFY2(first.body.contains("only one RPC allowed at a time"),
                     first.body.constData());
            QCOMPARE(int(first.h.method), int(methodIndex("getPortIdList")));
            QCOMPARE(int(second.h.type), PB_MSG_TYPE_RESPONSE);
            QCOMPARE(int(second.h.method), int(methodIndex("getPortIdList")));
            QVERIFY(ids.ParseFromString(second.body.toStdString()));
            QCOMPARE(service.calls.load(), 1);
        }
        else {
            QCOMPARE(int(first.h.type), PB_MSG_TYPE_RESPONSE);
            QCOMPARE(first.h.callId, 11u);
            QCOMPARE(int(second.h.type), PB_MSG_TYPE_RESPONSE);
            QCOMPARE(second.h.callId, 12u);
            QVERIFY(ids.ParseFromString(second.body.toStdString()));
            QCOMPARE(service.calls.load(), 2);
        }
        QCOMPARE(ids.port_id(0).id(), 42u);
    }

    // A client that sends requests and does not read the replies stops being
    // served once drone holds more than kMaxUnsentReplyBytes of them: its
    // requests wait in the kernel, and TCP slows the client down
    void slowReaderStopsBeingServed()
    {
        PortIdsService service;
        service.bigReply = true;
        TestRpcServer server;
        QVERIFY(server.registerService(&service, QHostAddress::LocalHost, 0));
        QTcpSocket client;
        connectTo(&client, server);
        negotiate(&client, true);

        QByteArray all;
        for (quint32 id = 1; id <= 2000; id++)
            all += requestFrame(RpcFraming::V2, methodIndex("getPortIdList"),
                                QByteArray(), id);
        client.write(all);
        QVERIFY(client.waitForBytesWritten(3000));

        // No event loop: the client takes nothing from its socket meanwhile
        QThread::sleep(std::chrono::seconds(2));
        const int served = service.calls.load();
        qInfo("served %d of 2000 requests of a client that does not read",
              served);
        QVERIFY2(served < 1000, qPrintable(QString::number(served)));
        QVERIFY(served > 0);
        client.abort();

        // The connection still holds requests: its thread uses 'service'
        // until the connection closes
        QTRY_COMPARE_WITH_TIMEOUT(server.connectionCount(), 0, 10000);
    }

    // The notifications use the frame of the connection, with call id 0
    void notificationUsesTheFrameOfTheConnection_data()
    {
        QTest::addColumn<bool>("v2");
        QTest::newRow("v1") << false;
        QTest::newRow("v2") << true;
    }

    void notificationUsesTheFrameOfTheConnection()
    {
        QFETCH(bool, v2);
        const RpcFraming framing = v2 ? RpcFraming::V2 : RpcFraming::V1;
        qRegisterMetaType<SharedProtobufMessage>("SharedProtobufMessage");

        PortIdsService service;
        TestRpcServer server;
        QVERIFY(server.registerService(&service, QHostAddress::LocalHost, 0));
        QTcpSocket client;
        connectTo(&client, server);
        negotiate(&client, v2);

        auto *notif = new OstProto::Notification;
        notif->set_notif_type(OstProto::portConfigChanged);
        notif->mutable_port_id_list()->add_port_id()->set_id(3);
        emit server.notifyClients(OstProto::portConfigChanged,
                                  SharedProtobufMessage(notif));

        Reply reply;
        QVERIFY(readReply(&client, framing, &reply));
        QCOMPARE(int(reply.h.type), PB_MSG_TYPE_NOTIFY);
        QCOMPARE(int(reply.h.method), int(OstProto::portConfigChanged));
        QCOMPARE(reply.h.callId, 0u);
        OstProto::Notification back;
        QVERIFY(back.ParseFromString(reply.body.toStdString()));
        QCOMPARE(back.port_id_list().port_id(0).id(), 3u);
        QTest::qWait(100);
        QCOMPARE(client.bytesAvailable(), qint64(0));
    }

private:
    void connectTo(QTcpSocket *client, const RpcServer &server)
    {
        client->connectToHost(QHostAddress::LocalHost, server.serverPort());
        QVERIFY(client->waitForConnected(5000));
    }

    // checkVersion in v1, offering v2 or not. With v2 offered, drone must
    // answer rpc_features = 1; without, the field is not there.
    void negotiate(QTcpSocket *client, bool offerV2)
    {
        OstProto::VersionInfo info;
        info.set_version("1.3.0");
        if (offerV2)
            info.set_rpc_features(kRpcFeatureCallId);
        client->write(requestFrame(RpcFraming::V1, methodIndex("checkVersion"),
                                   serialized(info)));
        Reply reply;
        QVERIFY(readReply(client, RpcFraming::V1, &reply));
        QCOMPARE(int(reply.h.type), PB_MSG_TYPE_RESPONSE);
        OstProto::VersionCompatibility compat;
        QVERIFY(compat.ParseFromString(reply.body.toStdString()));
        QCOMPARE(compat.has_rpc_features(), offerV2);
        if (offerV2)
            QCOMPARE(compat.rpc_features(), kRpcFeatureCallId);
    }

    static OstProto::VersionInfo *versionRequest(const char *version,
                                                 const QByteArray &token)
    {
        auto *req = new OstProto::VersionInfo;
        req->set_version(version);
        if (!token.isEmpty())
            req->set_auth_token(token.toStdString());
        return req;
    }

    QTcpSocket *connectClient()
    {
        auto *s = new QTcpSocket;
        clients_.push_back(s);
        s->connectToHost(QHostAddress::LocalHost, server_->serverPort());
        if (!s->waitForConnected(5000))
            qWarning("client did not connect: %s", qPrintable(s->errorString()));
        return s;
    }

    void closeClient(QTcpSocket *s)
    {
        s->disconnectFromHost();
        QTRY_COMPARE_WITH_TIMEOUT(s->state(), QAbstractSocket::UnconnectedState,
                                  5000);
    }

    EmptyService service_;
    TestRpcServer *server_{nullptr};
    std::vector<QTcpSocket *> clients_;
};

QTEST_GUILESS_MAIN(TestRpcServerCount)
#include "tst_rpcserver.moc"
