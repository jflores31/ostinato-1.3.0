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

// ostinato-controller (controller/): its API served in this process, and the
// program run as one. Everything stays on 127.0.0.1 and ::1, and every run of
// the program takes its settings from a folder of the test

#include "apikeys.h"
#include "httpapi.h"
#include "settings.h"
#include "store.h"

#include "auditlog.h"
#include "rpctls.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QSettings>
#include <QSqlQuery>
#include <QSslSocket>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>

#include <memory>
#include <stdexcept>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <aclapi.h>
#include <sddl.h>
#endif

using namespace std::chrono_literals;

Q_DECLARE_METATYPE(Access)

namespace {

const char kHealth[] = "/api/v1/health";
const char kOpenApi[] = "/api/v1/openapi.json";
const char kCertificate[] = OST_TLS_DIR "/test-rsa.p12";

QByteArray readFile(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool writeFile(const QString &path, const QByteArray &data)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}

QList<QJsonObject> auditEntries(const QString &folder)
{
    QList<QJsonObject> entries;
    const auto lines = readFile(folder + "/audit-000001.jsonl").split('\n');
    for (const QByteArray &line : lines)
        if (!line.isEmpty())
            entries += QJsonDocument::fromJson(line).object();
    return entries;
}

QList<QJsonObject> auditEvents(const QString &folder, const QString &event)
{
    QList<QJsonObject> entries = auditEntries(folder);
    entries.removeIf([&event](const QJsonObject &entry) {
        return entry.value("event").toString() != event;
    });
    return entries;
}

quint16 freePort()
{
    QTcpServer server;
    return server.listen(QHostAddress::LocalHost, 0) ? server.serverPort() : 0;
}

int echoes = 0;     // how many times a route of the test ran
int bigAnswers = 0;

// The routes of the Controller and some of the test, one for each access
QList<Route> testRoutes()
{
    const auto echo = [](const ApiRequest &request) {
        ++echoes;
        return ApiReply{200, {
            {"ids", QJsonArray::fromStringList(request.ids)},
            {"bytes", request.body.size()},
            {"role", request.key.id.isEmpty() ? QString()
                                              : roleName(request.key.role)}}};
    };
    QList<Route> routes = apiRoutes();
    routes << Route("GET", "/api/v1/test/viewer", Access::Viewer, 0, echo)
           << Route("GET", "/api/v1/test/operator", Access::Operator, 0, echo)
           << Route("GET", "/api/v1/test/admin", Access::Admin, 0, echo)
           << Route("GET", "/api/v1/test/items/{id}", Access::Public, 0, echo)
           << Route("POST", "/api/v1/test/upload", Access::Public,
                    1024 * 1024, echo)
           << Route("POST", "/api/v1/test/small", Access::Viewer, 10, echo)
           << Route("GET", "/api/v1/test/slow", Access::Public, 0,
                    [](const ApiRequest &) {
                        QThread::msleep(1500);
                        return ApiReply{};
                    })
           << Route("GET", "/api/v1/test/throw", Access::Public, 0,
                    [](const ApiRequest &) -> ApiReply {
                        throw std::runtime_error("secret detail");
                    })
           << Route("GET", "/api/v1/test/big", Access::Public, 0,
                    [](const ApiRequest &) {
                        ++bigAnswers;
                        return ApiReply{200,
                                        {{"data", QString(64 * 1024, 'a')}}};
                    });
    return routes;
}

struct Reply
{
    int status = 0;     // 0: no answer
    QByteArray head;    // the status line and the headers
    QByteArray body;

    QByteArray header(const QByteArray &name) const
    {
        const auto lines = head.split('\n');
        for (const QByteArray &line : lines) {
            const qsizetype colon = line.indexOf(':');
            if (line.left(colon).compare(name, Qt::CaseInsensitive) == 0)
                return line.mid(colon + 1).trimmed();
        }
        return {};
    }
    QString code() const
    {
        return QJsonDocument::fromJson(body).object().value("error")
            .toObject().value("code").toString();
    }
};

// As qWaitFor(), without its sleeps of 10 ms: a Controller in this thread takes
// a request at each turn of the loop, and floods need many of them in a second
template <class Done>
bool waitBusy(Done done, int ms)
{
    QElapsedTimer timer;
    timer.start();
    while (!done()) {
        if (timer.elapsed() >= ms)
            return false;
        QCoreApplication::processEvents();
    }
    return true;
}

// A connection to a Controller. It waits in the event loop: the Controller may
// be in this thread
class Client
{
public:
    Client(quint16 port, bool tls = false,
           const QHostAddress &address = QHostAddress::LocalHost)
    {
        if (tls) {
            socket.setPeerVerifyMode(QSslSocket::VerifyNone);
            // It offers HTTP/2, which the Controller must not take
            QSslConfiguration offer = socket.sslConfiguration();
            offer.setAllowedNextProtocols(
                {QSslConfiguration::ALPNProtocolHTTP2, "http/1.1"});
            socket.setSslConfiguration(offer);
            socket.connectToHostEncrypted(address.toString(), port);
        } else {
            socket.connectToHost(address, port);
        }
        (void)QTest::qWaitFor([this, tls] {
            return tls ? socket.isEncrypted()
                       : socket.state() == QAbstractSocket::ConnectedState;
        }, 5000);
    }

    void send(const QByteArray &data)
    {
        socket.write(data);
        socket.flush();
    }

    // The next answer; status 0 if none comes
    Reply read(int ms = 5000)
    {
        Reply reply;
        (void)waitBusy([this, &reply] {
            received += socket.readAll();
            const qsizetype end = received.indexOf("\r\n\r\n");
            if (end >= 0) {
                reply.head = received.left(end);
                const qsizetype length =
                    reply.header("Content-Length").toLongLong();
                if (received.size() >= end + 4 + length) {
                    reply.status = reply.head.split(' ').value(1).toInt();
                    reply.body = received.mid(end + 4, length);
                    received.remove(0, end + 4 + length);
                    return true;
                }
            }
            return socket.state() == QAbstractSocket::UnconnectedState;
        }, ms);
        return reply;
    }

    // The other side closes it before 'ms'
    bool closedWithin(int ms)
    {
        return QTest::qWaitFor([this] {
            received += socket.readAll();
            return socket.state() == QAbstractSocket::UnconnectedState;
        }, ms);
    }

    QSslSocket socket;
    QByteArray received;
};

QByteArray request(const QByteArray &method, const QByteArray &path,
                   const QByteArray &key = {}, const QByteArray &body = {},
                   const QByteArray &headers = {})
{
    QByteArray text = method + ' ' + path + " HTTP/1.1\r\nHost: test\r\n"
        + headers;
    if (!key.isEmpty())
        text += "Authorization: Bearer " + key + "\r\n";
    if (!body.isEmpty())
        text += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
    return text + "\r\n" + body;
}

Reply get(quint16 port, const QByteArray &path, const QByteArray &key = {})
{
    Client client(port);
    client.send(request("GET", path, key));
    return client.read();
}

Limits localLimits()
{
    return limitsFor(QHostAddress::LocalHost);
}

// Those of a Controller that listens to other computers
Limits remoteLimits()
{
    return limitsFor(QHostAddress("192.0.2.1"));
}

// A Controller in this process, on 127.0.0.1
struct Controller
{
    QTemporaryDir dir;
    Store store;
    std::unique_ptr<AuditLog> log;
    AuditLog keysLog;
    std::unique_ptr<HttpApi> api;
    qint64 now = 0;     // of the log, in milliseconds

    QString folder() const { return dir.path() + "/data"; }

    bool start(const Limits &limits = localLimits(),
               const std::optional<QSslConfiguration> &tls = std::nullopt,
               const QList<Route> &routes = testRoutes())
    {
        QString error;
        if (!store.open(folder(), &error))
            return fail(error);
        log = std::make_unique<AuditLog>(1024 * 1024, 0,
                                         [this] { return now; });
        if (!log->open(folder() + "/audit", &error)
                || !keysLog.open(folder() + "/audit-keys", &error))
            return fail(error);
        api = std::make_unique<HttpApi>(routes, store, *log, limits);
        if (!api->listen(QHostAddress::LocalHost, 0, tls, &error))
            return fail(error);
        return true;
    }
    static bool fail(const QString &error)
    {
        qWarning("%s", qPrintable(error));
        return false;
    }

    quint16 port() const { return api->port(); }

    // The sockets of the connections of the Controller. A QSslSocket has a
    // socket inside, which is not one more
    QList<QTcpSocket *> sockets() const
    {
        QList<QTcpSocket *> list = api->findChildren<QTcpSocket *>();
        list.removeIf([](QTcpSocket *socket) {
            return qobject_cast<QTcpSocket *>(socket->parent()) != nullptr;
        });
        return list;
    }
    int openSockets() const
    {
        int open = 0;
        for (const QTcpSocket *socket : sockets())
            open += socket->state() != QAbstractSocket::UnconnectedState;
        return open;
    }
    qint64 unsentBytes() const
    {
        qint64 unsent = 0;
        for (const QTcpSocket *socket : sockets()) {
            unsent += socket->bytesToWrite();
            if (const auto *ssl = qobject_cast<const QSslSocket *>(socket))
                unsent += ssl->encryptedBytesToWrite();
        }
        return unsent;
    }

