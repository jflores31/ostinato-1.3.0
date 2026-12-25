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

// Unit tests for the optional TLS of the RPC (rpc/rpctls.*, rpc/rpcserver.*,
// rpc/rpcconn.*, rpc/pbrpcchannel.*): the settings, and the modes of drone
// against clients with and without TLS, with the fingerprint of the
// certificate pinned. drone is an RpcServer in this process, on 127.0.0.1, with
// the certificates of tests/tls (test only: their keys are public). No real
// traffic.

#include "pbrpcchannel.h"
#include "rpcserver.h"
#include "rpcservertest.h"
#include "rpctls.h"
#include "rpctoken.h"

#include <QHostAddress>
#include <QSignalSpy>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslKey>
#include <QSslSocket>
#include <QTcpServer>
#include <QTcpSocket>
#include <QThread>
#include <QtTest>

#include <chrono>

namespace {

const char kTestFingerprint[] =
    "B0:78:45:ED:6C:B4:70:E9:EE:31:52:65:DE:B6:F1:3D:89:00:CF:C3:7E:3F:14:AA:"
    "93:84:6A:65:95:72:27:CD";

QString tlsFile(const char *name)
{
    return QString::fromUtf8(OST_TLS_DIR) + QLatin1Char('/')
           + QString::fromUtf8(name);
}

// A client that only records what it is sent, and closes: a drone that does
// not speak TLS
class RecordingServer : public QTcpServer
{
public:
    QByteArray received;
    int accepted{0};
    bool silent{false};     // records and never answers (nor closes)

protected:
    void incomingConnection(qintptr descriptor) override
    {
        accepted++;
        auto *s = new QTcpSocket(this);
        s->setSocketDescriptor(descriptor);
        QObject::connect(s, &QTcpSocket::readyRead, this, [this, s]() {
            received += s->readAll();
            if (silent)
                return;
            // What drone 1.3.0 would say to bytes it does not know (an ERROR
            // frame in clear), and close
            const char error[] = { 0, 4, 0, 15, 0, 0, 0, 2, 'n', 'o' };
            s->write(error, sizeof(error));
            s->disconnectFromHost();
        });
    }
};

// Copies what goes between a client and drone, and records both directions
class RecordingProxy : public QTcpServer
{
public:
    QByteArray toServer, toClient;

    void setTarget(quint16 port) { targetPort_ = port; }

protected:
    void incomingConnection(qintptr descriptor) override
    {
        auto *client = new QTcpSocket(this);
        client->setSocketDescriptor(descriptor);
        auto *server = new QTcpSocket(this);
        server->connectToHost(QHostAddress::LocalHost, targetPort_);

        QObject::connect(client, &QTcpSocket::readyRead, this,
                         [this, client, server]() {
            const QByteArray d = client->readAll();
            toServer += d;
            server->write(d);
        });
        QObject::connect(server, &QTcpSocket::readyRead, this,
                         [this, client, server]() {
            const QByteArray d = server->readAll();
            toClient += d;
            client->write(d);
        });
        QObject::connect(client, &QTcpSocket::disconnected, server,
                         &QTcpSocket::disconnectFromHost);
        QObject::connect(server, &QTcpSocket::disconnected, client,
                         &QTcpSocket::disconnectFromHost);
    }

private:
    quint16 targetPort_{0};
};

// A TLS client that takes any certificate (the one of the test is self signed)
void connectTlsClient(QSslSocket *socket, quint16 port)
{
    QObject::connect(socket, &QSslSocket::sslErrors, socket,
                     [socket](const QList<QSslError> &errors) {
        socket->ignoreSslErrors(errors);
    });
    socket->connectToHostEncrypted("127.0.0.1", port);
}

// Every record is a handshake (0x16), alert (0x15) or change cipher spec
// (0x14) of TLS, and they are all there, whole: no frame of the RPC, no
// application data (0x17)
bool onlyHandshakeRecords(const QByteArray &d)
{
    int pos = 0;
    while (pos < d.size()) {
        if (d.size() - pos < 5)
            return false;
        const uchar type = uchar(d.at(pos));
        if ((type != 0x16 && type != 0x15 && type != 0x14)
                || uchar(d.at(pos + 1)) != 3)
            return false;
        pos += 5 + ((uchar(d.at(pos + 3)) << 8) | uchar(d.at(pos + 4)));
    }
    return !d.isEmpty() && pos == d.size();
}

OstProto::VersionInfo *versionInfo(const QByteArray &token)
{
    auto *req = new OstProto::VersionInfo;
    req->set_version("1.3.0");
    req->set_rpc_features(kRpcFeatureCallId);
    if (!token.isEmpty())
        req->set_auth_token(token.toStdString());
    return req;
}

// checkVersion through a channel
struct VersionCall
{
    VersionCall(PbRpcChannel *channel, const QByteArray &token = QByteArray())
        : stub(channel),
          ctl(versionInfo(token), new OstProto::VersionCompatibility)
    {
        stub.checkVersion(&ctl,
                          static_cast<OstProto::VersionInfo*>(ctl.request()),
                          static_cast<OstProto::VersionCompatibility*>(
                              ctl.response()),
                          &done);
    }

