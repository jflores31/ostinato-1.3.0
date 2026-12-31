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

// The live events of ostinato-controller (controller/jobevents.h) without HTTP:
// a WebSocket server of the test gives them its clients, all on 127.0.0.1

#include "jobevents.h"

#include "apikeys.h"
#include "auditlog.h"
#include "httpapi.h"
#include "rpctls.h"
#include "store.h"

#include <QDeadlineTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutex>
#include <QSqlQuery>
#include <QSslServer>
#include <QSslSocket>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>
#include <QWebSocketServer>

#include <atomic>
#include <memory>

namespace {

constexpr int kWaitMs = 20000;
constexpr qint64 kMiB = 1024 * 1024;
const char kCertificate[] = OST_TLS_DIR "/test-rsa.p12";

enum Opcode { Continuation = 0, Text = 1, Close = 8, Ping = 9, Pong = 10 };

// Short ticks, and no ping in the way of what a test looks at
EventLimits quickTicks(int pingTicks = 100000)
{
    EventLimits limits;
    limits.tickMs = 50;
    limits.pingTicks = pingTicks;
    return limits;
}

// Of a client: masked, with a mask of zeros
QByteArray frame(int opcode, const QByteArray &data)
{
    QByteArray out;
    out.append(char(0x80 | opcode));
    if (data.size() < 126) {
        out.append(char(0x80 | data.size()));
    } else {
        out.append(char(0x80 | 126));
        out.append(char(data.size() >> 8));
        out.append(char(data.size()));
    }
    return out + QByteArray(4, '\0') + data;
}

QJsonObject jsonOf(const QByteArray &text)
{
    return QJsonDocument::fromJson(text).object();
}

QString typeOf(const QByteArray &text)
{
    return jsonOf(text).value("type").toString();
}

// The state of each "state" message
QStringList statesOf(const QList<QByteArray> &messages)
{
    QStringList states;
    for (const QByteArray &message : messages)
        if (typeOf(message) == "state")
            states << jsonOf(message).value("data").toObject()
                          .value("state").toString();
    return states;
}

QJsonObject state(const char *name)
{
    return {{"state", name}};
}

// A client by hand: it reads, answers and closes only when the test says
struct RawClient
{
    std::unique_ptr<QTcpSocket> socket;
    QByteArray got;             // not parsed yet
    bool upgraded = false;
    bool answersPings = false;
    QList<QByteArray> messages;
    int pings = 0;
    int closeCode = 0;          // of its close frame
    QByteArray reason;

    void open(quint16 port, bool tls)
    {
        const QByteArray request =
            "GET / HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\n"
            "Connection: Upgrade\r\n"
            "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
            "Sec-WebSocket-Version: 13\r\n\r\n";
        if (tls) {
            auto *ssl = new QSslSocket;
            socket.reset(ssl);
            ssl->setPeerVerifyMode(QSslSocket::VerifyNone);
            ssl->connectToHostEncrypted("127.0.0.1", port);
        } else {
            socket = std::make_unique<QTcpSocket>();
            socket->connectToHost("127.0.0.1", port);
        }
        QObject::connect(socket.get(), &QTcpSocket::readyRead, socket.get(),
                         [this] { read(); });
        socket->write(request);     // once it is connected
    }