    QByteArray key(Role role, QString *id = nullptr)
    {
        ApiKey made;
        QString error;
        const auto key = createKey(store, keysLog, role, "test", kKeyDays,
                                   &made, &error);
        if (!key)
            fail(error);
        if (id)
            *id = made.id;
        return key.value_or(QByteArray());
    }

    bool sql(const QString &statement)
    {
        QSqlQuery query(store.database());
        return query.exec(statement) || fail(statement);
    }
};

// --- The program ----------------------------------------------------------

struct Run
{
    int exitCode = -1;
    QByteArray out;
    QByteArray err;

    QJsonObject doc() const { return QJsonDocument::fromJson(out).object(); }
    QByteArray dump() const
    {
        return QByteArray::number(exitCode) + "\nout: " + out + "\nerr: " + err;
    }
};

Run runController(const QStringList &args)
{
    QProcess process;
    process.start(QStringLiteral(OSTINATO_CONTROLLER), args);
    Run run;
    if (!process.waitForFinished(30000)) {
        process.kill();
        process.waitForFinished();
        run.err = "ostinato-controller did not finish";
        return run;
    }
    if (process.exitStatus() == QProcess::NormalExit)
        run.exitCode = process.exitCode();
    run.out = process.readAllStandardOutput();
    run.err = process.readAllStandardError();
    return run;
}

// controller.ini of a folder of the test: its data goes in 'data' beside it
QString writeIni(const QTemporaryDir &dir, const QByteArray &text)
{
    const QString path = dir.path() + "/controller.ini";
    return writeFile(path, text) ? path : QString();
}

QByteArray ini(quint16 port, const QByteArray &address = "127.0.0.1")
{
    return "[Server]\nAddress=" + address + "\nPort="
        + QByteArray::number(port) + "\n[Storage]\nFolder=data\n";
}

// 'serve' running; killed with it
struct Serve
{
    QProcess process;
    QByteArray err;

    // true: it listens. false: it ended
    bool start(const QString &config)
    {
        process.start(QStringLiteral(OSTINATO_CONTROLLER),
                      {"serve", "--config", config});
        (void)QTest::qWaitFor([this] {
            err += process.readAllStandardError();
            return err.contains("listening on")
                || process.state() == QProcess::NotRunning;
        }, 15000);
        return err.contains("listening on");
    }
    ~Serve()
    {
        process.kill();
        process.waitForFinished();
    }
};

#ifdef Q_OS_WIN
// Who the access list of a file names, as SIDs; "*" if it has none, which lets
// everyone in
QStringList accessNames(const QString &path)
{
    PACL dacl = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (GetNamedSecurityInfoW(
            reinterpret_cast<const wchar_t *>(
                QDir::toNativeSeparators(path).utf16()),
            SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr,
            &dacl, nullptr, &descriptor) != ERROR_SUCCESS)
        return {"?"};
    QStringList names;
    if (!dacl)
        names += "*";
    for (DWORD i = 0; dacl && i < dacl->AceCount; ++i) {
        void *ace = nullptr;
        if (!GetAce(dacl, i, &ace))
            continue;
        const auto *allowed = static_cast<ACCESS_ALLOWED_ACE *>(ace);
        if (allowed->Header.AceType != ACCESS_ALLOWED_ACE_TYPE)
            continue;
        LPWSTR sid = nullptr;
        if (ConvertSidToStringSidW(const_cast<DWORD *>(&allowed->SidStart),
                                   &sid)) {
            names += QString::fromWCharArray(sid);
            LocalFree(sid);
        }
    }
    LocalFree(descriptor);
    return names;
}

// Everyone, Users, Authenticated Users
bool openToOthers(const QStringList &names)
{
    for (const char *sid : {"*", "?", "S-1-1-0", "S-1-5-32-545", "S-1-5-11"})
        if (names.contains(QLatin1String(sid)))
            return true;
    return false;
}
#endif

} // namespace

class TestController : public QObject
{
    Q_OBJECT

private slots:
    // --- Who gets in ------------------------------------------------------

    void roleMatrix_data()
    {
        QTest::addColumn<QString>("credential");
        QTest::addColumn<Access>("access");
        QTest::addColumn<int>("status");

        const struct { const char *name; Access access; } accesses[] = {
            {"public", Access::Public}, {"viewer", Access::Viewer},
            {"operator", Access::Operator}, {"admin", Access::Admin}};
        const QStringList roles = {"viewer", "operator", "admin"};
        const QStringList bad = {"none", "malformed", "unknown", "expired",
                                 "revoked", "inUrl", "twoHeaders"};
        for (const auto &[name, access] : accesses) {
            for (const QString &credential : roles + bad) {
                int status = 200;
                if (access != Access::Public)
                    status = bad.contains(credential) ? 401
                        : roles.indexOf(credential) + 1 < int(access) ? 403
                                                                      : 200;
                QTest::addRow("%s-%s", qPrintable(credential), name)
                    << credential << access << status;
            }
        }
    }

    void roleMatrix()
    {
        QFETCH(QString, credential);
        QFETCH(Access, access);
        QFETCH(int, status);

        Controller controller;
        QVERIFY(controller.start());
        const auto role = roleFromName(credential);
        const QByteArray key = controller.key(role.value_or(Role::Admin));
        QVERIFY(!key.isEmpty());

        QByteArray path = access == Access::Public ? kHealth
            : access == Access::Viewer ? "/api/v1/test/viewer"
            : access == Access::Operator ? "/api/v1/test/operator"
                                         : "/api/v1/test/admin";
        QByteArray sent = key;
        QByteArray headers;
        if (credential == "none") {
            sent.clear();
        } else if (credential == "malformed") {
            sent = "ostk_short";
        } else if (credential == "unknown") {
            sent = "ostk_" + QByteArray(43, 'A');
        } else if (credential == "expired") {
            QVERIFY(controller.sql("UPDATE keys SET expires = 1"));
        } else if (credential == "revoked") {
            QVERIFY(controller.sql("UPDATE keys SET revoked = 1"));
        } else if (credential == "inUrl") {
            path += "?access_token=" + key + "&key=" + key;
            sent.clear();
        } else if (credential == "twoHeaders") {
            headers = "Authorization: Bearer " + key + "\r\n";
        }

        Client client(controller.port());
        client.send(request("GET", path, sent, {}, headers));
        const Reply reply = client.read();
        QVERIFY2(reply.status == status, (reply.head + reply.body).constData());
        QCOMPARE(reply.header("Cache-Control"), "no-store");
        QCOMPARE(reply.header("X-Content-Type-Options"), "nosniff");
        QCOMPARE(reply.header("Access-Control-Allow-Origin"), "");
        if (status == 401) {
            QCOMPARE(reply.code(), "unauthorized");
            QCOMPARE(reply.header("WWW-Authenticate"), "Bearer");
        } else if (status == 403) {
            QCOMPARE(reply.code(), "forbidden");
        }
    }

    // Which of the five it was goes to the log, not to the client
    void refusalsLookTheSame()
    {
        Controller controller;
        QVERIFY(controller.start());
        QString expiredId, revokedId;
        const QByteArray expired = controller.key(Role::Admin, &expiredId);
        const QByteArray revoked = controller.key(Role::Admin, &revokedId);
        QVERIFY(controller.sql("UPDATE keys SET expires = 1 WHERE id = '"
                               + expiredId + "'"));
        QString error;
        QVERIFY2(revokeKey(controller.store, controller.keysLog, revokedId,
                           &error), qPrintable(error));

        const QList<QByteArray> keys = {
            {}, "nonsense", "ostk_" + QByteArray(43, 'B'), expired, revoked};
        QByteArray first;
        for (const QByteArray &key : keys) {
            const Reply reply = get(controller.port(), kOpenApi, key);
            QCOMPARE(reply.status, 401);
            QByteArray head = reply.head;
            const qsizetype date = head.indexOf("Date:");
            if (date >= 0)
                head.remove(date, head.indexOf('\n', date) - date);
            if (first.isEmpty())
                first = head + reply.body;
            QCOMPARE(head + reply.body, first);
        }

        const auto entries =
            auditEvents(controller.folder() + "/audit", "auth_failed");
        QCOMPARE(entries.size(), 5);
        const char *const reasons[] = {"missing", "malformed", "unknown",
                                       "expired", "revoked"};
        const QStringList ids = {{}, {}, {}, expiredId, revokedId};
        for (int i = 0; i < 5; ++i) {
            QCOMPARE(entries.at(i).value("reason").toString(), reasons[i]);
            QCOMPARE(entries.at(i).value("client").toString(), "127.0.0.1");
            QCOMPARE(entries.at(i).value("id").toString(), ids.at(i));
        }
    }