    OstProto::OstService::Stub stub;
    PbRpcController ctl;
    CountClosure done;
};

// getPortIdList through a channel
struct PortIdsCall
{
    explicit PortIdsCall(PbRpcChannel *channel)
        : stub(channel),
          ctl(new OstProto::Void, new OstProto::PortIdList)
    {
        stub.getPortIdList(&ctl, static_cast<OstProto::Void*>(ctl.request()),
                           static_cast<OstProto::PortIdList*>(ctl.response()),
                           &done);
    }

    OstProto::OstService::Stub stub;
    PbRpcController ctl;
    CountClosure done;
};

} // namespace

class TestRpcTls : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        // A missing backend is a failure, not a skip: these are the tests of it
        QVERIFY2(QSslSocket::supportsSsl(), "Qt has no TLS backend");
        config_ = QSslConfiguration::defaultConfiguration();
        QString problem;
        QVERIFY2(loadRpcTlsCertificate(tlsFile("test-rsa.p12"), &config_,
                                       &problem),
                 qPrintable(problem));
        fingerprint_ = rpcCertificateFingerprint(config_.localCertificate());
        QCOMPARE(fingerprint_, QByteArray(kTestFingerprint));
    }

    // ----- settings -----

    void tlsModeFromSetting_data()
    {
        QTest::addColumn<QVariant>("value");
        QTest::addColumn<bool>("valid");
        QTest::addColumn<int>("mode");

        QTest::newRow("off") << QVariant("off") << true << int(RpcTlsMode::Off);
        QTest::newRow("optional") << QVariant("optional") << true
                                  << int(RpcTlsMode::Optional);
        QTest::newRow("required") << QVariant("required") << true
                                  << int(RpcTlsMode::Required);
        QTest::newRow("OPTIONAL") << QVariant("OPTIONAL") << true
                                  << int(RpcTlsMode::Optional);
        QTest::newRow("empty") << QVariant(QString()) << true
                               << int(RpcTlsMode::Off);
        QTest::newRow("omitted") << QVariant() << true << int(RpcTlsMode::Off);
        QTest::newRow("on") << QVariant("on") << false << int(RpcTlsMode::Off);
        QTest::newRow("yes") << QVariant("yes") << false << int(RpcTlsMode::Off);
        QTest::newRow("1") << QVariant("1") << false << int(RpcTlsMode::Off);
        // An INI value with an unquoted comma
        QTest::newRow("comma") << QVariant(QStringList{"optional", "x"})
                               << false << int(RpcTlsMode::Off);
    }

    void tlsModeFromSetting()
    {
        QFETCH(QVariant, value);
        QFETCH(bool, valid);
        QFETCH(int, mode);

        RpcTlsMode got = RpcTlsMode::Required;
        QString problem;
        QCOMPARE(rpcTlsModeFromSetting(value, &got, &problem), valid);
        if (valid) {
            QCOMPARE(int(got), mode);
            QVERIFY(problem.isEmpty());
        }
        else {
            QVERIFY(!problem.isEmpty());
        }
    }

    void loadCertificate_data()
    {
        QTest::addColumn<QString>("path");
        QTest::addColumn<bool>("valid");
        QTest::addColumn<QString>("reason");    // part of the reason

        QTest::newRow("rsa2048") << tlsFile("test-rsa.p12") << true << "";
        QTest::newRow("missing") << tlsFile("no-such-file.p12") << false
                                 << "open";
        QTest::newRow("text") << tlsFile("README.md") << false << "PKCS#12";
        QTest::newRow("rsa1024") << tlsFile("test-rsa1024.p12") << false
                                 << "2048";
        QTest::newRow("ec") << tlsFile("test-ec.p12") << false << "RSA";
    }

    void loadCertificate()
    {
        QFETCH(QString, path);
        QFETCH(bool, valid);
        QFETCH(QString, reason);

        QSslConfiguration config = QSslConfiguration::defaultConfiguration();
        QString problem;
        QCOMPARE(loadRpcTlsCertificate(path, &config, &problem), valid);
        if (!valid) {
            QVERIFY2(problem.contains(reason), qPrintable(problem));
            return;
        }

        QVERIFY(problem.isEmpty());
        QVERIFY(!config.localCertificate().isNull());
        QCOMPARE(config.privateKey().algorithm(), QSsl::Rsa);
        QCOMPARE(config.privateKey().length(), 2048);
        QCOMPARE(config.protocol(), QSsl::TlsV1_2OrLater);
    }

    void fingerprintMatchesOpenssl()
    {
        // The value of tests/tls/README.md, as "openssl x509 -fingerprint
        // -sha256" prints it
        QCOMPARE(rpcCertificateFingerprint(config_.localCertificate()),
                 QByteArray(kTestFingerprint));
        QCOMPARE(rpcCertificateFingerprint(QSslCertificate()), QByteArray());
    }

    // ----- end to end -----

    void tlsHandshakeAndCall_data()
    {
        QTest::addColumn<int>("mode");
        QTest::newRow("optional") << int(RpcTlsMode::Optional);
        QTest::newRow("required") << int(RpcTlsMode::Required);
    }

    void tlsHandshakeAndCall()
    {
        QFETCH(int, mode);
        PortIdsService service;
        RpcServer server(false);
        QVERIFY(start(&server, &service, RpcTlsMode(mode)));

        PbRpcChannel channel("127.0.0.1", server.serverPort(),
                             OstProto::Notification::default_instance());
        channel.setTls(true, fingerprint_);
        QSignalSpy connected(&channel, &PbRpcChannel::connected);
        QSignalSpy unknown(&channel, &PbRpcChannel::tlsCertificateUnknown);
        QSignalSpy mismatch(&channel, &PbRpcChannel::tlsCertificateMismatch);
        QSslSocket *socket = channel.findChild<QSslSocket*>();
        QVERIFY(socket != nullptr);
        bool encryptedFirst = false;
        QObject::connect(&channel, &PbRpcChannel::connected, this, [&]() {
            encryptedFirst = socket->isEncrypted();
        });

        channel.establish();
        QTRY_COMPARE_WITH_TIMEOUT(connected.count(), 1, 10000);
        QVERIFY(encryptedFirst);        // connected() came after encrypted()
        QVERIFY(socket->sessionProtocol() == QSsl::TlsV1_2
                || socket->sessionProtocol() == QSsl::TlsV1_3);

        VersionCall version(&channel);
        QTRY_COMPARE_WITH_TIMEOUT(version.done.runs, 1, 5000);
        QVERIFY2(!version.ctl.Failed(), qPrintable(version.ctl.ErrorString()));
        QCOMPARE(static_cast<OstProto::VersionCompatibility*>(
                     version.ctl.response())->result(),
                 OstProto::VersionCompatibility::kCompatible);
        QCOMPARE(channel.framing(), RpcFraming::V2);

        PortIdsCall ids(&channel);
        QTRY_COMPARE_WITH_TIMEOUT(ids.done.runs, 1, 5000);
        QVERIFY2(!ids.ctl.Failed(), qPrintable(ids.ctl.ErrorString()));
        QCOMPARE(static_cast<OstProto::PortIdList*>(ids.ctl.response())
                     ->port_id(0).id(), 42u);
        QCOMPARE(service.calls.load(), 1);
        QCOMPARE(unknown.count(), 0);
        QCOMPARE(mismatch.count(), 0);

        // The other end of the connection speaks the same TLS: a plain
        // QSslSocket gets the same protocol, and a call of the RPC through it
        QSslSocket raw;
        connectTlsClient(&raw, server.serverPort());
        QTRY_VERIFY_WITH_TIMEOUT(raw.isEncrypted(), 10000);
        QVERIFY(raw.sessionProtocol() == QSsl::TlsV1_2
                || raw.sessionProtocol() == QSsl::TlsV1_3);
        negotiate(&raw, true);
        raw.abort();
    }

    // Optional lets a client in clear in, as before
    void plainClientOnOptionalWorks()
    {
        PortIdsService service;
        RpcServer server(false);
        QVERIFY(start(&server, &service, RpcTlsMode::Optional));

        QTcpSocket client;
        client.connectToHost(QHostAddress::LocalHost, server.serverPort());
        QVERIFY(client.waitForConnected(5000));
        negotiate(&client, true);

        client.write(requestFrame(RpcFraming::V2, methodIndex("getPortIdList"),
                                  QByteArray(), 5));
        Reply reply;
        QVERIFY(readReply(&client, RpcFraming::V2, &reply));
        QCOMPARE(int(reply.h.type), PB_MSG_TYPE_RESPONSE);
        QCOMPARE(reply.h.callId, 5u);
    }

    // With Tls off (the default) nothing is looked at: a client in clear works
    // and a TLS client gets what it always got, the error of a message of an
    // unknown type
    void plainClientOnOffUnchanged()
    {
        PortIdsService service;
        RpcServer server(false);
        QVERIFY(start(&server, &service, RpcTlsMode::Off));

        QTcpSocket client;
        client.connectToHost(QHostAddress::LocalHost, server.serverPort());
        QVERIFY(client.waitForConnected(5000));
        negotiate(&client, false);
        client.abort();

        QSslSocket tlsClient;
        connectTlsClient(&tlsClient, server.serverPort());
        QTRY_COMPARE_WITH_TIMEOUT(tlsClient.state(),
                                  QAbstractSocket::UnconnectedState, 10000);
        QVERIFY(!tlsClient.isEncrypted());
        QCOMPARE(service.calls.load(), 0);
    }

    void plainClientOnRequiredGetsError()
    {
        PortIdsService service;
        RpcServer server(false);
        QVERIFY(start(&server, &service, RpcTlsMode::Required));

        QTcpSocket client;
        client.connectToHost(QHostAddress::LocalHost, server.serverPort());
        QVERIFY(client.waitForConnected(5000));
        OstProto::VersionInfo info;
        info.set_version("1.3.0");
        client.write(requestFrame(RpcFraming::V1, methodIndex("checkVersion"),
                                  serialized(info)));
        Reply reply;
        QVERIFY(readReply(&client, RpcFraming::V1, &reply));
        QCOMPARE(int(reply.h.type), PB_MSG_TYPE_ERROR);
        QCOMPARE(int(reply.h.method), int(methodIndex("checkVersion")));
        QCOMPARE(reply.body, QByteArray(kRpcTlsRequiredError));
        QTRY_COMPARE_WITH_TIMEOUT(client.state(),
                                  QAbstractSocket::UnconnectedState, 5000);
        QTRY_COMPARE_WITH_TIMEOUT(server.connectionCount(), 0, 5000);
        QCOMPARE(service.calls.load(), 0);

        // A channel without TLS: its done() gets the error, with that text
        PbRpcChannel channel("127.0.0.1", server.serverPort(),
                             OstProto::Notification::default_instance());
        QSignalSpy connected(&channel, &PbRpcChannel::connected);
        channel.establish();
        QTRY_COMPARE_WITH_TIMEOUT(connected.count(), 1, 5000);
        VersionCall version(&channel);
        QTRY_COMPARE_WITH_TIMEOUT(version.done.runs, 1, 5000);
        QVERIFY(version.ctl.Failed());
        QCOMPARE(version.ctl.ErrorString(), QString(kRpcTlsRequiredError));
    }

    void pinnedFingerprintMismatchFails()
    {
        PortIdsService service;
        RpcServer server(false);
        QVERIFY(start(&server, &service, RpcTlsMode::Required));

        QByteArray other = fingerprint_;
        other[0] = (other.at(0) == '0') ? '1' : '0';

        PbRpcChannel channel("127.0.0.1", server.serverPort(),
                             OstProto::Notification::default_instance());
        channel.setTls(true, other);
        QSignalSpy connected(&channel, &PbRpcChannel::connected);
        QSignalSpy unknown(&channel, &PbRpcChannel::tlsCertificateUnknown);
        QSignalSpy mismatch(&channel, &PbRpcChannel::tlsCertificateMismatch);
        channel.establish();

        QTRY_COMPARE_WITH_TIMEOUT(mismatch.count(), 1, 10000);
        QCOMPARE(mismatch.at(0).at(0).toByteArray(), other);
        QCOMPARE(mismatch.at(0).at(1).toByteArray(), fingerprint_);
        QTest::qWait(500);
        QCOMPARE(mismatch.count(), 1);
        QCOMPARE(unknown.count(), 0);
        QCOMPARE(connected.count(), 0);
        QCOMPARE(channel.state(), QAbstractSocket::UnconnectedState);
        QCOMPARE(service.calls.load(), 0);
    }

    void firstUseReportsFingerprint()
    {
        PortIdsService service;
        RpcServer server(false);
        QVERIFY(start(&server, &service, RpcTlsMode::Required));

        PbRpcChannel channel("127.0.0.1", server.serverPort(),
                             OstProto::Notification::default_instance());
        channel.setTls(true, QByteArray());
        QSignalSpy connected(&channel, &PbRpcChannel::connected);
        QSignalSpy unknown(&channel, &PbRpcChannel::tlsCertificateUnknown);
        QSignalSpy mismatch(&channel, &PbRpcChannel::tlsCertificateMismatch);
        // What PortGroup reads when the connection drops (disconnected(),
        // then error()), before the signal about the certificate comes
        bool refusedAtDisconnection = false;
        connect(&channel, &PbRpcChannel::disconnected, &channel, [&]() {
            refusedAtDisconnection = channel.certificateRefused();
        });
        channel.establish();

        QTRY_COMPARE_WITH_TIMEOUT(unknown.count(), 1, 10000);
        QVERIFY(refusedAtDisconnection);
        QCOMPARE(unknown.at(0).at(0).toByteArray(),
                 rpcCertificateFingerprint(config_.localCertificate()));
        QTest::qWait(500);
        QCOMPARE(unknown.count(), 1);
        QCOMPARE(mismatch.count(), 0);
        QCOMPARE(connected.count(), 0);
        QCOMPARE(channel.state(), QAbstractSocket::UnconnectedState);
        QCOMPARE(service.calls.load(), 0);

        // A new attempt starts again
        channel.establish();
        QVERIFY(!channel.certificateRefused());
    }

    // The TCP connection is up and the handshake is not done (a server that
    // never answers it): a call is refused at once, nothing but the handshake
    // goes out
    void callBeforeTlsIsRefused()
    {
        RecordingServer server;
        server.silent = true;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));

        PbRpcChannel channel("127.0.0.1", server.serverPort(),
                             OstProto::Notification::default_instance());
        channel.setTls(true, fingerprint_);
        QSignalSpy connected(&channel, &PbRpcChannel::connected);
        channel.establish();
        QTRY_COMPARE_WITH_TIMEOUT(channel.state(),
                                  QAbstractSocket::ConnectedState, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(!server.received.isEmpty(), 5000);

        VersionCall version(&channel);
        QTRY_COMPARE_WITH_TIMEOUT(version.done.runs, 1, 2000);
        QVERIFY(version.ctl.Failed());
        QTest::qWait(200);
        QCOMPARE(connected.count(), 0);
        QVERIFY(onlyHandshakeRecords(server.received));
    }

    // A channel with TLS never talks in clear: not to a drone with Tls off, not
    // to something that is not drone. The only thing sent is a handshake.
    void noSilentDowngrade_data()
    {
        QTest::addColumn<bool>("recording");
        QTest::newRow("drone with Tls off") << false;
        QTest::newRow("a server that records") << true;
    }

    void noSilentDowngrade()
    {
        QFETCH(bool, recording);

        PortIdsService service;
        RpcServer drone(false);
        RecordingServer recorder;
        quint16 port = 0;
        if (recording) {
            QVERIFY(recorder.listen(QHostAddress::LocalHost, 0));
            port = recorder.serverPort();
        }
        else {
            QVERIFY(start(&drone, &service, RpcTlsMode::Off));
            port = drone.serverPort();
        }

        PbRpcChannel channel("127.0.0.1", port,
                             OstProto::Notification::default_instance());
        channel.setTls(true, fingerprint_);
        QSignalSpy connected(&channel, &PbRpcChannel::connected);
        QSignalSpy errors(&channel, &PbRpcChannel::error);
        channel.establish();

        QTRY_VERIFY_WITH_TIMEOUT(errors.count() >= 1, 10000);
        // The errors PortGroup gives its "is TLS on in drone.ini?" hint for
        const int first = errors.at(0).at(0).toInt();
        QVERIFY2(first == QAbstractSocket::SslHandshakeFailedError
                     || first == QAbstractSocket::RemoteHostClosedError,
                 qPrintable(QString::number(first)));
        QVERIFY(!channel.certificateRefused());
        QTRY_COMPARE_WITH_TIMEOUT(channel.state(),
                                  QAbstractSocket::UnconnectedState, 5000);
        // 2 s: nobody connects again, in clear or otherwise
        QTest::qWait(2000);
        QCOMPARE(connected.count(), 0);
        QCOMPARE(service.calls.load(), 0);

        if (recording) {
            QCOMPARE(recorder.accepted, 1);
            QVERIFY(!recorder.received.isEmpty());
            QCOMPARE(uchar(recorder.received.at(0)), uchar(0x16));
            QVERIFY(onlyHandshakeRecords(recorder.received));
        }
    }

    // The slot of sslErrors() of the channel has returned, and the signal about
    // the certificate has not been emitted yet
    void signalsAreDeferred()
    {
        PortIdsService service;
        RpcServer server(false);
        QVERIFY(start(&server, &service, RpcTlsMode::Required));

        PbRpcChannel channel("127.0.0.1", server.serverPort(),
                             OstProto::Notification::default_instance());
        channel.setTls(true, QByteArray());
        QSignalSpy unknown(&channel, &PbRpcChannel::tlsCertificateUnknown);
        QSslSocket *socket = channel.findChild<QSslSocket*>();
        QVERIFY(socket != nullptr);

        // Connected after the one of the channel: runs after its slot
        int sslErrorsSeen = 0;
        bool emittedInside = false;
        QObject::connect(socket, &QSslSocket::sslErrors, this,
                         [&](const QList<QSslError> &) {
            sslErrorsSeen++;
            if (unknown.count() != 0)
                emittedInside = true;
        });
        channel.establish();

        QTRY_COMPARE_WITH_TIMEOUT(unknown.count(), 1, 10000);
        QVERIFY(sslErrorsSeen >= 1);
        QVERIFY(!emittedInside);
    }

    // The client sends the byte of a handshake and nothing else
    void handshakeStallCloses()
    {
        PortIdsService service;
        RpcServer server(false);
        server.setTlsHandshakeTimeout(300);
        QVERIFY(start(&server, &service, RpcTlsMode::Optional));

        QTcpSocket client;
        client.connectToHost(QHostAddress::LocalHost, server.serverPort());
        QVERIFY(client.waitForConnected(5000));
        QTRY_COMPARE_WITH_TIMEOUT(server.connectionCount(), 1, 5000);

        QElapsedTimer clock;
        clock.start();
        client.write("\x16", 1);
        QTRY_COMPARE_WITH_TIMEOUT(client.state(),
                                  QAbstractSocket::UnconnectedState, 1000);
        QVERIFY2(clock.elapsed() < 1000, qPrintable(QString::number(
                                             clock.elapsed())));
        QTRY_COMPARE_WITH_TIMEOUT(server.connectionCount(), 0, 2000);
    }

    // ----- the handshake deadline of the client -----

    // A server that accepts and never answers the ClientHello
    void stalledHandshakeTimesOut()
    {
        RecordingServer stalled;
        stalled.silent = true;
        QVERIFY(stalled.listen(QHostAddress::LocalHost, 0));
        PortIdsService service;
        RpcServer drone(false);
        QVERIFY(start(&drone, &service, RpcTlsMode::Required));

        PbRpcChannel channel("127.0.0.1", stalled.serverPort(),
                             OstProto::Notification::default_instance());
        channel.setTls(true, fingerprint_);
        channel.setTlsHandshakeTimeout(200);
        QSignalSpy connected(&channel, &PbRpcChannel::connected);
        QSignalSpy disconnected(&channel, &PbRpcChannel::disconnected);
        QSignalSpy errors(&channel, &PbRpcChannel::error);
        QString reason;
        QObject::connect(&channel, &PbRpcChannel::error, &channel, [&]() {
            reason = channel.errorString();
        });
        channel.establish();

        QTRY_COMPARE_WITH_TIMEOUT(disconnected.count(), 1, 10000);
        QCOMPARE(errors.count(), 1);
        QCOMPARE(errors.at(0).at(0).toInt(),
                 int(QAbstractSocket::SslHandshakeFailedError));
        QCOMPARE(reason, QString("the TLS handshake did not end in 0.2 s"));
        QCOMPARE(connected.count(), 0);

        // A loaded machine may need more than 200 ms for a good handshake
        channel.setTlsHandshakeTimeout(kRpcTlsHandshakeTimeoutMs);
        channel.establish(QString("127.0.0.1"), drone.serverPort());
        QTRY_COMPARE_WITH_TIMEOUT(connected.count(), 1, 10000);
        QVERIFY2(!channel.errorString().contains("did not end"),
                 qPrintable(channel.errorString()));
    }

    void endedHandshakeStopsTheTimer()
    {
        PortIdsService service;
        RpcServer server(false);
        QVERIFY(start(&server, &service, RpcTlsMode::Required));

        PbRpcChannel channel("127.0.0.1", server.serverPort(),
                             OstProto::Notification::default_instance());
        channel.setTls(true, fingerprint_);
        channel.setTlsHandshakeTimeout(2000);
        QSignalSpy connected(&channel, &PbRpcChannel::connected);
        QSignalSpy disconnected(&channel, &PbRpcChannel::disconnected);
        QSignalSpy errors(&channel, &PbRpcChannel::error);
        channel.establish();
        QTRY_COMPARE_WITH_TIMEOUT(connected.count(), 1, 10000);

        QTest::qWait(2500);
        QCOMPARE(errors.count(), 0);
        QCOMPARE(disconnected.count(), 0);
        QCOMPARE(channel.state(), QAbstractSocket::ConnectedState);
    }

    // The abort() of the attempt that timed out does not drop the one that
    // the slot of error() starts
    void reconnectFromTheErrorSlotIsKept()
    {
        RecordingServer stalled;
        stalled.silent = true;
        QVERIFY(stalled.listen(QHostAddress::LocalHost, 0));
        PortIdsService service;
        RpcServer drone(false);
        QVERIFY(start(&drone, &service, RpcTlsMode::Required));

        PbRpcChannel channel("127.0.0.1", stalled.serverPort(),
                             OstProto::Notification::default_instance());
        channel.setTls(true, fingerprint_);
        channel.setTlsHandshakeTimeout(200);
        QSignalSpy connected(&channel, &PbRpcChannel::connected);
        int failures = 0;
        QObject::connect(&channel, &PbRpcChannel::error, &channel, [&]() {
            if (++failures > 1)
                return;
            channel.tearDown();
            channel.setTlsHandshakeTimeout(kRpcTlsHandshakeTimeoutMs);
            channel.establish(QString("127.0.0.1"), drone.serverPort());
        });
        channel.establish();

        QTRY_COMPARE_WITH_TIMEOUT(connected.count(), 1, 10000);
        QCOMPARE(channel.state(), QAbstractSocket::ConnectedState);
        QCOMPARE(failures, 1);
    }

    // The token of the version check goes inside the TLS: a proxy between the
    // channel and drone sees neither the token nor the frame
    void tokenOverTlsIsNotInClear()
    {
        const QByteArray token("0123456789abcdef");
        PortIdsService service;
        service.token = token;
        RpcServer server(false);
        QVERIFY(start(&server, &service, RpcTlsMode::Required));

        RecordingProxy proxy;
        proxy.setTarget(server.serverPort());
        QVERIFY(proxy.listen(QHostAddress::LocalHost, 0));

        PbRpcChannel channel("127.0.0.1", proxy.serverPort(),
                             OstProto::Notification::default_instance());
        channel.setTls(true, fingerprint_);
        QSignalSpy connected(&channel, &PbRpcChannel::connected);
        channel.establish();
        QTRY_COMPARE_WITH_TIMEOUT(connected.count(), 1, 10000);

        VersionCall version(&channel, token);
        QTRY_COMPARE_WITH_TIMEOUT(version.done.runs, 1, 5000);
        QVERIFY2(!version.ctl.Failed(), qPrintable(version.ctl.ErrorString()));
        auto *reply = static_cast<OstProto::VersionCompatibility*>(
                          version.ctl.response());
        QCOMPARE(reply->result(), OstProto::VersionCompatibility::kCompatible);
        QVERIFY(!reply->auth_failed());

        QVERIFY(proxy.toServer.size() > 0);
        QVERIFY(proxy.toClient.size() > 0);
        QVERIFY(!proxy.toServer.contains(token));
        QVERIFY(!proxy.toClient.contains(token));
        QVERIFY(onlyTlsRecords(proxy.toServer));
        QVERIFY(onlyTlsRecords(proxy.toClient));
    }

    // A channel is used again without TLS after it was used with it
    void channelWorksWithoutTlsAfterTls()
    {
        PortIdsService service;
        RpcServer server(false);
        QVERIFY(start(&server, &service, RpcTlsMode::Optional));

        PbRpcChannel channel("127.0.0.1", server.serverPort(),
                             OstProto::Notification::default_instance());
        QSignalSpy connected(&channel, &PbRpcChannel::connected);
        QSignalSpy disconnected(&channel, &PbRpcChannel::disconnected);
        channel.setTls(true, fingerprint_);
        channel.establish();
        QTRY_COMPARE_WITH_TIMEOUT(connected.count(), 1, 10000);
        channel.tearDown();
        QTRY_COMPARE_WITH_TIMEOUT(disconnected.count(), 1, 5000);
        QTRY_COMPARE_WITH_TIMEOUT(channel.state(),
                                  QAbstractSocket::UnconnectedState, 5000);

        channel.setTls(false, QByteArray());
        channel.establish();
        QTRY_COMPARE_WITH_TIMEOUT(connected.count(), 2, 10000);
        VersionCall version(&channel);
        QTRY_COMPARE_WITH_TIMEOUT(version.done.runs, 1, 5000);
        QVERIFY2(!version.ctl.Failed(), qPrintable(version.ctl.ErrorString()));
    }

    // As slowReaderStopsBeingServed (tst_rpcserver), through TLS: the replies
    // already encrypted wait in the write buffer of the plain socket, where
    // bytesToWrite() of the TLS socket does not count them
    void slowReaderStopsBeingServedOverTls()
    {
        PortIdsService service;
        service.bigReply = true;
        RpcServer server(false);
        QVERIFY(start(&server, &service, RpcTlsMode::Required));

        QSslSocket client;
        connectTlsClient(&client, server.serverPort());
        QTRY_VERIFY_WITH_TIMEOUT(client.isEncrypted(), 10000);
        negotiate(&client, true);

        QByteArray all;
        for (quint32 id = 1; id <= 2000; id++)
            all += requestFrame(RpcFraming::V2, methodIndex("getPortIdList"),
                                QByteArray(), id);
        client.write(all);
        QVERIFY(client.waitForBytesWritten(3000));

        // No event loop: the client takes nothing from its socket meanwhile.
        // Until drone stops serving: without the brake it serves them all,
        // only slower in a slow build, so a fixed wait would not tell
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
        qInfo("served %d of 2000 requests of a client that does not read, "
              "over TLS", served);
        QVERIFY2(served < 1000, qPrintable(QString::number(served)));
        QVERIFY2(still == 8, "drone was still serving");
        client.abort();

        // The connection still holds requests of 64 KiB replies to encrypt:
        // under ASan this took 14 s
        QTRY_COMPARE_WITH_TIMEOUT(server.connectionCount(), 0, 60000);
    }

private:
    // drone listening in 127.0.0.1 with this mode and certificate
    bool start(RpcServer *server, ::google::protobuf::Service *service,
               RpcTlsMode mode)
    {
        if (mode != RpcTlsMode::Off)
            server->setTls(mode, config_);
        return server->registerService(service, QHostAddress::LocalHost, 0);
    }

    // checkVersion in v1, offering v2 or not; the reply must say yes if offered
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
    }

    // The bytes of the connection are TLS records, from the first one to the
    // last, and none of them carries a frame of the RPC in the clear
    static bool onlyTlsRecords(const QByteArray &d)
    {
        int pos = 0;
        while (pos < d.size()) {
            if (d.size() - pos < 5)
                return false;
            const uchar type = uchar(d.at(pos));
            // change cipher spec, alert, handshake, application data
            if (type < 0x14 || type > 0x17 || uchar(d.at(pos + 1)) != 3)
                return false;
            pos += 5 + ((uchar(d.at(pos + 3)) << 8) | uchar(d.at(pos + 4)));
        }
        return !d.isEmpty() && pos == d.size();
    }

    QSslConfiguration config_;
    QByteArray fingerprint_;
};

QTEST_GUILESS_MAIN(TestRpcTls)
#include "tst_rpctls.moc"