    void read()
    {
        got += socket->readAll();
        if (!upgraded) {
            const qsizetype end = got.indexOf("\r\n\r\n");
            if (end < 0)
                return;
            upgraded = got.startsWith("HTTP/1.1 101");
            got.remove(0, end + 4);
        }
        QByteArray message;
        qsizetype at = 0, done = 0;
        while (got.size() - at >= 2) {
            const uchar first = uchar(got.at(at));
            qint64 size = uchar(got.at(at + 1)) & 0x7f;
            const int extended = size == 126 ? 2 : size == 127 ? 8 : 0;
            if (got.size() - at < 2 + extended)
                break;
            if (extended) {
                size = 0;
                for (int i = 0; i < extended; ++i)
                    size = (size << 8) | uchar(got.at(at + 2 + i));
            }
            if (got.size() - at - 2 - extended < size)
                break;
            const QByteArray data = got.mid(at + 2 + extended, size);
            at += 2 + extended + size;
            const int opcode = first & 0x0f;
            if (opcode == Text || opcode == Continuation) {
                message += data;
                if (!(first & 0x80))
                    continue;
                messages << message;
                message.clear();
            } else if (opcode == Ping) {
                ++pings;
                if (answersPings)
                    send(Pong, data);
            } else if (opcode == Close) {
                closeCode = data.size() < 2
                    ? 1005 : uchar(data.at(0)) << 8 | uchar(data.at(1));
                reason = data.mid(2);
            }
            done = at;
        }
        got.remove(0, done);
    }

    void send(int opcode, const QByteArray &data)
    {
        socket->write(frame(opcode, data));
    }
    bool gone() const
    {
        return socket->state() == QAbstractSocket::UnconnectedState;
    }
};

// A client of Qt in this thread: it answers pings and closes on its own
struct WsClient
{
    QWebSocket socket;
    QList<QByteArray> messages;
    int closeCode = 0;      // 0: still open
    QString reason;

    WsClient()
    {
        QObject::connect(&socket, &QWebSocket::textMessageReceived, &socket,
                         [this](const QString &message) {
                             messages << message.toUtf8();
                         });
        QObject::connect(&socket, &QWebSocket::disconnected, &socket, [this] {
            closeCode = socket.closeCode();
            reason = socket.closeReason();
        });
    }
};

// A client of Qt with a thread of its own, which goes on while ours does not.
// Its thread ends when the server closes
class ClientThread : public QThread
{
public:
    std::atomic_int closeCode{0};   // of the close frame of the server

    explicit ClientThread(const QUrl &url) : url_(url) { start(); }
    ~ClientThread() override
    {
        quit();
        wait();
    }
    QList<QByteArray> messages() const
    {
        QMutexLocker lock(&mutex_);
        return messages_;
    }
    QString reason() const
    {
        QMutexLocker lock(&mutex_);
        return reason_;
    }

protected:
    void run() override
    {
        QWebSocket socket;
        // The certificate of the tests is signed by itself
        QObject::connect(&socket, &QWebSocket::sslErrors, &socket,
                         [&socket] { socket.ignoreSslErrors(); });
        QObject::connect(&socket, &QWebSocket::textMessageReceived, &socket,
                         [this](const QString &message) {
                             QMutexLocker lock(&mutex_);
                             messages_ << message.toUtf8();
                         });
        QObject::connect(&socket, &QWebSocket::aboutToClose, &socket,
                         [this, &socket] {
                             {
                                 QMutexLocker lock(&mutex_);
                                 reason_ = socket.closeReason();
                             }
                             closeCode = socket.closeCode();
                         });
        QObject::connect(&socket, &QWebSocket::disconnected, &socket,
                         [this] { quit(); });
        socket.open(url_);
        exec();
    }

private:
    const QUrl url_;
    mutable QMutex mutex_;
    QList<QByteArray> messages_;
    QString reason_;
};

bool connected(const QPointer<QTcpSocket> &socket)
{
    return socket && socket->state() == QAbstractSocket::ConnectedState;
}

// A Store with a key, the events, and a server that upgrades what comes
struct Rig
{
    QTemporaryDir dir;
    Store store;
    AuditLog log{kMiB, 0};
    QList<QPointer<QTcpSocket>> accepted;   // those of the server
    std::unique_ptr<QTcpServer> server;
    QWebSocketServer upgrader{"test", QWebSocketServer::NonSecureMode};
    std::unique_ptr<JobEvents> events;
    QString key;

