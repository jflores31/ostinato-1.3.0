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
#include "rpcservertest.h"
#include "pbrpccontroller.h"
#include "rpcframe.h"
#include "rpcserver.h"
#include "rpctoken.h"
#include "versioncheck.h"
#include "protocol.pb.h"

#include <QElapsedTimer>
#include <QHostAddress>
#include <QScopeGuard>
#include <QSemaphore>
#include <QSignalSpy>
#include <QTcpSocket>
#include <QThread>
#include <QTimer>
#include <QtTest>

#include <atomic>
#include <chrono>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <sys/socket.h>
#endif

namespace {

// PortIdsService that can hold one checkVersion() until the test lets it go,
// in the thread of its connection
class HoldingService : public PortIdsService
{
public:
    void checkVersion(::google::protobuf::RpcController *controller,
                      const ::OstProto::VersionInfo *request,
                      ::OstProto::VersionCompatibility *response,
                      ::google::protobuf::Closure *done) override
    {
        if (hold.exchange(false)) {
            entered.release();
            // With a limit: a test that fails must not leave the thread here
            released.tryAcquire(1, 20000);
        }
        PortIdsService::checkVersion(controller, request, response, done);
    }

    std::atomic<bool> hold{false};
    QSemaphore entered;
    QSemaphore released;
};

// Records who calls checkVersion (read by the test after the reply)
class PeerService : public VersionCheckService
{
public:
    void checkVersion(::google::protobuf::RpcController *controller,
                      const ::OstProto::VersionInfo *request,
                      ::OstProto::VersionCompatibility *response,
                      ::google::protobuf::Closure *done) override
    {
        peer = static_cast<PbRpcController*>(controller)->peer();
        VersionCheckService::checkVersion(controller, request, response, done);
    }

    RpcPeer peer;
};

// incomingConnection() made public to feed it an invalid descriptor. Keeps the
// most connections it has had open
class TestRpcServer : public RpcServer
{
public:
    TestRpcServer() : RpcServer(false) {}

    void incomingConnection(qintptr d) override
    {
        RpcServer::incomingConnection(d);
        most = qMax(most, connectionCount());
    }

    int most{0};
};

// Keeps the descriptor of the last connection accepted
class DescriptorServer : public RpcServer
{
public:
    DescriptorServer() : RpcServer(false) {}
    qintptr descriptor{-1};

protected:
    void incomingConnection(qintptr d) override
    {
        descriptor = d;
        RpcServer::incomingConnection(d);
    }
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