    void revokedKeyStopsAtOnce()
    {
        Controller controller;
        QVERIFY(controller.start());
        QString id;
        const QByteArray key = controller.key(Role::Viewer, &id);

        Client client(controller.port());
        client.send(request("GET", kOpenApi, key));
        QCOMPARE(client.read().status, 200);
        QString error;
        QVERIFY2(revokeKey(controller.store, controller.keysLog, id, &error),
                 qPrintable(error));
        client.send(request("GET", kOpenApi, key));
        QCOMPARE(client.read().status, 401);
    }

    // --- Routes -----------------------------------------------------------

    void everyRouteHasARole()
    {
        Controller controller;
        QVERIFY(controller.start());
        const QList<Route> routes = apiRoutes();
        QVERIFY(routes.size() >= 2);
        for (const Route &route : routes) {
            const bool health = route.pattern == kHealth;
            QVERIFY2((route.access == Access::Public) == health,
                     qPrintable(route.pattern));
            Client client(controller.port());
            client.send(request(route.method, route.pattern.toUtf8()));
            QCOMPARE(client.read().status, health ? 200 : 401);
        }
        const Reply reply = get(controller.port(), kHealth);
        QCOMPARE(reply.body, R"({"ok":true})");
    }

    void routesMatchOpenApi()
    {
        Controller controller;
        QVERIFY(controller.start());
        const Reply reply = get(controller.port(), kOpenApi,
                                controller.key(Role::Viewer));
        QCOMPARE(reply.status, 200);
        QCOMPARE(reply.header("Content-Type"), "application/json");
        const QJsonObject paths =
            QJsonDocument::fromJson(reply.body).object().value("paths")
                .toObject();

        QStringList documented, served;
        for (auto path = paths.begin(); path != paths.end(); ++path)
            for (const QString &method : path.value().toObject().keys())
                documented += method.toUpper() + ' ' + path.key();
        for (const Route &route : apiRoutes())
            served += QString::fromLatin1(route.method) + ' ' + route.pattern;
        documented.sort();
        served.sort();
        QCOMPARE(documented, served);
    }

    void unknownRouteAndMethod_data()
    {
        QTest::addColumn<QByteArray>("method");
        QTest::addColumn<QByteArray>("path");
        QTest::addColumn<int>("status");
        QTest::addColumn<QByteArray>("allow");

        const auto row = [](const char *name, const QByteArray &method,
                            const QByteArray &path, int status,
                            const QByteArray &allow = {}) {
            QTest::newRow(name) << method << path << status << allow;
        };
        row("unknown", "GET", "/api/v1/nothing", 404);
        row("root", "GET", "/", 404);
        row("trailingSlash", "GET", "/api/v1/health/", 404);
        row("doubleSlash", "GET", "/api/v1//health", 404);
        row("otherCase", "GET", "/api/v1/Health", 404);
        row("post", "POST", kHealth, 405, "GET");
        row("head", "HEAD", kHealth, 405, "GET");
        row("options", "OPTIONS", kHealth, 405, "GET");
        row("deleteBeforeKey", "DELETE", kOpenApi, 405, "GET");
        row("headUnknown", "HEAD", "/api/v1/nothing", 404);
    }

    void unknownRouteAndMethod()
    {
        QFETCH(QByteArray, method);
        QFETCH(QByteArray, path);
        QFETCH(int, status);
        QFETCH(QByteArray, allow);

        Controller controller;
        QVERIFY(controller.start());
        Client client(controller.port());
        client.send(request(method, path));
        Reply reply;
        if (method == "HEAD") {     // no body, whatever Content-Length says
            QVERIFY(QTest::qWaitFor([&client] {
                client.received += client.socket.readAll();
                return client.received.contains("\r\n\r\n");
            }, 5000));
            reply.head = client.received;
            reply.status = reply.head.split(' ').value(1).toInt();
            QVERIFY(reply.head.endsWith("\r\n\r\n"));
        } else {
            reply = client.read();
            QCOMPARE(reply.code(),
                     status == 404 ? "not_found" : "method_not_allowed");
            QVERIFY(QJsonDocument::fromJson(reply.body).object()
                        .value("error").toObject().value("issues").isArray());
        }
        QCOMPARE(reply.status, status);
        QCOMPARE(reply.header("Allow"), allow);
        QCOMPARE(reply.header("Cache-Control"), "no-store");
    }

    // No upgrade to a WebSocket gets past the table. Qt HTTP Server gives one
    // to missingHandler() and closes without sending what is written there
    void upgradeIsAnOrdinaryRequest()
    {
        Controller controller;
        QVERIFY(controller.start());
        Client client(controller.port());
        client.send(request("GET", kOpenApi, {}, {},
            "Connection: Upgrade\r\nUpgrade: websocket\r\n"
            "Sec-WebSocket-Version: 13\r\n"
            "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"));
        QVERIFY(client.closedWithin(2000));
        // Qt HTTP Server hangs up right after the answer: it may get here or not
        QVERIFY2(client.received.isEmpty()
                     || client.received.startsWith("HTTP/1.1 401 "),
                 client.received.constData());
        const auto refused =
            auditEvents(controller.folder() + "/audit", "auth_failed");
        QCOMPARE(refused.size(), 1);
        QCOMPARE(refused.first().value("reason").toString(), "missing");
    }

    void addressInTheLog()
    {
        QCOMPARE(logAddress(QHostAddress("::ffff:192.0.2.1")), "192.0.2.1");
        QCOMPARE(logAddress(QHostAddress("192.0.2.1")), "192.0.2.1");
        QCOMPARE(logAddress(QHostAddress("2001:db8::1")), "2001:db8::1");
        QCOMPARE(logAddress(QHostAddress("::1")), "::1");
    }

    void listenNeedsTheLog()
    {
        Controller controller;
        QVERIFY(controller.start());
        AuditLog closed;    // never opened: nothing can be written in it
        HttpApi api(apiRoutes(), controller.store, closed, localLimits());
        QString error;
        QVERIFY(!api.listen(QHostAddress::LocalHost, 0, std::nullopt, &error));
        QVERIFY(!error.isEmpty());
        QCOMPARE(api.port(), 0);
    }

    void handlerErrorIs500()
    {
        Controller controller;
        QVERIFY(controller.start());
        const Reply reply = get(controller.port(), "/api/v1/test/throw");
        QCOMPARE(reply.status, 500);
        QCOMPARE(reply.code(), "internal");
        QVERIFY(!reply.body.contains("secret detail"));
    }

    void oddPathIs404_data()
    {
        QTest::addColumn<QByteArray>("path");
        QTest::addColumn<QByteArray>("id");     // null: 404

        const auto row = [](const char *name, const QByteArray &path,
                            const QByteArray &id = {}) {
            QTest::newRow(name) << path << id;
        };
        row("plain", "/api/v1/test/items/a.B:c-d_1", "a.B:c-d_1");
        row("decodedOnce", "/api/v1/test/items/%41", "A");
        row("dot", "/api/v1/test/items/.");
        row("dotDot", "/api/v1/test/items/..");
        row("encodedDotDot", "/api/v1/test/items/%2e%2e");
        row("up", "/api/v1/test/items/../viewer");
        row("upToHealth", "/api/v1/test/../health");
        row("encodedUpToHealth", "/api/v1/test/%2e%2e/health");
        row("slash", "/api/v1/test/items/a%2fb");
        row("nul", "/api/v1/test/items/a%00");
        row("brokenUtf8", "/api/v1/test/items/%ff%fe");
        row("accent", "/api/v1/test/items/%c3%a9");
        row("twiceEncoded", "/api/v1/test/items/%252e");
        row("empty", "/api/v1/test/items/");
        row("plus", "/api/v1/test/items/a+b");
        row("rawByte", "/api/v1/test/items/\xe9");
    }

    void oddPathIs404()
    {
        QFETCH(QByteArray, path);
        QFETCH(QByteArray, id);

        Controller controller;
        QVERIFY(controller.start());
        const Reply reply = get(controller.port(), path);
        if (id.isNull()) {
            QVERIFY2(reply.status == 404 || reply.status == 400,
                     (reply.head + reply.body).constData());
            return;
        }
        QCOMPARE(reply.status, 200);
        QCOMPARE(QJsonDocument::fromJson(reply.body).object()
                     .value("ids").toArray(), QJsonArray{QString(id)});
    }

    // --- Limits -----------------------------------------------------------