    bool start(const EventLimits &limits = {}, bool tls = false)
    {
        QString error;
        if (!store.open(dir.path() + "/data", &error)
                || !log.open(dir.path() + "/audit", &error))
            return fail(error);
        key = newKey();
        if (tls) {
            auto *ssl = new QSslServer;
            server.reset(ssl);
            QSslConfiguration configuration;
            if (!loadRpcTlsCertificate(kCertificate, &configuration, &error))
                return fail(error);
            ssl->setSslConfiguration(configuration);
        } else {
            server = std::make_unique<QTcpServer>();
        }
        QObject::connect(server.get(), &QTcpServer::pendingConnectionAvailable,
                         server.get(), [this] {
            while (QTcpSocket *socket = server->nextPendingConnection()) {
                accepted << socket;
                upgrader.handleConnection(socket);
            }
        });
        events = std::make_unique<JobEvents>(store, limits);
        return server->listen(QHostAddress::LocalHost, 0);
    }
    static bool fail(const QString &error)
    {
        qWarning("%s", qPrintable(error));
        return false;
    }

    // The id of a new one
    QString newKey()
    {
        ApiKey made;
        QString error;
        if (!createKey(store, log, Role::Viewer, "test", 1, &made, &error))
            fail(error);
        return made.id;
    }
    bool sql(const QString &statement)
    {
        QSqlQuery query(store.database());
        return query.exec(statement);
    }
    QUrl url() const
    {
        const bool tls = qobject_cast<QSslServer *>(server.get());
        return QUrl(QStringLiteral("%1://127.0.0.1:%2/")
                        .arg(tls ? "wss" : "ws")
                        .arg(server->serverPort()));
    }

    // Both ends of the next client that has asked, once it has
    std::pair<std::unique_ptr<QWebSocket>, QTcpSocket *> take()
    {
        std::pair<std::unique_ptr<QWebSocket>, QTcpSocket *> both{nullptr,
                                                                  nullptr};
        if (!QTest::qWaitFor([this] { return upgrader.hasPendingConnections(); },
                             kWaitMs))
            return both;
        both.first.reset(upgrader.nextPendingConnection());
        for (const QPointer<QTcpSocket> &socket : std::as_const(accepted))
            if (socket && socket->peerPort() == both.first->peerPort())
                both.second = socket;
        return both;
    }
    // Gives it to the events: the socket of the server, or nullptr
    QTcpSocket *add(const QString &job, const QString &with = {})
    {
        auto [socket, tcp] = take();
        if (!socket || !tcp)
            return nullptr;
        events->add(std::move(socket), tcp, job, with.isEmpty() ? key : with);
        return tcp;
    }
    QTcpSocket *add(RawClient &client, const QString &job = "job",
                    bool tls = false)
    {
        client.open(server->serverPort(), tls);
        QTcpSocket *tcp = add(job);
        return tcp && QTest::qWaitFor([&client] { return client.upgraded; },
                                      kWaitMs)
            ? tcp : nullptr;
    }
    // Until something stays unsent in 50 looks: the buffers of the system full.
    // One look is not enough: what the system still takes leaves a moment later
    bool stopsReading(RawClient &client, const QPointer<QTcpSocket> &tcp,
                      const QString &job)
    {
        // Both: with its slot it would go on byte by byte, and each wait with it
        client.socket->setReadBufferSize(1);
        QObject::disconnect(client.socket.get(), &QTcpSocket::readyRead,
                            nullptr, nullptr);
        const QJsonArray big{QString(512 * 1024, 'x')};
        const QDateTime from = QDateTime::currentDateTimeUtc();
        const QDeadlineTimer limit(kWaitMs);
        int looks = 0;
        for (int i = 0; looks < 50; ++i) {
            if (!connected(tcp))
                return fail("the connection is gone");
            if (limit.hasExpired())
                return fail("nothing stays unsent");
            if (unsentBytes(tcp) > 0) {
                ++looks;
            } else {
                events->sendStats(job, big, from.addMSecs(i));
                looks = 0;
            }
            QTest::qWait(10);
        }
        return true;
    }
    QTcpSocket *add(WsClient &client, const QString &job = "job",
                    const QString &with = {})
    {
        client.socket.open(url());
        QTcpSocket *tcp = add(job, with);
        return tcp && QTest::qWaitFor([&client] {
                   return client.socket.state()
                       == QAbstractSocket::ConnectedState;
               }, kWaitMs)
            ? tcp : nullptr;
    }
};

} // namespace

