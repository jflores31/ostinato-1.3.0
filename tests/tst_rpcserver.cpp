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

#include "rpcserver.h"
#include "protocol.pb.h"

#include <QHostAddress>
#include <QSignalSpy>
#include <QTcpSocket>
#include <QtTest>

#include <vector>

namespace {

// Every method keeps its default implementation (error "Method not
// implemented"); the tests never get to call one
class EmptyService : public OstProto::OstService
{
};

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

private:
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