    void dripFedRequestIsCut_data()
    {
        QTest::addColumn<bool>("tls");
        QTest::addColumn<QByteArray>("first");

        const QByteArray headers = "GET /api/v1/health HTTP/1.1\r\nX-Slow: ";
        const QByteArray body = "POST /api/v1/test/upload HTTP/1.1\r\n"
                                "Host: test\r\nContent-Length: 1000\r\n\r\n";
        QTest::newRow("headers") << false << headers;
        QTest::newRow("body") << false << body;
        QTest::newRow("tlsHeaders") << true << headers;
        QTest::newRow("tlsBody") << true << body;
    }

    void dripFedRequestIsCut()
    {
        QFETCH(bool, tls);
        QFETCH(QByteArray, first);

        std::optional<QSslConfiguration> configuration;
        if (tls)
            configuration = certificate();
        Limits limits = localLimits();
        limits.request = 1000ms;
        Controller controller;
        QVERIFY(controller.start(limits, configuration));

        Client client(controller.port(), tls);
        QElapsedTimer timer;
        timer.start();
        client.send(first);
        // A byte every 200 ms: never idle
        while (client.socket.state() == QAbstractSocket::ConnectedState
               && timer.elapsed() < kDripMs) {
            client.send("a");
            QTest::qWait(200);
        }
        qInfo("closed after %lld ms", timer.elapsed());
        QVERIFY(client.socket.state() == QAbstractSocket::UnconnectedState);
        QVERIFY2(timer.elapsed() >= 900 && timer.elapsed() < 2500,
                 QByteArray::number(timer.elapsed()).constData());
    }

    // A whole request and half of the next one in the same write, then nothing:
    // the time ended with the first, and no more arrives to start it
    void halfRequestAfterAWholeOneIsCut_data()
    {
        QTest::addColumn<bool>("tls");
        QTest::newRow("plain") << false;
        QTest::newRow("tls") << true;
    }

    void halfRequestAfterAWholeOneIsCut()
    {
        QFETCH(bool, tls);

        std::optional<QSslConfiguration> configuration;
        if (tls)
            configuration = certificate();
        Limits limits = localLimits();
        limits.request = 1000ms;
        Controller controller;
        QVERIFY(controller.start(limits, configuration));

        Client client(controller.port(), tls);
        client.send(request("GET", kHealth)
                    + "GET /api/v1/health HTTP/1.1\r\nX-Half: ");
        QElapsedTimer timer;
        timer.start();
        QCOMPARE(client.read().status, 200);
        QVERIFY(client.closedWithin(3000));
        qInfo("closed after %lld ms", timer.elapsed());
        QVERIFY2(timer.elapsed() >= 900 && timer.elapsed() < 2500,
                 QByteArray::number(timer.elapsed()).constData());
    }

    // Handshakes in progress are not among the connections Qt counts
    void handshakesAreBounded_data()
    {
        QTest::addColumn<quint32>("total");
        QTest::addColumn<quint32>("perAddress");
        QTest::addColumn<int>("room");

        QTest::newRow("total") << 4u << 0u << 4;
        QTest::newRow("perAddress") << 64u << 2u << 2;
    }

    void handshakesAreBounded()
    {
        QFETCH(quint32, total);
        QFETCH(quint32, perAddress);
        QFETCH(int, room);

        Limits limits = localLimits();
        limits.connections = total;
        limits.connectionsPerAddress = perAddress;
        limits.handshake = 30000ms;     // none ends by its time
        Controller controller;
        QVERIFY(controller.start(limits, certificate()));

        // TCP without a ClientHello
        std::vector<std::unique_ptr<Client>> waiting;
        for (int i = 0; i < room; ++i)
            waiting.push_back(std::make_unique<Client>(controller.port()));
        QTRY_COMPARE(controller.openSockets(), room);
        Client extra(controller.port());
        QVERIFY(extra.closedWithin(1000));
        for (const auto &client : waiting)
            QCOMPARE(client->socket.state(), QAbstractSocket::ConnectedState);

        // One that goes leaves its place
        waiting.front()->socket.abort();
        QTRY_COMPARE(controller.openSockets(), room - 1);
        Client next(controller.port());
        QVERIFY(!next.closedWithin(500));

        // Nothing stays behind in the server
        next.socket.abort();
        waiting.clear();
        QTRY_COMPARE(controller.api->findChildren<QSslSocket *>().size(), 0);
        Client real(controller.port(), true);
        real.send(request("GET", kHealth));
        QCOMPARE(real.read().status, 200);
    }

    // Who sends requests and does not read the answers
    void unreadRepliesAreBounded_data()
    {
        QTest::addColumn<bool>("tls");
        QTest::addColumn<quint32>("perSecond");
        QTest::addColumn<QByteArray>("path");
        QTest::addColumn<int>("count");

        const QByteArray big = "/api/v1/test/big";     // 12.8 MiB of answers
        QTest::newRow("plain") << false << 0u << big << 200;
        QTest::newRow("tls") << true << 0u << big << 200;
        // Qt answers 429 by itself, and the table never sees them
        QTest::newRow("refusedByQt") << false << 1u << QByteArray(kHealth)
                                     << 60000;
    }

    void unreadRepliesAreBounded()
    {
        QFETCH(bool, tls);
        QFETCH(quint32, perSecond);
        QFETCH(QByteArray, path);
        QFETCH(int, count);

        std::optional<QSslConfiguration> configuration;
        if (tls)
            configuration = certificate();
        Limits limits = localLimits();
        limits.requestsPerSecond = perSecond;
        Controller controller;
        QVERIFY(controller.start(limits, configuration));

        Client client(controller.port(), tls);
        QTRY_COMPARE(controller.openSockets(), 1);
        client.socket.setReadBufferSize(1024);
        QByteArray many;
        for (int i = 0; i < count; ++i)
            many += request("GET", path);
        client.send(many);
        QVERIFY2(waitBusy([&controller] {
            return controller.openSockets() == 0;
        }, 5000), ("still open, unsent bytes: "
                   + QByteArray::number(controller.unsentBytes()))
                      .constData());
    }

    // Below the most that may wait, and with nothing going out or coming in to
    // tell of it
    void clientThatStopsReadingIsClosed_data()
    {
        QTest::addColumn<bool>("tls");
        QTest::addColumn<QByteArray>("last");   // the request before it stops

        const QByteArray big = "/api/v1/test/big";
        QTest::newRow("keepAlive") << false << request("GET", big);
        QTest::newRow("tls") << true << request("GET", big);
        // These end with a close that waits for what is not sent yet
        QTest::newRow("close") << false
            << request("GET", big, {}, {}, "Connection: close\r\n");
        QTest::newRow("upgrade") << false
            << request("GET", big, {}, {},
                       "Connection: Upgrade\r\nUpgrade: websocket\r\n"
                       "Sec-WebSocket-Version: 13\r\n"
                       "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n");
        QTest::newRow("refused") << false
            << request("POST", big, {}, {}, "Transfer-Encoding: chunked\r\n");
    }
    void clientThatStopsReadingIsClosed()
    {
        QFETCH(bool, tls);
        QFETCH(QByteArray, last);

        std::optional<QSslConfiguration> configuration;
        if (tls)
            configuration = certificate();
        Limits limits = localLimits();
        limits.idle = 1s;
        Controller controller;
        QVERIFY(controller.start(limits, configuration));

        Client client(controller.port(), tls);
        QTRY_COMPARE(controller.openSockets(), 1);
        client.socket.setReadBufferSize(1024);
        const QByteArray big = request("GET", "/api/v1/test/big");
        // Until the system takes no more of the answers
        qint64 stuck = 0;
        for (int i = 0; i < 1000 && !stuck; ++i) {
            // One at a time: many at once would go over the most that may wait
            const int before = bigAnswers;
            client.send(big);
            QTRY_VERIFY(bigAnswers > before);
            if (!waitBusy([&controller] { return !controller.unsentBytes(); },
                          200))
                stuck = controller.unsentBytes();
        }
        // The answer to this one waits whole behind the others
        QVERIFY(stuck > 0);
        QCOMPARE(controller.openSockets(), 1);
        client.send(last);
        // Qt HTTP Server drops an upgrade at once
        QTRY_VERIFY(controller.unsentBytes() > stuck
                    || controller.openSockets() == 0);
        QVERIFY(controller.unsentBytes() < 1024 * 1024);
        // It looks at its own limit every 5 s
        QVERIFY(waitBusy([&controller] {
            return controller.openSockets() == 0;
        }, 3000));
    }

    // Requests come faster than they are answered: they wait in the system,
    // not in the memory of the Controller
    void pipelinedInputIsBounded()
    {
        Limits limits = localLimits();
        limits.body = 64 * 1024;    // with the headers, what may be read ahead
        Controller controller;
        QVERIFY(controller.start(limits));
        Client client(controller.port());
        QTRY_COMPARE(controller.openSockets(), 1);
        QByteArray many;
        for (int i = 0; i < 60000; ++i)     // 2.3 MB
            many += request("GET", kHealth);
        client.send(many);

        qint64 most = 0;
        (void)waitBusy([&controller, &most] {
            for (const QTcpSocket *socket : controller.sockets())
                most = std::max(most, socket->bytesAvailable());
            return false;
        }, 500);
        QVERIFY2(most > 0 && most <= 128 * 1024,
                 QByteArray::number(most).constData());
    }