class TestJobEvents : public QObject
{
    Q_OBJECT

    // The key of the first listener stops being good: it goes, the other stays
    void keyIsCut(bool revoke)
    {
        Rig rig;
        QVERIFY(rig.start(quickTicks()));
        const QString other = rig.newKey();
        WsClient first, second;
        QVERIFY(rig.add(first));
        QVERIFY(rig.add(second, "job", other));

        if (revoke) {
            QString error;
            QVERIFY2(revokeKey(rig.store, rig.log, rig.key, &error),
                     qPrintable(error));
        } else {
            QVERIFY(rig.sql("UPDATE keys SET expires = 1 WHERE id = '"
                            + rig.key + "'"));
        }
        QTRY_COMPARE_WITH_TIMEOUT(first.closeCode, 1008, kWaitMs);
        QCOMPARE(first.reason, "key_not_valid");
        rig.events->sendState("job", state("running"));
        QTRY_COMPARE_WITH_TIMEOUT(second.messages.size(), 1, kWaitMs);
        QCOMPARE(second.closeCode, 0);
    }

private slots:
    void slowReaderKeepsStates_data()
    {
        QTest::addColumn<bool>("tls");
        QTest::newRow("plain") << false;
        QTest::newRow("tls") << true;
    }

    void slowReaderKeepsStates()
    {
        QFETCH(bool, tls);
        Rig rig;
        QVERIFY(rig.start({}, tls));
        RawClient client;
        QVERIFY(rig.add(client, "job", tls));

        client.socket->setReadBufferSize(1);    // it stops reading
        const QJsonArray big{QString(256 * 1024, 'x')};
        const QDateTime from = QDateTime::currentDateTimeUtc();
        for (int i = 0; i < 100; ++i) {
            rig.events->sendStats("job", big, from.addMSecs(i));
            QCoreApplication::processEvents();
        }
        rig.events->sendState("job", state("completed"));
        client.socket->setReadBufferSize(0);
        QTRY_VERIFY_WITH_TIMEOUT(
            (client.read(), !client.messages.isEmpty()
                 && typeOf(client.messages.last()) == "state"), kWaitMs);
        QCOMPARE(statesOf(client.messages), QStringList{"completed"});
        const qsizetype stats = client.messages.size() - 1;
        QVERIFY2(stats > 0 && stats < 100, QByteArray::number(stats));
    }

    void countersFollowAStateAtOnce_data()
    {
        QTest::addColumn<bool>("tls");
        QTest::newRow("plain") << false;
        QTest::newRow("tls") << true;
    }

    // Without a turn of the loop between them, as when one watches a job that
    // runs: the state just written is not what "has not read" means
    void countersFollowAStateAtOnce()
    {
        QFETCH(bool, tls);
        Rig rig;
        QVERIFY(rig.start({}, tls));
        RawClient client;
        QVERIFY(rig.add(client, "job", tls));
        rig.events->sendState("job", state("running"));
        rig.events->sendStats("job", QJsonArray{1},
                              QDateTime::currentDateTimeUtc());
        QTRY_COMPARE_WITH_TIMEOUT(client.messages.size(), 2, kWaitMs);
        QCOMPARE(typeOf(client.messages.first()), "state");
        QCOMPARE(typeOf(client.messages.last()), "stats");
    }