    // Who calls: connections are numbered from 1, never twice, and the end of
    // each one is told before lastClientDisconnected()
    void eachConnectionHasItsNumber()
    {
        PeerService service;
        TestRpcServer server;
        QVERIFY(server.registerService(&service, QHostAddress::LocalHost, 0));
        QList<quint64> closed;  // 0 for lastClientDisconnected()
        connect(&server, &RpcServer::connectionClosed, this,
                [&closed](quint64 id) { closed << id; });
        connect(&server, &RpcServer::lastClientDisconnected, this,
                [&closed]() { closed << 0; });

        QTcpSocket a, b;
        connectTo(&a, server);
        negotiate(&a, false);
        QCOMPARE(service.peer.connectionId, quint64(1));
        QCOMPARE(service.peer.address, QString("127.0.0.1"));
        QCOMPARE(service.peer.port, a.localPort());

        connectTo(&b, server);
        negotiate(&b, false);
        QCOMPARE(service.peer.connectionId, quint64(2));
        QCOMPARE(service.peer.port, b.localPort());

        closeClient(&a);
        QTRY_COMPARE_WITH_TIMEOUT(closed, (QList<quint64>{1}), 5000);

        // A number is not used again
        QTcpSocket c;
        connectTo(&c, server);
        negotiate(&c, false);
        QCOMPARE(service.peer.connectionId, quint64(3));

        closeClient(&c);
        QTRY_COMPARE_WITH_TIMEOUT(closed, (QList<quint64>{1, 3}), 5000);
        closeClient(&b);
        QTRY_COMPARE_WITH_TIMEOUT(closed, (QList<quint64>{1, 3, 2, 0}), 5000);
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

        // No event loop: the client takes nothing from its socket meanwhile.
        // Until drone stops serving, as in slowReaderStopsBeingServedOverTls
        // (tst_rpctls): in a slow build a fixed wait ends before the brake
        int served = 0;
        int still = 0;  // quarters of a second without a new call
        QElapsedTimer clock;
        clock.start();
        while (still < 8 && served < 1000 && clock.elapsed() < 120000) {
            QThread::sleep(std::chrono::milliseconds(250));
            const int now = service.calls.load();
            still = (now > 0 && now == served) ? still + 1 : 0;
            served = now;
        }
        qInfo("served %d of 2000 requests of a client that does not read",
              served);
        QVERIFY2(served < 1000, qPrintable(QString::number(served)));
        QVERIFY2(still == 8, "drone was still serving");
        client.abort();

        // The connection still holds requests: its thread uses 'service'
        // until the connection closes
        QTRY_COMPARE_WITH_TIMEOUT(server.connectionCount(), 0, 60000);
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

    // 64 connections at once, 32 from one address: with all of them past
    // checkVersion, the next one is closed without a reply
    void connectionOverTheLimitIsClosed_data()
    {
        QTest::addColumn<int>("addresses");     // 127.0.0.1, .2 ...
        QTest::addColumn<int>("perAddress");

        QTest::newRow("from one address") << 1 << 32;
        QTest::newRow("in all") << 4 << 16;     // none at its own limit
    }

    void connectionOverTheLimitIsClosed()
    {
        QFETCH(int, addresses);
        QFETCH(int, perAddress);
        const int total = addresses * perAddress;
        server_->setVersionCheckTimeout(60000);
        fill(total, addresses, true);

        // From 127.0.0.1 in the first row, from a new address in the second
        QTcpSocket *extra =
            connectFrom(addresses == 1 ? 1 : addresses + 1);
        QTRY_COMPARE_WITH_TIMEOUT(extra->state(),
                                  QAbstractSocket::UnconnectedState, 5000);
        QCOMPARE(extra->bytesAvailable(), qint64(0));
        QCOMPARE(server_->connectionCount(), total);

        if (addresses == 1) {   // another address is not the one at its limit
            connectFrom(2);
            QTRY_COMPARE_WITH_TIMEOUT(server_->connectionCount(), total + 1,
                                      5000);
        }
    }

    void closedConnectionLeavesItsPlace()
    {
        server_->setVersionCheckTimeout(60000);
        for (int i = 0; i < 32; i++) {
            connectFrom(1);
            QTRY_COMPARE_WITH_TIMEOUT(server_->connectionCount(), i + 1, 5000);
        }

        closeClient(clients_.front());
        QTRY_COMPARE_WITH_TIMEOUT(server_->connectionCount(), 31, 5000);

        QTcpSocket *next = connectFrom(1);
        QTRY_COMPARE_WITH_TIMEOUT(server_->connectionCount(), 32, 5000);
        QTest::qWait(200);
        QCOMPARE(next->state(), QAbstractSocket::ConnectedState);
    }

    // No number spent, and neither of the signals: with
    // StopTransmitOnLastDisconnect they would stop the ports
    void refusedConnectionIsNotCounted()
    {
        PeerService service;
        TestRpcServer server;
        server.setVersionCheckTimeout(60000);
        QVERIFY(server.registerService(&service, QHostAddress::LocalHost, 0));
        QSignalSpy closed(&server, &RpcServer::connectionClosed);
        QSignalSpy last(&server, &RpcServer::lastClientDisconnected);

        std::vector<QTcpSocket *> open;
        for (int i = 0; i < 32; i++) {
            open.push_back(connectFrom(1, &server));
            QTRY_COMPARE_WITH_TIMEOUT(server.connectionCount(), i + 1, 5000);
            negotiate(open.back(), false);
        }
        QTcpSocket *extra = connectFrom(1, &server);
        QTRY_COMPARE_WITH_TIMEOUT(extra->state(),
                                  QAbstractSocket::UnconnectedState, 5000);
        QTest::qWait(200);
        QCOMPARE(server.connectionCount(), 32);
        QCOMPARE(closed.count(), 0);
        QCOMPARE(last.count(), 0);

        closeClient(open.front());
        QTRY_COMPARE_WITH_TIMEOUT(server.connectionCount(), 31, 5000);
        negotiate(connectFrom(1, &server), false);
        QCOMPARE(service.peer.connectionId, quint64(33));

        // The connection threads use 'service' until they close
        for (QTcpSocket *s : clients_)
            s->abort();
        QTRY_COMPARE_WITH_TIMEOUT(server.connectionCount(), 0, 5000);
    }

    // With no room, the oldest connection that has not passed checkVersion
    // leaves its place to the new one
    void oldestSilentLeavesItsPlace_data()
    {
        QTest::addColumn<int>("addresses");     // of the silent ones
        QTest::addColumn<int>("total");
        QTest::addColumn<int>("from");          // the address of the new one

        QTest::newRow("from one address") << 1 << 32 << 1;
        QTest::newRow("in all") << 4 << 64 << 5;
    }

    void oldestSilentLeavesItsPlace()
    {
        QFETCH(int, addresses);
        QFETCH(int, total);
        QFETCH(int, from);
        server_->setVersionCheckTimeout(60000);
        fill(total, addresses);

        negotiate(connectFrom(from), false);
        if (QTest::currentTestFailed())
            return;
        QTRY_COMPARE_WITH_TIMEOUT(clients_.front()->state(),
                                  QAbstractSocket::UnconnectedState, 5000);
        QTRY_COMPARE_WITH_TIMEOUT(server_->connectionCount(), total, 5000);
        QTest::qWait(200);
        QCOMPARE(server_->connectionCount(), total);
        QCOMPARE(connectedFrom(1), total);  // all but the first
    }

    // The oldest of all is from another address: it is not the one to leave
    void addressAtItsLimitDropsItsOwn()
    {
        server_->setVersionCheckTimeout(60000);
        connectFrom(2);
        QTRY_COMPARE_WITH_TIMEOUT(server_->connectionCount(), 1, 5000);
        fill(32);

        negotiate(connectFrom(1), false);
        if (QTest::currentTestFailed())
            return;
        QTRY_COMPARE_WITH_TIMEOUT(clients_[1]->state(),
                                  QAbstractSocket::UnconnectedState, 5000);
        QTRY_COMPARE_WITH_TIMEOUT(server_->connectionCount(), 33, 5000);
        QTest::qWait(200);
        QCOMPARE(clients_[0]->state(), QAbstractSocket::ConnectedState);
        QCOMPARE(connectedFrom(2), 32);
    }

    void identifiedIsNeverDropped()
    {
        server_->setVersionCheckTimeout(60000);
        fill(1, 1, true);
        fill(31);

        negotiate(connectFrom(1), false);
        if (QTest::currentTestFailed())
            return;
        QTRY_COMPARE_WITH_TIMEOUT(clients_[1]->state(),
                                  QAbstractSocket::UnconnectedState, 5000);
        QTRY_COMPARE_WITH_TIMEOUT(server_->connectionCount(), 32, 5000);
        QCOMPARE(clients_[0]->state(), QAbstractSocket::ConnectedState);
        QCOMPARE(portIds(clients_[0]), PB_MSG_TYPE_RESPONSE);
    }

    // Those told to leave still hold their place until they end: 8 more than
    // the limit at most, in all and from one address
    void manyAtOnceStayUnderTheMaximum_data()
    {
        oldestSilentLeavesItsPlace_data();
    }

    void manyAtOnceStayUnderTheMaximum()
    {
        QFETCH(int, addresses);
        QFETCH(int, total);
        QFETCH(int, from);
        server_->setVersionCheckTimeout(60000);
        fill(total, addresses);

        // No event loop in between: drone takes all 20 before any has left
        for (int i = 0; i < 20; i++)
            connectFrom(from);

        // 8 of the new ones are in, and as many of the old ones are out
        QTRY_COMPARE_WITH_TIMEOUT(connectedFrom(0), total, 5000);
        QTRY_COMPARE_WITH_TIMEOUT(server_->connectionCount(), total, 5000);
        QTest::qWait(200);
        QCOMPARE(connectedFrom(total), 8);
        QCOMPARE(connectedFrom(8), total);
        QCOMPARE(server_->most, total + 8);
    }

    // Told to leave while it is passing checkVersion: it stays, and counts
    // again as one that can not be dropped
    void identifiedMeanwhileStays()
    {
        server_->setVersionCheckTimeout(60000);
        // Also when the test fails
        const auto letGo = qScopeGuard([this]() {
            service_.released.release();
        });
        service_.hold = true;
        QTcpSocket *slow = connectFrom(1);
        OstProto::VersionInfo info;
        info.set_version("1.3.0");
        slow->write(requestFrame(RpcFraming::V1, methodIndex("checkVersion"),
                                 serialized(info)));
        QTRY_COMPARE_WITH_TIMEOUT(service_.entered.available(), 1, 5000);
        fill(31);

        connectFrom(1);
        QTRY_COMPARE_WITH_TIMEOUT(server_->connectionCount(), 33, 5000);
        service_.released.release();
        Reply reply;
        QVERIFY(readReply(slow, RpcFraming::V1, &reply));
        QCOMPARE(int(reply.h.type), PB_MSG_TYPE_RESPONSE);
        QTest::qWait(200);
        QCOMPARE(portIds(slow), PB_MSG_TYPE_RESPONSE);
        QCOMPARE(server_->connectionCount(), 33);

        // A silent one goes: the next new one drops the oldest silent one
        closeClient(clients_.back());
        QTRY_COMPARE_WITH_TIMEOUT(server_->connectionCount(), 32, 5000);
        connectFrom(1);
        QTRY_COMPARE_WITH_TIMEOUT(clients_[1]->state(),
                                  QAbstractSocket::UnconnectedState, 5000);
        QTRY_COMPARE_WITH_TIMEOUT(server_->connectionCount(), 32, 5000);
        QCOMPARE(slow->state(), QAbstractSocket::ConnectedState);
    }

    // A connection that does not pass checkVersion in time is closed, with a
    // token and without one, and also before a TLS handshake
    void silentConnectionIsClosed_data()
    {
        QTest::addColumn<QByteArray>("token");
        QTest::addColumn<int>("tls");

        const QByteArray token = "0123456789abcdef";
        QTest::newRow("token") << token << int(RpcTlsMode::Off);
        QTest::newRow("no token") << QByteArray() << int(RpcTlsMode::Off);
        QTest::newRow("TLS required") << token << int(RpcTlsMode::Required);
    }

    void silentConnectionIsClosed()
    {
        QFETCH(QByteArray, token);
        QFETCH(int, tls);

        VersionCheckService service;
        service.token = token;
        TestRpcServer server;
        server.setTls(RpcTlsMode(tls), QSslConfiguration());
        server.setVersionCheckTimeout(300);
        QVERIFY(server.registerService(&service, QHostAddress::LocalHost, 0));

        QTcpSocket client;
        connectTo(&client, server);
        QTRY_COMPARE_WITH_TIMEOUT(client.state(),
                                  QAbstractSocket::UnconnectedState, 10000);
        QTRY_COMPARE_WITH_TIMEOUT(server.connectionCount(), 0, 5000);
    }

    // Bytes do not start the time again
    void slowConnectionIsClosed()
    {
        VersionCheckService service;
        TestRpcServer server;
        server.setVersionCheckTimeout(1000);
        QVERIFY(server.registerService(&service, QHostAddress::LocalHost, 0));
        QTcpSocket client;
        connectTo(&client, server);

        // A checkVersion of 100 bytes that comes one byte at a time, 6 s for
        // the first 60
        client.write(requestFrame(RpcFraming::V1, methodIndex("checkVersion"),
                                  QByteArray(100, 'x')).left(8));
        int sent = 0;
        while (client.state() == QAbstractSocket::ConnectedState
                && sent < 60) {
            client.write("x", 1);
            sent++;
            QTest::qWait(100);
        }
        QCOMPARE(client.state(), QAbstractSocket::UnconnectedState);
        QVERIFY2(sent < 60, qPrintable(QString::number(sent)));
        QTRY_COMPARE_WITH_TIMEOUT(server.connectionCount(), 0, 5000);
    }

    void checkedConnectionStays()
    {
        PortIdsService service;
        TestRpcServer server;
        server.setVersionCheckTimeout(2000);
        QVERIFY(server.registerService(&service, QHostAddress::LocalHost, 0));
        QTcpSocket client;
        connectTo(&client, server);
        negotiate(&client, false);

        QTest::qWait(3000);
        QCOMPARE(client.state(), QAbstractSocket::ConnectedState);
        QCOMPARE(server.connectionCount(), 1);
        client.write(requestFrame(RpcFraming::V1, methodIndex("getPortIdList"),
                                  QByteArray()));
        Reply reply;
        QVERIFY(readReply(&client, RpcFraming::V1, &reply));
        QCOMPARE(int(reply.h.type), PB_MSG_TYPE_RESPONSE);
        client.abort();
        QTRY_COMPARE_WITH_TIMEOUT(server.connectionCount(), 0, 5000);
    }

    // A dead connection ends by itself, and leaves its place
    void keepAliveIsOn()
    {
        VersionCheckService service;
        DescriptorServer server;
        QVERIFY(server.registerService(&service, QHostAddress::LocalHost, 0));
        QTcpSocket client;
        connectTo(&client, server);
        negotiate(&client, false); // start() of the connection has run

        int on = 0;
        socklen_t size = sizeof(on);
        QCOMPARE(getsockopt(server.descriptor, SOL_SOCKET, SO_KEEPALIVE,
                            reinterpret_cast<char *>(&on), &size), 0);
        QVERIFY(on != 0);

        client.abort();
        QTRY_COMPARE_WITH_TIMEOUT(server.connectionCount(), 0, 5000);
    }

private:
    // A client of 'server' (server_ by default) from 127.0.0.'host'
    QTcpSocket *connectFrom(int host, const RpcServer *server = nullptr)
    {
        if (!server)
            server = server_;
        auto *s = new QTcpSocket;
        clients_.push_back(s);
        if (!s->bind(QHostAddress(QString("127.0.0.%1").arg(host))))
            qWarning("client did not bind: %s", qPrintable(s->errorString()));
        s->connectToHost(QHostAddress::LocalHost, server->serverPort());
        if (!s->waitForConnected(5000))
            qWarning("client did not connect: %s", qPrintable(s->errorString()));
        return s;
    }

    // 'count' more clients of server_, from 127.0.0.1 .. .'addresses', each one
    // counted before the next (the first is the oldest), and past checkVersion
    // if 'check'
    void fill(int count, int addresses = 1, bool check = false)
    {
        for (int i = 0; i < count; i++) {
            const int before = server_->connectionCount();
            QTcpSocket *s = connectFrom(1 + i % addresses);
            QTRY_COMPARE_WITH_TIMEOUT(server_->connectionCount(), before + 1,
                                      5000);
            if (check)
                negotiate(s, false);
        }
    }

    // How many of the clients are connected, from the one at 'first' on
    int connectedFrom(size_t first) const
    {
        int n = 0;
        for (size_t i = first; i < clients_.size(); i++)
            n += clients_[i]->state() == QAbstractSocket::ConnectedState;
        return n;
    }

    // getPortIdList() in v1: the type of the reply, -1 if there is none
    int portIds(QTcpSocket *client)
    {
        client->write(requestFrame(RpcFraming::V1, methodIndex("getPortIdList"),
                                   QByteArray()));
        Reply reply;
        return readReply(client, RpcFraming::V1, &reply) ? int(reply.h.type)
                                                         : -1;
    }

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

    HoldingService service_;    // outlives the threads of the connections
    TestRpcServer *server_{nullptr};
    std::vector<QTcpSocket *> clients_;
};

QTEST_GUILESS_MAIN(TestRpcServerCount)
#include "tst_rpcserver.moc"