    // Qt HTTP Server keeps one array for each chunk of a body, without a limit,
    // and reads wrongly what follows the last one: no chunked body is taken
    void chunkedIs411_data()
    {
        QTest::addColumn<bool>("tls");
        QTest::addColumn<QByteArrayList>("pieces");     // one send each
        QTest::addColumn<QList<int>>("before");         // answers before

        const QByteArray start =
            "POST /api/v1/test/upload HTTP/1.1\r\nHost: test\r\n";
        const QByteArray chunked = "\r\n5\r\nhello\r\n0\r\n\r\n";
        const QByteArray usual =
            start + "Transfer-Encoding: chunked\r\n" + chunked;
        QByteArrayList bytes;
        for (const char byte : usual)
            bytes += QByteArray(1, byte);
        const QByteArray health = request("GET", kHealth);

        for (const bool tls : {false, true}) {
            const auto row = [tls](const char *name,
                                   const QByteArrayList &pieces,
                                   const QList<int> &before = {}) {
                QTest::addRow("%s%s", name, tls ? "-tls" : "")
                    << tls << pieces << before;
            };
            row("usual", {usual});
            row("mixedCase",
                {start + "tRaNsFeR-eNcOdInG: chunked\r\n" + chunked});
            row("splitInTheName", {start + "Transfer-Enc",
                                   "oding: chunked\r\n" + chunked});
            row("byteByByte", bytes);
            row("emptyLinesFirst", {"\r\n\r\n" + usual});
            row("afterAWholeOne", {health + usual}, {200});
            row("afterA429", {health, health, usual}, {200, 429});
            row("withContentLength",
                {start + "Content-Length: 5\r\nTransfer-Encoding: chunked\r\n"
                 + chunked});
            row("gzip", {start + "Transfer-Encoding: gzip\r\n\r\nhello"});
        }
    }

    void chunkedIs411()
    {
        QFETCH(bool, tls);
        QFETCH(QByteArrayList, pieces);
        QFETCH(QList<int>, before);

        std::optional<QSslConfiguration> configuration;
        if (tls)
            configuration = certificate();
        Limits limits = localLimits();
        if (before.contains(429)) {
            limits = remoteLimits();
            limits.requestsPerSecond = 1;
        }
        Controller controller;
        QVERIFY(controller.start(limits, configuration));
        Client client(controller.port(), tls);
        const int ran = echoes;

        QList<int> answers = before;
        for (qsizetype i = 0; i < pieces.size(); ++i) {
            client.send(pieces.at(i));
            // One answer is waited for after each whole request sent alone
            if (before.size() == 2 && i < before.size()) {
                QCOMPARE(client.read().status, answers.takeFirst());
            } else if (pieces.size() > 1) {
                QTest::qWait(20);   // time for an answer to get here
                // It reads as it sends, and stops once it is closed: what is
                // sent after that gets a reset, which loses what was not read
                client.received += client.socket.readAll();
                if (client.socket.state() != QAbstractSocket::ConnectedState)
                    break;
            }
        }
        for (const int status : std::as_const(answers))
            QCOMPARE(client.read().status, status);

        const Reply reply = client.read();
        QVERIFY2(reply.status == 411, reply.head.constData());
        QCOMPARE(reply.header("Connection"), "close");
        QCOMPARE(reply.header("Cache-Control"), "no-store");
        QCOMPARE(reply.header("X-Content-Type-Options"), "nosniff");
        QVERIFY(client.closedWithin(2000));
        QCOMPARE(client.received, "");
        QCOMPARE(echoes, ran);
    }

    // Qt HTTP Server takes a line feed alone as the end of a line in some
    // places: there is one way to read where the headers end
    void badHeadIs400_data()
    {
        QTest::addColumn<bool>("tls");
        QTest::addColumn<QByteArray>("sent");

        for (const bool tls : {false, true}) {
            const auto row = [tls](const char *name, const QByteArray &sent) {
                QTest::addRow("%s%s", name, tls ? "-tls" : "") << tls << sent;
            };
            row("lineFeeds",
                "GET /api/v1/health HTTP/1.1\nHost: test\n\n");
            row("hiddenChunked", "GET /api/v1/test/viewer HTTP/1.1\n\n"
                                 "Transfer-Encoding: chunked\n\n");
            row("oneLineFeed", "POST /api/v1/test/upload HTTP/1.1\r\n"
                               "Host: test\nContent-Length: 5\r\n\r\nhello");
            // Qt HTTP Server skips any number of them: what is looked at ends
            row("endlessEmptyLines", QByteArray("\r\n").repeated(20000)
                    + request("POST", "/api/v1/test/upload", {}, "hello"));
        }
    }

    void badHeadIs400()
    {
        QFETCH(bool, tls);
        QFETCH(QByteArray, sent);

        std::optional<QSslConfiguration> configuration;
        if (tls)
            configuration = certificate();
        Controller controller;
        QVERIFY(controller.start(localLimits(), configuration));
        Client client(controller.port(), tls);
        const int ran = echoes;

        client.send(sent);
        const Reply reply = client.read();
        QVERIFY2(reply.status == 400, reply.head.constData());
        QCOMPARE(reply.header("Connection"), "close");
        QVERIFY(client.closedWithin(2000));
        QCOMPARE(echoes, ran);
    }

    // Only the head is looked at: what a body says does not count
    void bodyMayTalkOfChunks_data()
    {
        QTest::addColumn<bool>("tls");
        QTest::addColumn<bool>("byteByByte");

        QTest::newRow("atOnce") << false << false;
        QTest::newRow("atOnce-tls") << true << false;
        QTest::newRow("byteByByte") << false << true;
        QTest::newRow("byteByByte-tls") << true << true;
    }

    void bodyMayTalkOfChunks()
    {
        QFETCH(bool, tls);
        QFETCH(bool, byteByByte);

        std::optional<QSslConfiguration> configuration;
        if (tls)
            configuration = certificate();
        Controller controller;
        QVERIFY(controller.start(localLimits(), configuration));
        Client client(controller.port(), tls);

        const QByteArray body = "Transfer-Encoding: chunked\nfoo\n\n\r\n\r\n";
        // Near the most that headers may be
        const QByteArray pad =
            "X-Pad: " + QByteArray(byteByByte ? 100 : 15000, 'a') + "\r\n";
        const QByteArray post =
            request("POST", "/api/v1/test/upload", {}, body, pad);
        for (int round = 0; round < 2; ++round) {
            if (byteByByte) {
                for (const char byte : post) {
                    client.send(QByteArray(1, byte));
                    QTest::qWait(1);
                }
            } else {
                client.send(post);
            }
            const Reply reply = client.read();
            QVERIFY2(reply.status == 200, reply.head.constData());
            QCOMPARE(QJsonDocument::fromJson(reply.body).object()
                         .value("bytes").toInt(), body.size());
        }
    }

    void requestWithoutHeaders()
    {
        Controller controller;
        QVERIFY(controller.start());
        Client client(controller.port());
        client.send("GET /api/v1/health HTTP/1.1\r\n\r\n");
        QCOMPARE(client.read().status, 200);
    }

    // With the routes of the Controller, which take none: a body is not waited
    // for, so nothing is held for it
    void realRoutesWaitForNoBody()
    {
        Controller controller;
        QVERIFY(controller.start(localLimits(), std::nullopt, apiRoutes()));
        Client client(controller.port());
        client.send("POST /api/v1/health HTTP/1.1\r\nHost: test\r\n"
                    "Content-Length: 4096\r\n\r\n");
        QCOMPARE(client.read().status, 413);
        Client other(controller.port());
        other.send(request("GET", kHealth, {}, {},
                           "X-Pad: " + QByteArray(15000, 'a') + "\r\n"));
        QCOMPARE(other.read().status, 200);
        // What is read ahead has no room for a body, but for all that is
        // looked at of a head
        Client endless(controller.port());
        const Limits limits = localLimits();
        // As many as are looked at: with more, the close can lose the answer
        endless.send(QByteArray("\r\n").repeated(
            (limits.url + limits.headers + 4096) / 2));
        QCOMPARE(endless.read().status, 400);
    }

    // A body of the most there may be, far larger than what arrives at once
    void largeBodyPasses()
    {
        Limits limits = localLimits();
        limits.body = 1024 * 1024;
        Controller controller;
        QVERIFY(controller.start(limits));
        Client client(controller.port());
        client.send(request("POST", "/api/v1/test/upload", {},
                            QByteArray(1024 * 1024, 'a')));  // its route's most
        const Reply reply = client.read();
        QCOMPARE(reply.status, 200);
        QCOMPARE(QJsonDocument::fromJson(reply.body).object()
                     .value("bytes").toInt(), 1024 * 1024);
    }