    void tooLargeStatsAreLeftOut()
    {
        Rig rig;
        QVERIFY(rig.start());
        WsClient client;
        QVERIFY(rig.add(client));
        const QDateTime at = QDateTime::currentDateTimeUtc();
        rig.events->sendStats(
            "job", QJsonArray{QString(kMaxAnswerBytes, 'x')}, at);
        rig.events->sendState("job", state("running"));
        QTRY_COMPARE_WITH_TIMEOUT(client.messages.size(), 1, kWaitMs);
        QCOMPARE(typeOf(client.messages.first()), "state");
        rig.events->sendStats("job", QJsonArray{1}, at);
        QTRY_COMPARE_WITH_TIMEOUT(client.messages.size(), 2, kWaitMs);
        const QJsonObject stats = jsonOf(client.messages.last());
        QCOMPARE(stats.value("type").toString(), "stats");
        QCOMPARE(stats.value("data").toObject(),
                 (QJsonObject{{"ports", QJsonArray{1}}}));
        QCOMPARE(stats.value("time").toString(),
                 at.toString(Qt::ISODateWithMs));
        QVERIFY(stats.value("time").toString().endsWith('Z'));
    }

    void silentClientIsCut()
    {
        Rig rig;
        QVERIFY(rig.start(quickTicks(4)));
        RawClient client;
        QVERIFY(rig.add(client));
        QTRY_VERIFY_WITH_TIMEOUT(client.gone(), kWaitMs);
        QCOMPARE(client.pings, 2);      // the third is not sent: it is cut
        QVERIFY(!rig.events->hasListeners("job"));
    }

    void answeringClientStays()
    {
        Rig rig;
        QVERIFY(rig.start(quickTicks(4)));
        RawClient client;
        client.answersPings = true;
        const QPointer<QTcpSocket> tcp = rig.add(client);
        QVERIFY(tcp);
        QTRY_VERIFY_WITH_TIMEOUT(client.pings >= 10 || client.gone(), kWaitMs);
        QVERIFY(client.pings >= 10);
        QVERIFY(connected(tcp));
        QVERIFY(rig.events->hasListeners("job"));
    }

    // Longer than what it takes to cut: the answers wait in the socket
    void busyThreadCutsNobody()
    {
        EventLimits limits = quickTicks(10);
        limits.tickMs = 100;        // 3 s of silence cut
        limits.closeTicks = 10;     // 1 s to answer a close
        Rig rig;
        QVERIFY(rig.start(limits));
        ClientThread client(rig.url());
        const QPointer<QTcpSocket> tcp = rig.add("job");
        QVERIFY(tcp);
        for (int i = 0; i < 2; ++i) {
            QTest::qWait(1200);     // a ping or more
            QThread::msleep(4000);
            QTest::qWait(500);
            QVERIFY(connected(tcp));
            QCOMPARE(client.closeCode.load(), 0);
        }
        rig.events->sendState("job", state("running"));
        QTRY_COMPARE_WITH_TIMEOUT(client.messages().size(), 1, kWaitMs);

        // Half way through a close, with one that answers late, but in time
        RawClient late;
        const QPointer<QTcpSocket> lateTcp = rig.add(late);
        QVERIFY(lateTcp);
        rig.events->close("job", "ended");
        // Not longer: Qt gives up by itself on a close unanswered for 3 s
        QThread::msleep(1500);
        QTRY_COMPARE_WITH_TIMEOUT(late.closeCode, 1000, kWaitMs);
        QTest::qWait(2 * limits.tickMs);    // the tick after the stall, surely
        QVERIFY(connected(lateTcp));
        late.send(Close, QByteArray("\x03\xe8", 2));
        QTRY_VERIFY_WITH_TIMEOUT(late.gone(), kWaitMs);
        QTRY_COMPARE_WITH_TIMEOUT(client.closeCode.load(), 1000, kWaitMs);
        QCOMPARE(client.reason(), "ended");
    }

    void pingFloodIsCut()
    {
        Rig rig;
        QVERIFY(rig.start(quickTicks()));
        RawClient client;
        client.open(rig.server->serverPort(), false);
        auto [socket, serverSide] = rig.take();
        const QPointer<QTcpSocket> tcp = serverSide;
        QVERIFY(socket && tcp);
        qint64 worst = 0;
        // Before the one of add(): what Qt has just answered is still there
        connect(tcp, &QTcpSocket::readyRead, this,
                [&worst, &tcp] { worst = qMax(worst, unsentBytes(tcp)); });
        rig.events->add(std::move(socket), tcp, "job", rig.key);
        QTRY_VERIFY_WITH_TIMEOUT(client.upgraded, kWaitMs);

        client.socket->setReadBufferSize(1);
        const QByteArray pings = frame(Ping, QByteArray(125, 'y')).repeated(500);
        qint64 sent = 0;
        const QDeadlineTimer limit(60000);
        while (connected(tcp) && worst < 16 * kMiB && sent < 256 * kMiB
               && !limit.hasExpired()) {
            if (client.socket->bytesToWrite() < kMiB)
                sent += client.socket->write(pings);
            QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        }
        QVERIFY2(!connected(tcp), QByteArray::number(worst));
        QVERIFY2(worst > 4 * kMiB && worst <= 4 * kMiB + 64 * 1024,
                 QByteArray::number(worst));
        QVERIFY(!rig.events->hasListeners("job"));
    }

    void closeWithoutAnswerIsCut()
    {
        Rig rig;
        QVERIFY(rig.start(quickTicks()));
        RawClient client;
        QVERIFY(rig.add(client));
        rig.events->close("job", "ended");
        QTRY_COMPARE_WITH_TIMEOUT(client.closeCode, 1000, kWaitMs);
        QCOMPARE(client.reason, "ended");
        QVERIFY(!rig.events->hasListeners("job"));
        QTRY_VERIFY_WITH_TIMEOUT(client.gone(), kWaitMs);

        // Qt gives up on that one by itself, but not while something is left to
        // send: only the ticks end this one
        RawClient stuck;
        const QPointer<QTcpSocket> tcp = rig.add(stuck, "stuck");
        QVERIFY(tcp);
        QVERIFY(rig.stopsReading(stuck, tcp, "stuck"));
        rig.events->close("stuck", "ended");
        QTRY_VERIFY_WITH_TIMEOUT(
            rig.events->findChildren<QWebSocket *>().isEmpty(), kWaitMs);
    }

    // Qt closes only once what is left to send has gone: never, if it is not
    // read, and a client may go on sending pongs
    void closeThatCannotEndIsCut()
    {
        Rig rig;
        QVERIFY(rig.start(quickTicks()));
        RawClient client;
        const QPointer<QTcpSocket> tcp = rig.add(client);
        QVERIFY(tcp);
        QVERIFY(rig.stopsReading(client, tcp, "job"));
        client.send(Close, QByteArray("\x03\xe8", 2));
        QTRY_VERIFY_WITH_TIMEOUT(!connected(tcp), kWaitMs);
        QTRY_VERIFY_WITH_TIMEOUT(
            rig.events->findChildren<QWebSocket *>().isEmpty(), kWaitMs);
    }

    void largeMessageIsCut()
    {
        Rig rig;
        QVERIFY(rig.start(quickTicks()));
        WsClient client;
        QVERIFY(rig.add(client));
        client.socket.setOutgoingFrameSize(600);    // each frame is small
        client.socket.sendTextMessage(QString(2048, 'x'));
        QTRY_COMPARE_WITH_TIMEOUT(client.closeCode, 1009, kWaitMs);

        // Also one that does not answer to that close
        RawClient silent;
        QVERIFY(rig.add(silent));
        silent.send(Text, QByteArray(2048, 'x'));
        QTRY_COMPARE_WITH_TIMEOUT(silent.closeCode, 1009, kWaitMs);
        QTRY_VERIFY_WITH_TIMEOUT(silent.gone(), kWaitMs);
        QVERIFY(!rig.events->hasListeners("job"));
    }