    // Slower than a moment but within the time, twice on one connection, and a
    // function that takes longer than the time
    void slowButHonestUploadPasses()
    {
        Limits limits = localLimits();
        limits.request = 1000ms;
        Controller controller;
        QVERIFY(controller.start(limits));

        Client client(controller.port());
        for (int round = 0; round < 2; ++round) {
            client.send("POST /api/v1/test/upload HTTP/1.1\r\nHost: test\r\n"
                        "Content-Length: 5\r\n\r\n");
            for (int i = 0; i < 5; ++i) {
                QTest::qWait(100);
                client.send("a");
            }
            const Reply reply = client.read();
            QCOMPARE(reply.status, 200);
            QCOMPARE(QJsonDocument::fromJson(reply.body).object()
                         .value("bytes").toInt(), 5);
            QTest::qWait(1300);     // the time of the request ended with it
        }
        client.send(request("GET", "/api/v1/test/slow"));
        QCOMPARE(client.read().status, 200);
    }

    // Qt HTTP Server wakes a connection again after an answer, now and then
    // with nothing to read: that is not the start of a request
    void wakeWithNothingIsNotARequest()
    {
        Limits limits = localLimits();
        limits.request = 1000ms;
        Controller controller;
        QVERIFY(controller.start(limits));

        Client client(controller.port());
        client.send(request("GET", kHealth));
        QCOMPARE(client.read().status, 200);
        QCOMPARE(controller.sockets().size(), 1);
        Q_EMIT controller.sockets().first()->readyRead();
        QTest::qWait(1300);
        client.send(request("GET", kHealth));
        QCOMPARE(client.read().status, 200);
    }

    void silentConnectionIsClosed_data()
    {
        QTest::addColumn<bool>("tls");
        QTest::addColumn<bool>("handshake");    // the client ends it
        QTest::addColumn<QByteArray>("sent");   // before it goes quiet

        QTest::newRow("plain") << false << false << QByteArray();
        QTest::newRow("afterTwoAtOnce")
            << false << false << request("GET", kHealth).repeated(2);
        QTest::newRow("tls") << true << true << QByteArray();
        QTest::newRow("tlsNoHello") << true << false << QByteArray();
        QTest::newRow("tlsHalfHello") << true << false
            << QByteArray("\x16\x03\x01\x02\x00\x01\x00", 7);
    }

    void silentConnectionIsClosed()
    {
        QFETCH(bool, tls);
        QFETCH(bool, handshake);
        QFETCH(QByteArray, sent);

        std::optional<QSslConfiguration> configuration;
        if (tls)
            configuration = certificate();
        Limits limits = localLimits();
        limits.idle = 1s;
        limits.handshake = 1000ms;
        Controller controller;
        QVERIFY(controller.start(limits, configuration));

        Client client(controller.port(), handshake);
        QCOMPARE(client.socket.state(), QAbstractSocket::ConnectedState);
        client.send(sent);
        QElapsedTimer timer;
        timer.start();
        QVERIFY(client.closedWithin(3000));
        qInfo("closed after %lld ms", timer.elapsed());
        QVERIFY(timer.elapsed() < 3000);
    }

    void bodyOverLimit413()
    {
        Controller controller;
        QVERIFY(controller.start());
        const QByteArray key = controller.key(Role::Viewer);
        const auto post = [&](const QByteArray &body, const QByteArray &with) {
            Client client(controller.port());
            client.send(request("POST", "/api/v1/test/small", with, body));
            return client.read();
        };
        QCOMPARE(post(QByteArray(10, 'a'), key).status, 200);
        const Reply reply = post(QByteArray(11, 'a'), key);
        QCOMPARE(reply.status, 413);
        QCOMPARE(reply.code(), "too_large");
        // The key comes first
        QCOMPARE(post(QByteArray(11, 'a'), {}).status, 401);

        // And those of every route, which Qt answers
        Client body(controller.port());
        body.send("POST /api/v1/test/upload HTTP/1.1\r\nHost: test\r\n"
                  "Content-Length: 4194305\r\n\r\n");
        QCOMPARE(body.read().status, 413);
        Client headers(controller.port());
        headers.send(request("GET", kHealth, {}, {},
                             "X-Big: " + QByteArray(17000, 'a') + "\r\n"));
        QCOMPARE(headers.read().status, 431);
        QCOMPARE(get(controller.port(),
                     "/" + QByteArray(9000, 'a')).status, 414);
    }

    void floodGets429()
    {
        Controller controller;
        QVERIFY(controller.start(remoteLimits()));
        Client client(controller.port());
        int served = 0;
        int refused = 0;
        for (int i = 0; i < 200 && !refused; ++i) {
            client.send(request("GET", kHealth));
            const int status = client.read().status;
            served += status == 200;
            refused += status == 429;
        }
        QCOMPARE(refused, 1);
        QVERIFY2(served >= 50 && served <= 110,
                 QByteArray::number(served).constData());
    }

    void connectionsPerAddress()
    {
        Controller controller;
        QVERIFY(controller.start(remoteLimits()));
        std::vector<std::unique_ptr<Client>> clients;
        for (int i = 0; i < 16; ++i) {
            clients.push_back(std::make_unique<Client>(controller.port()));
            clients.back()->send(request("GET", kHealth));
            QCOMPARE(clients.back()->read().status, 200);
        }
        Client one(controller.port());
        one.send(request("GET", kHealth));
        QVERIFY(one.read().status != 200);
    }

    // On this computer they all share the address: only the total bounds them
    void localHasOnlyTheTotal()
    {
        QCOMPARE(localLimits().connections, 64u);
        QCOMPARE(localLimits().connectionsPerAddress, 0u);
        QCOMPARE(localLimits().requestsPerSecond, 0u);
        QCOMPARE(limitsFor(QHostAddress::LocalHostIPv6).connectionsPerAddress,
                 0u);
        QCOMPARE(remoteLimits().connections, 64u);
        QCOMPARE(remoteLimits().connectionsPerAddress, 16u);
        QCOMPARE(remoteLimits().requestsPerSecond, 50u);

        Controller controller;
        QVERIFY(controller.start());
        std::vector<std::unique_ptr<Client>> clients;
        for (int i = 0; i < 64; ++i) {
            clients.push_back(std::make_unique<Client>(controller.port()));
            clients.back()->send(request("GET", kHealth));
            QCOMPARE(clients.back()->read().status, 200);
        }
        for (int i = 0; i < 100; ++i) {
            clients.front()->send(request("GET", kHealth));
            QCOMPARE(clients.front()->read().status, 200);
        }
        Client one(controller.port());
        one.send(request("GET", kHealth));
        QVERIFY(one.read(2000).status != 200);
    }

    // --- Start ------------------------------------------------------------

    void settings_data()
    {
        QTest::addColumn<QByteArray>("text");
        QTest::addColumn<QString>("problem");   // empty: it is good

        const auto row = [](const char *name, const QByteArray &text,
                            const QString &problem = {}) {
            QTest::newRow(name) << text << problem;
        };
        const QByteArray certificate =
            QByteArray("TlsCertificate=") + kCertificate + "\n";
        row("empty", "");
        row("all", "[Server]\nAddress=::1\nPort=1\n" + certificate
                       + "[Storage]\nFolder=data\n");
        row("remoteWithTls", "[Server]\nAddress=0.0.0.0\n" + certificate);
        row("unknownKey", "[Server]\nPrt=1\n", "Server/Prt");
        row("caseOfTheKey", "[Server]\nport=1\n", "Server/port");
        row("unknownSection", "[Safety]\nMaxRate=1\n", "Safety/MaxRate");
        row("noSection", "Port=1\n", "Port");
        row("name", "[Server]\nAddress=localhost\n", "Server/Address");
        row("noAddress", "[Server]\nAddress=\n", "Server/Address");
        row("shortAddress", "[Server]\nAddress=127.1\n", "Server/Address");
        row("portZero", "[Server]\nPort=0\n", "Server/Port");
        row("portBig", "[Server]\nPort=65536\n", "Server/Port");
        row("portText", "[Server]\nPort=http\n", "Server/Port");
        row("portList", "[Server]\nPort=1,2\n", "Server/Port");
        row("noFolder", "[Storage]\nFolder=\n", "Storage/Folder");
        row("noCertificate", "[Server]\nTlsCertificate=absent.p12\n",
            "Server/TlsCertificate");
        row("ecCertificate",
            "[Server]\nTlsCertificate=" OST_TLS_DIR "/test-ec.p12\n",
            "Server/TlsCertificate");
        row("broken", "[Server\nPort=1\n", "ini");
        row("allIPv4NoTls", "[Server]\nAddress=0.0.0.0\n",
            "Server/TlsCertificate");
        row("allIPv6NoTls", "[Server]\nAddress=::\n", "Server/TlsCertificate");
        row("networkNoTls", "[Server]\nAddress=192.0.2.1\n",
            "Server/TlsCertificate");
    }