    void messagesAreIgnored()
    {
        Rig rig;
        QVERIFY(rig.start(quickTicks()));
        WsClient client;
        client.socket.open(rig.url());
        auto [socket, tcp] = rig.take();
        QVERIFY(socket && tcp);
        QCOMPARE(tcp->readBufferSize(), 0);
        rig.events->add(std::move(socket), tcp, "job", rig.key);
        QCOMPARE(tcp->readBufferSize(), 8 * 1024);
        QTRY_COMPARE_WITH_TIMEOUT(client.socket.state(),
                                  QAbstractSocket::ConnectedState, kWaitMs);

        client.socket.sendTextMessage("{\"type\":\"stop\"}");
        client.socket.sendBinaryMessage(QByteArray(1024, 'x'));
        QTest::qWait(300);
        rig.events->sendState("job", state("running"));
        QTRY_COMPARE_WITH_TIMEOUT(client.messages.size(), 1, kWaitMs);
        QCOMPARE(client.closeCode, 0);
    }

    void revokedKeyIsCut()
    {
        keyIsCut(true);
    }

    void expiredKeyIsCut()
    {
        keyIsCut(false);
    }

    void unreadableKeysCutAll()
    {
        Rig rig;
        QVERIFY(rig.start(quickTicks()));
        WsClient first, second;
        QVERIFY(rig.add(first));
        QVERIFY(rig.add(second, "other"));
        QVERIFY(rig.sql("DROP TABLE keys"));
        QTRY_COMPARE_WITH_TIMEOUT(first.closeCode, 1011, kWaitMs);
        QTRY_COMPARE_WITH_TIMEOUT(second.closeCode, 1011, kWaitMs);
        QCOMPARE(first.reason, "internal");
        QCOMPARE(second.reason, "internal");
    }

    void closingIsTold_data()
    {
        QTest::addColumn<bool>("serverFirst");  // as main() does
        QTest::addColumn<bool>("tls");
        QTest::newRow("serverFirst") << true << false;
        QTest::newRow("serverFirstTls") << true << true;
        QTest::newRow("eventsFirst") << false << false;
    }

    void closingIsTold()
    {
        QFETCH(bool, serverFirst);
        QFETCH(bool, tls);
        Rig rig;
        QVERIFY(rig.start({}, tls));
        ClientThread client(rig.url());
        const QPointer<QTcpSocket> tcp = rig.add("job");
        QVERIFY(tcp);
        ClientThread ended(rig.url());
        QVERIFY(rig.add("other"));
        rig.events->sendState("job", state("running"));
        QTRY_COMPARE_WITH_TIMEOUT(client.messages().size(), 1, kWaitMs);

        // From here on the loop of this thread does not run
        rig.events->sendState("job", state("completed"));
        rig.events->sendState("other", state("cancelled"));
        rig.events->close("other", "ended");
        rig.events->closeAll();
        if (serverFirst) {
            rig.server.reset();
            QVERIFY(!tcp);      // its socket dies with it
            // As close() of the destructor of the jobs, after that of main()
            rig.events->closeAll();
        }
        rig.events.reset();

        const QDeadlineTimer limit(kWaitMs);
        while ((!client.closeCode || !ended.closeCode) && !limit.hasExpired())
            QThread::msleep(10);
        QCOMPARE(client.closeCode.load(), 1001);
        QCOMPARE(client.reason(), "closing");
        QCOMPARE(statesOf(client.messages()),
                 (QStringList{"running", "completed"}));
        QCOMPARE(ended.closeCode.load(), 1000);
        QCOMPARE(ended.reason(), "ended");
        QCOMPARE(statesOf(ended.messages()), QStringList{"cancelled"});
    }

    void serverTakesItsSockets_data()
    {
        QTest::addColumn<bool>("tls");
        QTest::newRow("plain") << false;
        QTest::newRow("tls") << true;
    }