    void settings()
    {
        QFETCH(QByteArray, text);
        QFETCH(QString, problem);

        QTemporaryDir dir;
        const QString file = writeIni(dir, text);
        QVERIFY(!file.isEmpty());
        QString error;
        const auto read = readSettings(file, &error);
        if (!problem.isEmpty()) {
            QVERIFY2(!read, "it was accepted");
            QVERIFY2(error.contains(problem), qPrintable(error));
            return;
        }
        QVERIFY2(read, qPrintable(error));
        if (text.isEmpty()) {
            QCOMPARE(read->address, QHostAddress(QHostAddress::LocalHost));
            QCOMPARE(read->port, 7880);
            QVERIFY(!read->tls);
            QVERIFY(QDir::isAbsolutePath(read->folder));
        } else if (text.contains("Folder=data")) {
            QCOMPARE(read->folder, dir.path() + "/data");
            QCOMPARE(read->port, 1);
            QVERIFY(read->tls);
        }
    }

    void remoteWithoutTlsRefusesToStart_data()
    {
        QTest::addColumn<QByteArray>("address");
        QTest::addColumn<bool>("starts");

        // Here no address that could listen outside this computer, guard or not
        QTest::newRow("network") << QByteArray("192.0.2.1") << false;
        QTest::newRow("localIPv4") << QByteArray("127.0.0.1") << true;
        QTest::newRow("localIPv6") << QByteArray("::1") << true;
    }

    void remoteWithoutTlsRefusesToStart()
    {
        QFETCH(QByteArray, address);
        QFETCH(bool, starts);

        QTemporaryDir dir;
        const QString config = writeIni(dir, ini(freePort(), address));
        Serve serve;
        QVERIFY2(serve.start(config) == starts, serve.err.constData());
        if (starts) {
            QVERIFY2(serve.err.contains("there are no keys"),
                     serve.err.constData());
            return;
        }
        // serve.start() came back false only once the process had ended
        QCOMPARE(serve.process.state(), QProcess::NotRunning);
        serve.err += serve.process.readAllStandardError();
        QCOMPARE(serve.process.exitCode(), 2);
        QVERIFY2(serve.err.contains("TlsCertificate"), serve.err.constData());
        QVERIFY(!QDir(dir.path() + "/data").exists());
    }

    void rootRefused()
    {
        QVERIFY(::rootRefused(0));
        QVERIFY(!::rootRefused(1000));
    }

    void tlsServes()
    {
        Controller controller;
        QVERIFY(controller.start(localLimits(), certificate()));
        Client client(controller.port(), true);
        QVERIFY(client.socket.isEncrypted());
        client.send(request("GET", kOpenApi, controller.key(Role::Viewer)));
        QCOMPARE(client.read().status, 200);
        // No HTTP/2
        QCOMPARE(client.socket.sslConfiguration().nextNegotiatedProtocol(), "");

        Client clear(controller.port());
        clear.send(request("GET", kHealth));
        QCOMPARE(clear.read(2000).status, 0);
    }

    // --- Data -------------------------------------------------------------

    void keyNeverStoredOrLogged()
    {
        QTemporaryDir dir;
        const QString config = writeIni(dir, ini(freePort()));
        const Run made = runController({"key", "create", "--role", "admin",
                                        "--label", "ci", "--config", config});
        QVERIFY2(made.exitCode == 0, made.dump().constData());
        const QByteArray key = made.doc().value("key").toString().toLatin1();
        QVERIFY2(key.startsWith("ostk_") && key.size() == 48,
                 made.dump().constData());
        QVERIFY(!made.err.contains(key));

        QByteArray seen;    // what went out of it
        {
            Serve serve;
            QVERIFY2(serve.start(config), serve.err.constData());
            const quint16 port = readSettingsPort(config);
            const Reply good = get(port, kOpenApi, key);
            QCOMPARE(good.status, 200);
            const Reply bad = get(port, kOpenApi, key + "x");
            QCOMPARE(bad.status, 401);
            get(port, QByteArray(kOpenApi) + "?access_token=" + key);
            seen = good.head + good.body + bad.head + bad.body + serve.err
                + serve.process.readAllStandardError();
        }
        const Run list = runController({"key", "list", "--config", config});
        QVERIFY2(list.exitCode == 0, list.dump().constData());
        QCOMPARE(list.doc().value("keys").toArray().size(), 1);
        seen += list.out + list.err;

        const QByteArray hash =
            QCryptographicHash::hash(key, QCryptographicHash::Sha256);
        QVERIFY(!seen.contains(key));
        QVERIFY(!seen.contains(hash.toHex()));
        QDirIterator files(dir.path(), QDir::Files | QDir::Hidden,
                           QDirIterator::Subdirectories);
        int logs = 0;
        while (files.hasNext()) {
            const QString path = files.next();
            const QByteArray data = readFile(path);
            QVERIFY2(!data.contains(key), qPrintable(path));
            if (path.endsWith(".jsonl")) {
                ++logs;
                QVERIFY2(!data.contains(hash.toHex())
                             && !data.contains(hash.toBase64()),
                         qPrintable(path));
            }
        }
        QCOMPARE(logs, 2);
    }

    void wrongKeysDoNotFillTheLog()
    {
        Controller controller;
        QVERIFY(controller.start());
        Client client(controller.port());
        for (int i = 0; i < 500; ++i) {
            client.send(request("GET", kOpenApi, "wrong"));
            QCOMPARE(client.read().status, 401);
        }
        const QString folder = controller.folder() + "/audit";
        QCOMPARE(auditEvents(folder, "auth_failed").size(), 60);
        controller.now += 61000;
        // The count is written by the Controller itself, each second
        QVERIFY(QTest::qWaitFor([&folder] {
            return auditEvents(folder, "auth_failed").size() == 61;
        }, 3000));
        const QJsonObject last = auditEvents(folder, "auth_failed").last();
        QCOMPARE(last.value("skipped").toInt(), 440);
        QVERIFY(!last.contains("client"));

        // Stopped before the minute ends: what was left out is told anyway
        for (int i = 0; i < 70; ++i) {
            client.send(request("GET", kOpenApi, "wrong"));
            QCOMPARE(client.read().status, 401);
        }
        controller.api.reset();
        const QList<QJsonObject> entries = auditEntries(folder);
        QCOMPARE(entries.first().value("event").toString(), "opened");
        QVERIFY(!entries.first().value("version").toString().isEmpty());
        QCOMPARE(entries.last().value("event").toString(), "closed");
        QCOMPARE(entries.at(entries.size() - 2).value("skipped").toInt(), 10);
        QCOMPARE(auditEvents(folder, "opened").size(), 1);
        QCOMPARE(auditEvents(folder, "closed").size(), 1);
        QVERIFY(AuditLog::verify(folder).ok);
    }

    void newerSchemaNotOpened()
    {
        QTemporaryDir dir;
        const QString config = writeIni(dir, ini(freePort()));
        QCOMPARE(runController({"key", "list", "--config", config}).exitCode,
                 0);
        {
            Store store;
            QString error;
            QVERIFY2(store.open(dir.path() + "/data", &error),
                     qPrintable(error));
            QSqlQuery query(store.database());
            QVERIFY(query.exec("UPDATE meta SET value = '2' "
                               "WHERE name = 'schema_version'"));
        }
        Store store;
        QString error;
        QVERIFY(!store.open(dir.path() + "/data", &error));
        QVERIFY2(error.contains("newer"), qPrintable(error));
        const Run run = runController({"key", "list", "--config", config});
        QVERIFY2(run.exitCode == 2, run.dump().constData());
        QCOMPARE(run.doc().value("ok").toBool(), false);
    }

    // A folder that was there already
    void openFolderRefused()
    {
        QTemporaryDir dir;
        const QString folder = dir.path() + "/data";
        QVERIFY(QDir().mkdir(folder));
        Store store;
        QString error, warning;
#ifdef Q_OS_WIN
        // What it may let others do cannot be told: it goes on and says so
        QVERIFY2(store.open(folder, &error, &warning), qPrintable(error));
        QVERIFY2(warning.contains("did not make"), qPrintable(warning));
        Store again;
        QString second;
        QVERIFY2(again.open(folder, &error, &second), qPrintable(error));
        QCOMPARE(second, QString());
        Store made;
        QVERIFY2(made.open(dir.path() + "/new", &error, &second),
                 qPrintable(error));
        QCOMPARE(second, QString());
#else
        QVERIFY(QFile::setPermissions(folder, QFile::ReadOwner
            | QFile::WriteOwner | QFile::ExeOwner | QFile::ReadGroup
            | QFile::ExeGroup | QFile::ReadOther | QFile::ExeOther));
        QVERIFY(!store.open(folder, &error, &warning));
        QVERIFY2(error.contains("others"), qPrintable(error));
        QVERIFY(!QFile::exists(folder + "/controller.db"));
#endif
    }