    // Not how main() closes, but nothing may be left pointing at them
    void serverTakesItsSockets()
    {
        QFETCH(bool, tls);
        Rig rig;
        QVERIFY(rig.start(quickTicks(), tls));
        ClientThread client(rig.url());
        const QPointer<QTcpSocket> tcp = rig.add("job");
        QVERIFY(tcp);
        rig.server.reset();
        QVERIFY(!tcp);
        QVERIFY(!rig.events->hasListeners("job"));
        rig.events->sendState("job", state("running"));
        rig.events->sendStats("job", QJsonArray{1},
                              QDateTime::currentDateTimeUtc());
        rig.events->close("job", "ended");
        rig.events->closeAll();
        QTRY_VERIFY_WITH_TIMEOUT(
            rig.events->findChildren<QWebSocket *>().isEmpty(), kWaitMs);
    }

    void sameStateIsSentOnce()
    {
        Rig rig;
        QVERIFY(rig.start());
        WsClient first, second;
        QVERIFY(rig.add(first));
        rig.events->sendState("job", state("draft"));
        rig.events->sendState("job", state("draft"));
        QVERIFY(rig.add(second));
        // The new one has not been told
        rig.events->sendState("job", state("draft"));
        rig.events->sendState("job", state("running"));
        rig.events->sendState("job", state("running"));
        const QDateTime at = QDateTime::currentDateTimeUtc();
        for (int i = 0; i < 2; ++i) {
            QTest::qWait(100);      // nothing left to send
            rig.events->sendStats("job", QJsonArray{1}, at);
        }
        rig.events->close("job", "ended");
        for (WsClient *client : {&first, &second}) {
            QTRY_COMPARE_WITH_TIMEOUT(client->closeCode, 1000, kWaitMs);
            QCOMPARE(statesOf(client->messages),
                     (QStringList{"draft", "running"}));
            QCOMPARE(client->messages.size(), 3);
        }
    }

    void closedOnesLeaveNothing()
    {
        EventLimits limits = quickTicks(4);
        limits.listeners = 4;
        Rig rig;
        QVERIFY(rig.start(limits));
        WsClient leaves, told;
        RawClient drops, silent;
        QVERIFY(rig.add(leaves, "a"));
        QVERIFY(rig.add(drops, "b"));
        QVERIFY(rig.add(told, "c"));
        QVERIFY(!rig.events->isFull());
        QVERIFY(rig.add(silent, "d"));
        QVERIFY(rig.events->isFull());

        leaves.socket.close();
        drops.socket->abort();
        rig.events->close("c", "ended");
        QTRY_VERIFY_WITH_TIMEOUT(
            rig.events->findChildren<QWebSocket *>().isEmpty(), kWaitMs);
        QVERIFY(!rig.events->isFull());
        for (const char *job : {"a", "b", "c", "d"})
            QVERIFY(!rig.events->hasListeners(job));

        // One that was gone before it was given
        RawClient gone;
        gone.open(rig.server->serverPort(), false);
        auto [socket, serverSide] = rig.take();
        const QPointer<QTcpSocket> tcp = serverSide;
        QVERIFY(socket && tcp);
        gone.socket->abort();
        QTRY_COMPARE_WITH_TIMEOUT(socket->state(),
                                  QAbstractSocket::UnconnectedState, kWaitMs);
        // Qt may have thrown its socket away by now
        rig.events->add(std::move(socket), tcp, "e", rig.key);
        QVERIFY(!rig.events->hasListeners("e"));    // at once: not one tick
        QTRY_VERIFY_WITH_TIMEOUT(
            rig.events->findChildren<QWebSocket *>().isEmpty(), kWaitMs);

        // Nor one without its socket
        WsClient without;
        without.socket.open(rig.url());
        auto [another, itsSocket] = rig.take();
        QVERIFY(another && itsSocket);
        rig.events->add(std::move(another), nullptr, "f", rig.key);
        QVERIFY(!rig.events->hasListeners("f"));
    }
};

QTEST_GUILESS_MAIN(TestJobEvents)
#include "tst_jobevents.moc"