    // What cannot be written in the log is not done
    void keyCommandsLogFirst()
    {
        QTemporaryDir dir;
        const QString config = writeIni(dir, ini(freePort()));
        const QStringList create = {"key", "create", "--role", "viewer",
                                    "--label", "a", "--config", config};
        const Run first = runController(create);
        QVERIFY2(first.exitCode == 0, first.dump().constData());
        const QString id = first.doc().value("id").toString();
        const QString logs = dir.path() + "/data/audit-keys";
        QCOMPARE(auditEvents(logs, "key_create").size(), 1);
        QVERIFY(AuditLog::verify(logs).ok);

        // A log whose end cannot be understood is not opened
        const QByteArray good = readFile(logs + "/audit-000001.jsonl");
        QVERIFY(writeFile(logs + "/audit-000001.jsonl", good + "nonsense\n"));
        const Run second = runController(create);
        QVERIFY2(second.exitCode == 2, second.dump().constData());
        QVERIFY(!second.doc().contains("key"));
        const Run revoke =
            runController({"key", "revoke", id, "--config", config});
        QVERIFY2(revoke.exitCode == 2, revoke.dump().constData());
        const QJsonArray keys =
            runController({"key", "list", "--config", config})
                .doc().value("keys").toArray();
        QCOMPARE(keys.size(), 1);
        QVERIFY(keys.at(0).toObject().value("revoked").isNull());

        // And with a log that opens and then does not take the entry
        {
            Store store;
            QString error;
            QVERIFY2(store.open(dir.path() + "/data", &error),
                     qPrintable(error));
            AuditLog closed;    // never opened: nothing can be written in it
            ApiKey made;
            QVERIFY(!createKey(store, closed, Role::Viewer, "b", 1, &made,
                               &error));
            QVERIFY(!revokeKey(store, closed, id, &error));
            const auto left = listKeys(store, &error);
            QVERIFY(left);
            QCOMPARE(left->size(), 1);
            QCOMPARE(left->first().revoked, 0);
        }

        QVERIFY(writeFile(logs + "/audit-000001.jsonl", good));
        const Run again =
            runController({"key", "revoke", id, "--config", config});
        QVERIFY2(again.exitCode == 0, again.dump().constData());
        QCOMPARE(auditEvents(logs, "key_revoke").size(), 1);
    }

    void keyCommandLine_data()
    {
        QTest::addColumn<QStringList>("args");
        QTest::addColumn<int>("exit");

        const QStringList create = {"key", "create", "--role", "viewer",
                                    "--label", "a"};
        QTest::newRow("noRole") << QStringList{"key", "create", "--label", "a"}
                                << 1;
        QTest::newRow("badRole") << QStringList{"key", "create", "--role",
                                        "root", "--label", "a"} << 1;
        QTest::newRow("noLabel") << QStringList{"key", "create", "--role",
                                                "viewer"} << 1;
        QTest::newRow("longLabel") << QStringList{"key", "create", "--role",
                "viewer", "--label", QString(65, 'a')} << 2;
        QTest::newRow("noDays") << create + QStringList{"--days", "0"} << 1;
        QTest::newRow("manyDays") << create + QStringList{"--days", "3651"}
                                  << 1;
        QTest::newRow("mostDays") << create + QStringList{"--days", "3650"}
                                  << 0;
        QTest::newRow("unknownId") << QStringList{"key", "revoke",
                                                  "ostk_secret"} << 2;
        QTest::newRow("noId") << QStringList{"key", "revoke"} << 1;
        QTest::newRow("unknown") << QStringList{"key", "show"} << 1;
        QTest::newRow("roleToList") << QStringList{"key", "list", "--role",
                                                   "admin"} << 1;
    }

    void keyCommandLine()
    {
        QFETCH(QStringList, args);
        QFETCH(int, exit);

        QTemporaryDir dir;
        const QString config = writeIni(dir, ini(freePort()));
        const Run run = runController(args + QStringList{"--config", config});
        QVERIFY2(run.exitCode == exit, run.dump().constData());
        QCOMPARE(run.doc().value("ok").toBool(), exit == 0);
        QVERIFY2(!run.out.contains("ostk_secret"), run.out.constData());
        if (exit == 0) {
            const QJsonObject doc = run.doc();
            QCOMPARE(doc.value("command").toString(), "key create");
            QCOMPARE(doc.value("expires").toInteger()
                         - doc.value("created").toInteger(),
                     qint64(3650) * 86400);
        }
    }

    void helpAndVersion()
    {
        const Run help = runController({"--help"});
        QVERIFY2(help.exitCode == 0 && help.out.contains("key create"),
                 help.dump().constData());
        const Run version = runController({"--version"});
        QVERIFY2(version.exitCode == 0
                     && version.out.startsWith("ostinato-controller 1.3.0"),
                 version.dump().constData());
        const Run absent = runController({"serve", "--config",
                                          "there-is-no-such.ini"});
        QVERIFY2(absent.exitCode == 2, absent.dump().constData());
    }

    void keyWorksWhileServing()
    {
        QTemporaryDir dir;
        const QString config = writeIni(dir, ini(freePort()));
        Serve serve;
        QVERIFY2(serve.start(config), serve.err.constData());
        const Run made = runController({"key", "create", "--role", "viewer",
                                        "--label", "a", "--config", config});
        QVERIFY2(made.exitCode == 0, made.dump().constData());
        const QByteArray key = made.doc().value("key").toString().toLatin1();
        const quint16 port = readSettingsPort(config);
        QCOMPARE(get(port, kOpenApi, key).status, 200);
        const Run revoke = runController({"key", "revoke",
            made.doc().value("id").toString(), "--config", config});
        QVERIFY2(revoke.exitCode == 0, revoke.dump().constData());
        QCOMPARE(get(port, kOpenApi, key).status, 401);
#ifndef Q_OS_WIN
        serve.process.terminate();
        QVERIFY(serve.process.waitForFinished(10000));
        QCOMPARE(serve.process.exitCode(), 0);
        QCOMPARE(auditEvents(dir.path() + "/data/audit", "closed").size(), 1);
#endif
    }

    // Read from the file system: the folder, the database and the logs are for
    // their user only
    void databaseFileIsPrivate()
    {
        // Beside the test, not in the profile: there others inherit access
        QTemporaryDir dir(QCoreApplication::applicationDirPath()
                          + "/private-XXXXXX");
        QVERIFY(dir.isValid());
        const QString config = writeIni(dir, ini(freePort()));
        const QString data = dir.path() + "/data";
        const Run made = runController({"key", "create", "--role", "admin",
                                        "--label", "a", "--config", config});
        QVERIFY2(made.exitCode == 0, made.dump().constData());
        {
            Serve serve;
            QVERIFY2(serve.start(config), serve.err.constData());
        }

        QStringList paths = {data};
        QDirIterator all(data, QDir::AllEntries | QDir::Hidden
                                   | QDir::NoDotAndDotDot,
                         QDirIterator::Subdirectories);
        while (all.hasNext())
            paths += all.next();
        for (const char *name : {"/controller.db", "/audit",
                 "/audit/audit-000001.jsonl", "/audit-keys",
                 "/audit-keys/audit-000001.jsonl"})
            QVERIFY2(paths.contains(data + name), name);

#ifdef Q_OS_WIN
        // The check is not blind: what is made as usual there is for others
        const QStringList usual = accessNames(config);
        QVERIFY2(openToOthers(usual), qPrintable(usual.join(' ')));
        for (const QString &path : std::as_const(paths)) {
            const QStringList names = accessNames(path);
            QVERIFY2(!openToOthers(names),
                     qPrintable(path + ": " + names.join(' ')));
        }
#else
        for (const QString &path : std::as_const(paths)) {
            const QFileInfo info(path);
            const auto others = QFile::ReadGroup | QFile::WriteGroup
                | QFile::ExeGroup | QFile::ReadOther | QFile::WriteOther
                | QFile::ExeOther;
            QVERIFY2(!(info.permissions() & others), qPrintable(path));
            QCOMPARE(info.permissions().testFlag(QFile::ExeOwner),
                     info.isDir());
        }
#endif
    }

private:
    static QSslConfiguration certificate()
    {
        QSslConfiguration configuration;
        QString problem;
        if (!loadRpcTlsCertificate(kCertificate, &configuration, &problem))
            qWarning("%s", qPrintable(problem));
        return configuration;
    }
    static quint16 readSettingsPort(const QString &config)
    {
        return quint16(QSettings(config, QSettings::IniFormat)
                           .value("Server/Port").toUInt());
    }
    static constexpr qint64 kDripMs = 4000;  // how long the drip goes on
};

QTEST_GUILESS_MAIN(TestController)
#include "tst_controller.moc"
