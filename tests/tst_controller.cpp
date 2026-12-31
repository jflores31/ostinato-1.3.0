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

#include "agentregistry.h"
#include "apikeys.h"
#include "httpapi.h"
#include "jobmanager.h"
#include "leasemanager.h"
#include "settings.h"
#include "store.h"

#include "auditlog.h"
#include "fakedrone.h"
#include "protocolmanager.h"
#include "rpctls.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkRequest>
#include <QProcess>
#include <QRegularExpression>
#include <QSemaphore>
#include <QSettings>
#include <QSqlQuery>
#include <QSslSocket>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>
#include <QWebSocket>

#include <memory>
#include <stdexcept>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <aclapi.h>
#include <sddl.h>
#endif

using namespace std::chrono_literals;

extern ProtocolManager *OstProtocolManager;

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
QList<Route> testRoutes(AgentRegistry &agents, JobManager &jobs,
                        LeaseManager &leases)
{
    const auto echo = [](const ApiRequest &request) {
        ++echoes;
        return ApiReply{200, {
            {"ids", QJsonArray::fromStringList(request.ids)},
            {"bytes", request.body.size()},
            {"role", request.key.id.isEmpty() ? QString()
                                              : roleName(request.key.role)}}};
    };
    QList<Route> routes = apiRoutes(agents, jobs, leases);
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
                    })
           << Route("GET", "/api/v1/test/sized/{id}", Access::Public, 0,
                    [](const ApiRequest &request) {
                        return ApiReply{200, {{"data", QString(
                            request.ids.at(0).toInt(), 'a')}}};
                    });
    return routes;
}

struct HttpReply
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
            (void)QTest::qWaitFor([this] { return socket.isEncrypted(); },
                                  5000);
        } else {
            // Not in the event loop, which a check of a Controller in this
            // thread can hold for longer than any wait: a flush() before the
            // connection is made aborts it
            socket.connectToHost(address, port);
            (void)socket.waitForConnected(5000);
            QCoreApplication::processEvents();  // it takes the connection
        }
    }

    void send(const QByteArray &data)
    {
        socket.write(data);
        socket.flush();
    }

    // The next answer; status 0 if none comes
    HttpReply read(int ms = 5000)
    {
        HttpReply reply;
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

HttpReply get(quint16 port, const QByteArray &path, const QByteArray &key = {})
{
    Client client(port);
    client.send(request("GET", path, key));
    return client.read();
}

Limits localLimits()
{
    return limitsFor(QHostAddress::LocalHost);
}

// For the tests that keep the thread of the Controller busy with checks: in
// Debug, on a loaded computer, one takes longer than a connection may wait
Limits slowCheckLimits()
{
    Limits limits = localLimits();
    limits.checkCredit = 0ms;   // one check spends more than there is
    limits.idle = 10min;
    limits.request = 10min;
    return limits;
}

// Those of a Controller that listens to other computers
Limits remoteLimits()
{
    return limitsFor(QHostAddress("192.0.2.1"));
}

// Beats soon after one another, and time enough for a slow computer
AgentTimes quickTimes()
{
    AgentTimes times;
    times.beatMs = 100;
    times.connectMs = 10000;
    times.callMs = 10000;
    return times;
}

// A Controller in this process, on 127.0.0.1
struct Controller
{
    QTemporaryDir dir;
    Store store;
    std::unique_ptr<AuditLog> log;
    AuditLog keysLog;
    std::unique_ptr<AgentRegistry> agents;
    std::unique_ptr<LeaseManager> leases;
    std::unique_ptr<JobManager> jobs;
    LeaseCaps leaseCaps;
    JobLimits jobLimits;
    JobCaps jobCaps;
    std::unique_ptr<HttpApi> api;
    qint64 now = 0;     // of the log, in milliseconds
    AgentTimes times = quickTimes();
    bool realRoutes = false;    // without those of the test

    QString folder() const { return dir.path() + "/data"; }

    bool start(const Limits &limits = localLimits(),
               const std::optional<QSslConfiguration> &tls = std::nullopt)
    {
        QString error;
        if (!store.open(folder(), &error))
            return fail(error);
        log = std::make_unique<AuditLog>(1024 * 1024, 0,
                                         [this] { return now; });
        if (!log->open(folder() + "/audit", &error)
                || !keysLog.open(folder() + "/audit-keys", &error))
            return fail(error);
        return serve(limits, tls);
    }
    // The agents and the API, on the store and the log that are there
    bool serve(const Limits &limits = localLimits(),
               const std::optional<QSslConfiguration> &tls = std::nullopt)
    {
        QString error;
        agents = std::make_unique<AgentRegistry>(store, *log, times);
        if (!agents->load(&error))
            return fail(error);
        leases = std::make_unique<LeaseManager>(*log, *agents, leaseCaps);
        jobs = std::make_unique<JobManager>(store, *log, *agents, *leases,
                                            jobLimits, jobCaps);
        if (!jobs->load(&error))
            return fail(error);
        api = std::make_unique<HttpApi>(
            realRoutes ? apiRoutes(*agents, *jobs, *leases)
                       : testRoutes(*agents, *jobs, *leases),
            store, *log, limits);
        if (!api->listen(QHostAddress::LocalHost, 0, tls, &error))
            return fail(error);
        return true;
    }
    void stop()
    {
        api.reset();
        jobs.reset();
        leases.reset();
        agents.reset();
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

// --- Agents ---------------------------------------------------------------

const char kAgents[] = "/api/v1/agents";
const char kToken[] = "drone-token-0123456789-abcdef";
const char kOtherToken[] = "other-token-0123456789-abcdef";
// Of no drone: any pin of the right form
const QString kPin = QStringLiteral("AB:").repeated(32).chopped(1);

QByteArray json(const QJsonObject &object)
{
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

QJsonObject objectOf(const HttpReply &reply)
{
    return QJsonDocument::fromJson(reply.body).object();
}

HttpReply send(const Controller &controller, const QByteArray &method,
               const QByteArray &path, const QByteArray &key,
               const QByteArray &body = {})
{
    Client client(controller.port());
    client.send(request(method, path, key, body));
    return client.read(60000);  // a large scenario takes long under ASan
}

QByteArray addBody(const QString &address, const QByteArray &token = {},
                   const QString &pin = {})
{
    QJsonObject body{{"address", address}};
    if (!token.isEmpty())
        body["token"] = QString::fromUtf8(token);
    if (!pin.isEmpty())
        body["tls_pin"] = pin;
    return json(body);
}

// Adds an agent without the API; its id
QString add(Controller &controller, const QString &address,
            const QByteArray &token = {}, const QString &pin = {})
{
    const ApiReply reply =
        controller.agents->add(addBody(address, token, pin), "test");
    if (reply.status != 201)
        qWarning("not added: %s", json(reply.body).constData());
    return reply.body.value("id").toString();
}

QJsonArray agentList(const Controller &controller)
{
    return controller.agents->list().body.value("agents").toArray();
}

QJsonObject agentAt(const Controller &controller, int at = 0)
{
    return agentList(controller).at(at).toObject();
}

QString stateOf(const Controller &controller, int at = 0)
{
    return agentAt(controller, at).value("state").toString();
}

QString errorOf(const Controller &controller, int at = 0)
{
    return agentAt(controller, at).value("error").toObject().value("code")
        .toString();
}

QJsonObject portsOf(const Controller &controller, const QString &id)
{
    return controller.agents->ports(id).body;
}

qsizetype portCount(const Controller &controller, const QString &id)
{
    return portsOf(controller, id).value("ports").toArray().size();
}

QString warningsOf(const QJsonObject &answer)
{
    QStringList list;
    const QJsonArray warnings = answer.value("warnings").toArray();
    for (const QJsonValue &warning : warnings)
        list << warning.toString();
    return list.join('\n');
}

// Some file of the folder has the text
bool keptIn(const QString &folder, const QByteArray &text)
{
    QDirIterator files(folder, QDir::Files | QDir::Hidden,
                       QDirIterator::Subdirectories);
    while (files.hasNext())
        if (readFile(files.next()).contains(text))
            return true;
    return false;
}

// --- Jobs ------------------------------------------------------------------

const char kJobs[] = "/api/v1/jobs";
const char kValidate[] = "/api/v1/scenarios/validate";

// A port that sends one Ethernet stream; 'more' goes beside "stream", 'layers'
// after the MAC, 'port' beside "streams"
QString sending(const QString &agent, const QString &number,
                const QString &more = {}, const QString &layers = {},
                const QString &port = {})
{
    return QStringLiteral(
        R"({"agent":"%1","port":"%2","streams":[{)"
        R"("stream":{"stream_id":{"id":1},)"
        R"("core":{"is_enabled":true,"frame_len":64},)"
        R"("protocol":[{"protocol_id":{"id":100},"[OstProto.mac]":{}}%4]}%3}])"
        R"(%5})")
        .arg(agent, number, more, layers, port);
}

QByteArray scenarioOf(const QStringList &ports)
{
    return QStringLiteral(
        R"({"format":"ostinato-scenario","version":1,"ports":[%1]})")
        .arg(ports.join(',')).toUtf8();
}

// Adds the agent of 'drone' and waits for the copy of its ports; its id
QString addDrone(Controller &controller, const FakeDrone &drone,
                 const QByteArray &token = {})
{
    const QString id = add(controller, drone.address(), token);
    (void)QTest::qWaitFor(
        [&] { return portCount(controller, id) > 0; }, 30000);
    return id;
}

QString codeOf(const HttpReply &reply) { return reply.code(); }

// Almost 1 MiB of streams, by default of an agent that is not there: it takes
// long to check
QByteArray largeScenario(const QString &agent = QStringLiteral("none"))
{
    QByteArray streams;
    for (int i = 1; streams.size() < 1000 * 1000; ++i)
        streams += QByteArray(i > 1 ? "," : "")
            + R"({"stream":{"stream_id":{"id":)" + QByteArray::number(i)
            + R"(},"core":{"is_enabled":true,"frame_len":64},)"
              R"("protocol":[{"protocol_id":{"id":100},"[OstProto.mac]":{}}]}})";
    return R"({"format":"ostinato-scenario","version":1,"ports":[)"
           R"({"agent":")" + agent.toUtf8() + R"(","port":"1","streams":[)"
        + streams + "]}]}";
}

QJsonArray issuesOf(const HttpReply &reply)
{
    return objectOf(reply).value("error").toObject().value("issues").toArray();
}

QString jobState(const Controller &controller, const QString &id)
{
    return controller.jobs->show(id).body.value("state").toString();
}

// --- Live events ----------------------------------------------------------

const QByteArray kUpgrade =
    "Connection: Upgrade\r\nUpgrade: websocket\r\n"
    "Sec-WebSocket-Version: 13\r\n"
    "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n";

QByteArray eventsOf(const QString &job)
{
    return QByteArray(kJobs) + '/' + job.toLatin1() + "/events";
}

QByteArray firstLine(const HttpReply &reply)
{
    return reply.head.split('\r').value(0);
}

// A draft of a job of one port of 'drone', which is added; its id
QString draftOf(Controller &controller, const FakeDrone &drone,
                const QByteArray &key)
{
    addDrone(controller, drone);
    const HttpReply made = send(controller, "POST", kJobs, key,
        scenarioOf({sending(drone.address(), "1")}));
    if (made.status != 201)
        qWarning("not made: %s", made.body.constData());
    return objectOf(made).value("id").toString();
}

// Who watches a job, with the client of Qt
struct Listener
{
    Listener(const Controller &controller, const QString &job,
             const QByteArray &key, bool tls = false)
    {
        QObject::connect(&socket, &QWebSocket::textMessageReceived, &socket,
                         [this](const QString &text) {
            messages += QJsonDocument::fromJson(text.toUtf8()).object();
        });
        QNetworkRequest ask(QUrl((tls ? "wss" : "ws")
            + QStringLiteral("://127.0.0.1:%1").arg(controller.port())
            + QString::fromLatin1(eventsOf(job))));
        ask.setRawHeader("Authorization", "Bearer " + key);
        if (tls) {
            QSslConfiguration any = QSslConfiguration::defaultConfiguration();
            any.setPeerVerifyMode(QSslSocket::VerifyNone);
            socket.setSslConfiguration(any);
        }
        socket.open(ask);
    }

    bool connected() const
    {
        return socket.state() == QAbstractSocket::ConnectedState;
    }
    QStringList states() const
    {
        QStringList states;
        for (const QJsonObject &message : messages)
            if (message.value("type").toString() == "state")
                states += message.value("data").toObject().value("state")
                              .toString();
        return states;
    }

    QList<QJsonObject> messages;
    QWebSocket socket;      // goes first: it writes in the list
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

// The types of the entries of its access list
QList<int> accessTypes(const QString &path)
{
    PACL dacl = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    QList<int> types;
    if (GetNamedSecurityInfoW(
            reinterpret_cast<const wchar_t *>(
                QDir::toNativeSeparators(path).utf16()),
            SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr,
            &dacl, nullptr, &descriptor) != ERROR_SUCCESS)
        return types;
    for (DWORD i = 0; dacl && i < dacl->AceCount; ++i) {
        void *ace = nullptr;
        if (GetAce(dacl, i, &ace))
            types += static_cast<ACE_HEADER *>(ace)->AceType;
    }
    LocalFree(descriptor);
    return types;
}

// Everyone, Users, Authenticated Users
bool openToOthers(const QStringList &names)
{
    for (const char *sid : {"*", "?", "S-1-1-0", "S-1-5-32-545", "S-1-5-11"})
        if (names.contains(QLatin1String(sid)))
            return true;
    return false;
}

// Gives a file or folder of the test a list of its own: its owner, who has to
// be able to delete it, and 'entry' (SDDL). "D:NO_ACCESS_CONTROL": no list
bool setAccess(const QString &path, const QString &entry)
{
    QString native = QDir::toNativeSeparators(path);
    auto *name = reinterpret_cast<wchar_t *>(native.data());
    QString sddl = entry;
    if (!entry.startsWith("D:")) {
        PSID owner = nullptr;
        PSECURITY_DESCRIPTOR descriptor = nullptr;
        if (GetNamedSecurityInfoW(name, SE_FILE_OBJECT,
                OWNER_SECURITY_INFORMATION, &owner, nullptr, nullptr, nullptr,
                &descriptor) != ERROR_SUCCESS)
            return false;
        LPWSTR sid = nullptr;
        const bool told = ConvertSidToStringSidW(owner, &sid);
        if (told) {
            sddl = "D:P(A;OICI;FA;;;" + QString::fromWCharArray(sid) + ")"
                + entry;
            LocalFree(sid);
        }
        LocalFree(descriptor);
        if (!told)
            return false;
    }
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            reinterpret_cast<const wchar_t *>(sddl.utf16()), SDDL_REVISION_1,
            &descriptor, nullptr))
        return false;
    BOOL present = FALSE, defaulted = FALSE;
    PACL dacl = nullptr;
    const bool set =
        GetSecurityDescriptorDacl(descriptor, &present, &dacl, &defaulted)
        && SetNamedSecurityInfoW(name, SE_FILE_OBJECT,
               DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
               nullptr, nullptr, dacl, nullptr) == ERROR_SUCCESS;
    LocalFree(descriptor);
    return set;
}
#endif

} // namespace

class TestController : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        // Links the protocols: a scenario names them
        OstProtocolManager = new ProtocolManager();
    }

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
        const HttpReply reply = client.read();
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
            const HttpReply reply = get(controller.port(), kOpenApi, key);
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
        const QList<Route> routes =
            apiRoutes(*controller.agents, *controller.jobs,
                      *controller.leases);
        QVERIFY(routes.size() >= 2);
        for (const Route &route : routes) {
            const bool health = route.pattern == kHealth;
            QVERIFY2((route.access == Access::Public) == health,
                     qPrintable(route.pattern));
            static const QRegularExpression id("\\{[^}]*\\}");
            Client client(controller.port());
            client.send(request(route.method,
                                QString(route.pattern).replace(id, "x")
                                    .toUtf8()));
            QCOMPARE(client.read().status, health ? 200 : 401);
        }
        const HttpReply reply = get(controller.port(), kHealth);
        QCOMPARE(reply.body, R"({"ok":true})");
    }

    void routesMatchOpenApi()
    {
        Controller controller;
        QVERIFY(controller.start());
        const HttpReply reply = get(controller.port(), kOpenApi,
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
        for (const Route &route :
             apiRoutes(*controller.agents, *controller.jobs,
                      *controller.leases))
            served +=QString::fromLatin1(route.method) + ' ' + route.pattern;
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
        HttpReply reply;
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

    // Only a route that is a WebSocket is asked for one: elsewhere nothing
    // runs, and no key is looked at
    void upgradeElsewhereRunsNothing()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        Controller controller;
        QVERIFY(controller.start());
        const QByteArray worker = controller.key(Role::Operator);
        const QString id = draftOf(controller, drone, worker);
        QVERIFY(!id.isEmpty());

        const QList<QByteArray> asked = {
            request("GET", kOpenApi, {}, {}, kUpgrade),
            request("GET", kOpenApi, worker, {}, kUpgrade),
            request("GET", "/api/v1/nothing", {}, {}, kUpgrade),
            request("GET", QByteArray(kJobs) + '/' + id.toLatin1(), worker, {},
                    kUpgrade),
            request("POST", QByteArray(kJobs) + '/' + id.toLatin1() + "/start",
                    worker, {}, kUpgrade),
            request("POST", eventsOf(id), worker, {}, kUpgrade),
        };
        for (const QByteArray &ask : asked) {
            Client client(controller.port());
            client.send(ask);
            QCOMPARE(firstLine(client.read()), "HTTP/1.1 400 bad_request");
            QVERIFY(client.closedWithin(2000));
        }
        QCOMPARE(jobState(controller, id), "draft");
        const QString log = controller.folder() + "/audit";
        QVERIFY(auditEvents(log, "job_started").isEmpty());
        QVERIFY(auditEvents(log, "auth_failed").isEmpty());
    }

    void noKeyNoUpgrade_data()
    {
        QTest::addColumn<QByteArray>("kind");
        QTest::addColumn<QString>("reason");
        QTest::addColumn<bool>("tls");
        for (const bool tls : {false, true}) {
            const auto row = [tls](const QByteArray &kind, const char *reason) {
                QTest::newRow((kind + (tls ? " tls" : "")).constData())
                    << kind << QString(reason) << tls;
            };
            row("none", "missing");
            row("unknown", "unknown");
            row("expired", "expired");
            row("revoked", "revoked");
            row("inTheUrl", "missing");
        }
    }

    void noKeyNoUpgrade()
    {
        QFETCH(QByteArray, kind);
        QFETCH(QString, reason);
        QFETCH(bool, tls);
        std::optional<QSslConfiguration> configuration;
        if (tls)
            configuration = certificate();
        Controller controller;
        QVERIFY(controller.start(localLimits(), configuration));
        QString id;
        QByteArray key = controller.key(Role::Viewer, &id);
        QByteArray path = eventsOf("x");
        if (kind == "none") {
            key.clear();
        } else if (kind == "unknown") {
            key[key.size() - 1] = key.endsWith('A') ? 'B' : 'A';
        } else if (kind == "expired") {
            QVERIFY(controller.sql("UPDATE keys SET expires = 1"));
        } else if (kind == "revoked") {
            QString error;
            QVERIFY2(revokeKey(controller.store, controller.keysLog, id,
                               &error), qPrintable(error));
        } else {
            path += "?key=" + key + "&access_token=" + key;
            key.clear();
        }

        Client client(controller.port(), tls);
        client.send(request("GET", path, key, {}, kUpgrade));
        QCOMPARE(firstLine(client.read()), "HTTP/1.1 401 unauthorized");
        QVERIFY(client.closedWithin(2000));
        const auto refused =
            auditEvents(controller.folder() + "/audit", "auth_failed");
        QCOMPARE(refused.size(), 1);
        QCOMPARE(refused.first().value("reason").toString(), reason);
    }

    void unknownJobIs404()
    {
        Controller controller;
        QVERIFY(controller.start());
        const QByteArray viewer = controller.key(Role::Viewer);
        Client client(controller.port());
        client.send(request("GET", eventsOf("none"), viewer, {}, kUpgrade));
        QCOMPARE(firstLine(client.read()), "HTTP/1.1 404 not_found");
        const HttpReply plain =
            get(controller.port(), eventsOf("none"), viewer);
        QCOMPARE(plain.status, 404);
        QCOMPARE(codeOf(plain), "not_found");
    }

    void plainGetIs426()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        Controller controller;
        QVERIFY(controller.start());
        const QString id =
            draftOf(controller, drone, controller.key(Role::Operator));
        QVERIFY(!id.isEmpty());
        const HttpReply reply = get(controller.port(), eventsOf(id),
                                    controller.key(Role::Viewer));
        QCOMPARE(reply.status, 426);
        QCOMPARE(codeOf(reply), "upgrade_required");
        QCOMPARE(reply.header("Upgrade"), "websocket");
        QCOMPARE(get(controller.port(), eventsOf(id)).status, 401);
    }

    // Also those accepted before any of them is a listener
    void listenerLimitIs429()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        Controller controller;
        controller.jobCaps.events.listeners = 2;
        QVERIFY(controller.start());
        const QString id =
            draftOf(controller, drone, controller.key(Role::Operator));
        QVERIFY(!id.isEmpty());
        const QByteArray viewer = controller.key(Role::Viewer);

        std::vector<std::unique_ptr<Client>> many;
        for (int i = 0; i < 8; ++i)
            many.push_back(std::make_unique<Client>(controller.port()));
        for (const auto &client : many)     // no loop turns in between
            client->send(request("GET", eventsOf(id), viewer, {}, kUpgrade));
        int told = 0;
        for (const auto &client : many) {
            const HttpReply reply = client->read();
            if (reply.status == 429) {
                QCOMPARE(firstLine(reply),
                         "HTTP/1.1 429 too_many_listeners");
                continue;
            }
            if (reply.status == 0) {    // cut before its 101 left
                QCOMPARE(client->socket.state(),
                         QAbstractSocket::UnconnectedState);
                continue;
            }
            QCOMPARE(reply.status, 101);
            QVERIFY(waitBusy([&client] {
                client->received += client->socket.readAll();
                return !client->received.isEmpty() || client->socket.state()
                        == QAbstractSocket::UnconnectedState;
            }, 5000));
            told += !client->received.isEmpty();
        }
        QCOMPARE(told, 2);

        Client late(controller.port());
        late.send(request("GET", eventsOf(id), viewer, {}, kUpgrade));
        QCOMPARE(firstLine(late.read()), "HTTP/1.1 429 too_many_listeners");
        const HttpReply plain = get(controller.port(), eventsOf(id), viewer);
        QCOMPARE(plain.status, 429);
        QCOMPARE(codeOf(plain), "too_many_listeners");
    }

    void listenerIsHeardAfterALot_data()
    {
        QTest::addColumn<bool>("tls");
        QTest::newRow("clear") << false;
        QTest::newRow("tls") << true;
    }

    // More than the room to read of a listener, at once: what does not fit is
    // read later, with TLS too
    void listenerIsHeardAfterALot()
    {
        QFETCH(bool, tls);
        FakeDrone drone;
        QVERIFY(drone.start());
        std::optional<QSslConfiguration> configuration;
        if (tls)
            configuration = certificate();
        Controller controller;
        QVERIFY(controller.start(localLimits(), configuration));
        addDrone(controller, drone);
        Client maker(controller.port(), tls);
        maker.send(request("POST", kJobs, controller.key(Role::Operator),
                           scenarioOf({sending(drone.address(), "1")})));
        const QString id = objectOf(maker.read()).value("id").toString();
        QVERIFY(!id.isEmpty());

        Client client(controller.port(), tls);
        client.send(request("GET", eventsOf(id), controller.key(Role::Viewer),
                            {}, kUpgrade));
        QCOMPARE(client.read().status, 101);
        // Masked with zeros: 100 texts of 1000 bytes and a ping
        client.send((QByteArray("\x81\xfe\x03\xe8\0\0\0\0", 8)
                     + QByteArray(1000, 'x')).repeated(100)
                    + QByteArray("\x89\x84\0\0\0\0last", 10));
        QVERIFY(waitBusy([&client] {
            client.received += client.socket.readAll();
            return client.received.contains(QByteArray("\x8a\x04last", 6));
        }, 5000));
    }

    // The times of a request are not those of who listens
    void listenerOutlivesTheDeadlines()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        Limits limits = localLimits();
        limits.idle = 1s;
        limits.request = 1s;
        Controller controller;
        QVERIFY(controller.start(limits));
        const QByteArray worker = controller.key(Role::Operator);
        const QString id = draftOf(controller, drone, worker);
        QVERIFY(!id.isEmpty());

        Listener listener(controller, id, controller.key(Role::Viewer));
        QTRY_COMPARE(listener.states(), QStringList{"draft"});
        QTest::qWait(2500);
        QVERIFY(listener.connected());
        QCOMPARE(send(controller, "POST", QByteArray(kJobs) + '/'
                          + id.toLatin1() + "/start", worker).status, 202);
        QTRY_VERIFY_WITH_TIMEOUT(listener.states().contains("completed"),
                                 30000);
    }

    void badHandshakeLeavesNothing_data()
    {
        QTest::addColumn<QByteArray>("headers");
        QTest::newRow("no key")
            << QByteArray("Connection: Upgrade\r\nUpgrade: websocket\r\n"
                          "Sec-WebSocket-Version: 13\r\n");
        QTest::newRow("other version")
            << QByteArray(kUpgrade).replace("Version: 13", "Version: 6");
    }

    void badHandshakeLeavesNothing()
    {
        QFETCH(QByteArray, headers);
        FakeDrone drone;
        QVERIFY(drone.start());
        Limits limits = localLimits();
        limits.connections = 1;
        Controller controller;
        controller.jobCaps.events.listeners = 1;
        QVERIFY(controller.start(limits));
        const QString id =
            draftOf(controller, drone, controller.key(Role::Operator));
        QVERIFY(!id.isEmpty());
        const QByteArray viewer = controller.key(Role::Viewer);
        QTRY_COMPARE(controller.openSockets(), 0);

        for (int i = 0; i < 3; ++i) {
            Client client(controller.port());
            client.send(request("GET", eventsOf(id), viewer, {}, headers));
            QVERIFY(client.closedWithin(2000));
            QTRY_COMPARE(controller.openSockets(), 0);
        }
        // Neither the one place of a connection nor that of a listener is taken
        Listener listener(controller, id, viewer);
        QTRY_COMPARE(listener.states(), QStringList{"draft"});
    }

    void listenersTakePlaces()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        Limits limits = localLimits();
        limits.connections = 2;
        Controller controller;
        QVERIFY(controller.start(limits));
        const QString id =
            draftOf(controller, drone, controller.key(Role::Operator));
        QVERIFY(!id.isEmpty());
        const QByteArray viewer = controller.key(Role::Viewer);
        QTRY_COMPARE(controller.openSockets(), 0);

        Listener first(controller, id, viewer);
        Listener second(controller, id, viewer);
        QTRY_COMPARE(first.states().size(), 1);
        QTRY_COMPARE(second.states().size(), 1);
        // Said at once, before anything is asked
        QCOMPARE(Client(controller.port()).read().status, 429);
        first.socket.close();
        QTRY_COMPARE(get(controller.port(), kHealth).status, 200);
        QVERIFY(second.connected());
    }

    // Who watches keeps a place for hours: half of those of an address are for
    // the others that come from it, or nobody there could send a stop
    void listenersLeavePlacesInTheirAddress()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        Limits limits = localLimits();
        limits.connectionsPerAddress = 4;
        Controller controller;
        QVERIFY(controller.start(limits));
        const QByteArray worker = controller.key(Role::Operator);
        const QString id = draftOf(controller, drone, worker);
        QVERIFY(!id.isEmpty());
        const QByteArray viewer = controller.key(Role::Viewer);
        QTRY_COMPARE(controller.openSockets(), 0);

        // Three at once: also those let in that do not listen yet count
        std::vector<std::unique_ptr<Client>> many;
        for (int i = 0; i < 3; ++i)
            many.push_back(std::make_unique<Client>(controller.port()));
        for (const auto &client : many)     // no loop turns in between
            client->send(request("GET", eventsOf(id), viewer, {}, kUpgrade));
        QStringList lines;
        for (const auto &client : many)
            lines += QString::fromLatin1(firstLine(client->read()));
        lines.sort();
        QCOMPARE(lines, (QStringList{
            "HTTP/1.1 101 Switching Protocols",
            "HTTP/1.1 101 Switching Protocols",
            "HTTP/1.1 429 too_many_listeners"}));
        QCOMPARE(send(controller, "POST", QByteArray(kJobs) + '/'
                          + id.toLatin1() + "/stop", worker).status, 202);

        // Who goes leaves its place
        many.clear();
        const auto watch = [&] {
            Client client(controller.port());
            client.send(request("GET", eventsOf(id), viewer, {}, kUpgrade));
            return client.read().status;
        };
        QTRY_COMPARE(watch(), 101);
    }

    // Neither one that floods it with pings and reads, nor one that does not
    void stopIsFastWithNoisyListeners()
    {
        FakeDrone drone;
        drone.txPolls = -1;     // it sends until it is stopped
        QVERIFY(drone.start());
        Controller controller;
        QVERIFY(controller.start());
        const QByteArray worker = controller.key(Role::Operator);
        const QString id = draftOf(controller, drone, worker);
        QVERIFY(!id.isEmpty());
        const QByteArray job = QByteArray(kJobs) + '/' + id.toLatin1();
        QCOMPARE(send(controller, "POST", job + "/start", worker).status, 202);
        QTRY_COMPARE_WITH_TIMEOUT(jobState(controller, id), "running", 30000);

        const QByteArray viewer = controller.key(Role::Viewer);
        Client reads(controller.port()), deaf(controller.port());
        for (Client *client : {&reads, &deaf}) {
            client->send(request("GET", eventsOf(id), viewer, {}, kUpgrade));
            QCOMPARE(client->read().status, 101);
        }
        deaf.socket.setReadBufferSize(1024);
        // Masked, empty, with a mask of zeros
        const QByteArray pings =
            QByteArray("\x89\x80\0\0\0\0", 6).repeated(2000);
        qint64 answered = 0;
        const auto flood = [&] {
            for (Client *client : {&reads, &deaf})
                if (client->socket.state() == QAbstractSocket::ConnectedState
                        && client->socket.bytesToWrite() < pings.size())
                    client->send(pings);
            answered += reads.socket.readAll().size();
        };
        QElapsedTimer warm;
        warm.start();
        QVERIFY(waitBusy([&] { flood(); return warm.elapsed() > 300; }, 30000));

        Client stopper(controller.port());
        QElapsedTimer taken;
        taken.start();
        stopper.send(request("POST", job + "/stop", worker));
        QVERIFY(waitBusy([&] {
            flood();
            stopper.received += stopper.socket.readAll();
            return stopper.received.contains("\r\n\r\n");
        }, 30000));
        const qint64 ms = taken.elapsed();
        QVERIFY2(ms < 1000, QByteArray::number(ms).constData());
        QVERIFY(stopper.received.startsWith("HTTP/1.1 202 "));
        QVERIFY2(answered > 10000, QByteArray::number(answered).constData());
        QTRY_COMPARE_WITH_TIMEOUT(jobState(controller, id), "cancelled",
                                  30000);
    }

    void wholeJobOverTls()
    {
        // Qt complains in the log of whoever misuses a socket
        QTest::failOnWarning(QRegularExpression("^Q(Object|IODevice|SslSocket)"));
        FakeDrone drone;
        QVERIFY(drone.start());
        Controller controller;
        QVERIFY(controller.start(localLimits(), certificate()));
        addDrone(controller, drone);
        const QByteArray worker = controller.key(Role::Operator);
        const auto over = [&controller, &worker](const QByteArray &path,
                                                 const QByteArray &body = {}) {
            Client client(controller.port(), true);
            client.send(request("POST", path, worker, body));
            return client.read(60000);
        };
        const HttpReply made = over(kJobs,
            scenarioOf({sending(drone.address(), "1")}));
        QCOMPARE(made.status, 201);
        const QString id = objectOf(made).value("id").toString();

        Listener listener(controller, id, controller.key(Role::Viewer), true);
        QTRY_COMPARE(listener.states(), QStringList{"draft"});
        QCOMPARE(over(QByteArray(kJobs) + '/' + id.toLatin1() + "/start")
                     .status, 202);
        QTRY_COMPARE_WITH_TIMEOUT(listener.socket.closeCode(),
                                  QWebSocketProtocol::CloseCodeNormal, 30000);
        QTRY_VERIFY(!listener.connected());
        QCOMPARE(listener.socket.closeReason(), "ended");
        QCOMPARE(listener.states().last(), "completed");
    }

    void revokedKeyCutsTheListener()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        Controller controller;
        controller.jobCaps.events.tickMs = 100;
        QVERIFY(controller.start());
        const QString id =
            draftOf(controller, drone, controller.key(Role::Operator));
        QVERIFY(!id.isEmpty());
        QString viewerId;
        Listener listener(controller, id,
                          controller.key(Role::Viewer, &viewerId));
        QTRY_COMPARE(listener.states(), QStringList{"draft"});
        QString error;
        QVERIFY2(revokeKey(controller.store, controller.keysLog, viewerId,
                           &error), qPrintable(error));
        QTRY_VERIFY(!listener.connected());
        QCOMPARE(listener.socket.closeCode(),
                 QWebSocketProtocol::CloseCodePolicyViolated);
        QCOMPARE(listener.socket.closeReason(), "key_not_valid");
    }

    // The order of main() when a program goes: 'api' and then 'jobs'. Unlike in
    // a QTcpServer, the socket of a listener is not the server's any more
    void apiGoesBeforeTheJobs()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        Controller controller;
        QVERIFY(controller.start());
        const QString id =
            draftOf(controller, drone, controller.key(Role::Operator));
        QVERIFY(!id.isEmpty());
        Listener listener(controller, id, controller.key(Role::Viewer));
        QTRY_COMPARE(listener.states(), QStringList{"draft"});
        QTRY_VERIFY(controller.sockets().isEmpty());

        controller.api.reset();
        int pongs = 0;
        QObject::connect(&listener.socket, &QWebSocket::pong, &listener.socket,
                         [&pongs] { ++pongs; });
        listener.socket.ping();
        QTRY_COMPARE(pongs, 1);
        controller.jobs.reset();
        QTRY_VERIFY(!listener.connected());
        QCOMPARE(listener.socket.closeCode(),
                 QWebSocketProtocol::CloseCodeGoingAway);
    }

    // Qt HTTP Server 6.12.1 never takes such a connection off its count, and
    // no key is needed to ask for one
    void upgradeLeavesItsPlace_data()
    {
        QTest::addColumn<bool>("tls");
        QTest::addColumn<quint32>("total");
        QTest::addColumn<quint32>("perAddress");
        QTest::newRow("total") << false << 2u << 0u;
        QTest::newRow("perAddress") << false << 64u << 2u;
        QTest::newRow("tls") << true << 2u << 0u;
    }

    void upgradeLeavesItsPlace()
    {
        QFETCH(bool, tls);
        QFETCH(quint32, total);
        QFETCH(quint32, perAddress);
        std::optional<QSslConfiguration> configuration;
        if (tls)
            configuration = certificate();
        Limits limits = localLimits();
        limits.connections = total;
        limits.connectionsPerAddress = perAddress;
        Controller controller;
        QVERIFY(controller.start(limits, configuration));
        for (int i = 0; i < 3; ++i) {
            Client client(controller.port(), tls);
            client.send(request("GET", kHealth, {}, {},
                "Connection: Upgrade\r\nUpgrade: websocket\r\n"
                "Sec-WebSocket-Version: 13\r\n"
                "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"));
            QVERIFY(client.closedWithin(2000));
        }
        QTRY_COMPARE(controller.openSockets(), 0);
        Client client(controller.port(), tls);
        client.send(request("GET", kHealth));
        QCOMPARE(client.read().status, 200);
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
        HttpApi api(apiRoutes(*controller.agents, *controller.jobs,
                      *controller.leases),
                    controller.store, closed, localLimits());
        QString error;
        QVERIFY(!api.listen(QHostAddress::LocalHost, 0, std::nullopt, &error));
        QVERIFY(!error.isEmpty());
        QCOMPARE(api.port(), 0);
    }

    void handlerErrorIs500()
    {
        Controller controller;
        QVERIFY(controller.start());
        const HttpReply reply = get(controller.port(), "/api/v1/test/throw");
        QCOMPARE(reply.status, 500);
        QCOMPARE(reply.code(), "internal");
        QVERIFY(!reply.body.contains("secret detail"));
    }

    // One the connection could not take is told as an error instead
    void answerTooLargeIs500()
    {
        const int most = 768 * 1024 - 11;   // {"data":""} takes 11 bytes
        Controller controller;
        QVERIFY(controller.start());
        const QByteArray path = "/api/v1/test/sized/";
        const HttpReply whole =
            get(controller.port(), path + QByteArray::number(most));
        QCOMPARE(whole.status, 200);
        QCOMPARE(whole.body.size(), 768 * 1024);
        const HttpReply over =
            get(controller.port(), path + QByteArray::number(most + 1));
        QCOMPARE(over.status, 500);
        QCOMPARE(over.code(), "answer_too_large");
        QVERIFY(over.body.size() < 200);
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
        const HttpReply reply = get(controller.port(), path);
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
        // Answered 401 at its head: what comes after does not keep it open
        const QByteArray refused = "POST /api/v1/test/upload HTTP/1.1\r\n"
                                   "Host: test\r\nContent-Length: 100000"
                                   "\r\n\r\n";
        QTest::newRow("refused") << false << refused;
        QTest::newRow("tlsRefused") << true << refused;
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
        // An upgrade here is refused with a 400, and closed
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
            // More than a connection holds: the answer is not lost
            row("largeBody", {start + "Transfer-Encoding: chunked\r\n\r\n"
                              "20000\r\n" + QByteArray(0x20000, 'a')
                              + "\r\n0\r\n\r\n"});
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

        const HttpReply reply = client.read();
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
        const HttpReply reply = client.read();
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
            const HttpReply reply = client.read();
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

    // With the routes of the Controller, which take little: a larger body is
    // not waited for, so nothing is held for it
    void realRoutesWaitForNoBody()
    {
        Controller controller;
        controller.realRoutes = true;
        QVERIFY(controller.start());
        Client client(controller.port());
        client.send(request("POST", kHealth, controller.key(Role::Viewer), {},
                            "Content-Length: 1048577\r\n"));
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
        client.send(request("POST", "/api/v1/test/upload",
                            controller.key(Role::Viewer),
                            QByteArray(1024 * 1024, 'a')));  // its route's most
        const HttpReply reply = client.read();
        QCOMPARE(reply.status, 200);
        QCOMPARE(QJsonDocument::fromJson(reply.body).object()
                     .value("bytes").toInt(), 1024 * 1024);
    }

    // A body larger than what a connection holds before the key is looked at,
    // with a valid one: all of it arrives, also if it waits already
    void bodyAfterTheKeyArrivesWhole_data()
    {
        QTest::addColumn<bool>("tls");
        QTest::addColumn<bool>("headFirst");
        QTest::addColumn<int>("size");

        for (const bool tls : {false, true}) {
            for (const bool headFirst : {false, true}) {
                // Just over what is held at first, and near the most
                for (const int size : {40 * 1024, 1023 * 1024}) {
                    QTest::addRow("%d-%s%s", size,
                                  headFirst ? "headFirst" : "atOnce",
                                  tls ? "-tls" : "") << tls << headFirst << size;
                }
            }
        }
    }

    void bodyAfterTheKeyArrivesWhole()
    {
        QFETCH(bool, tls);
        QFETCH(bool, headFirst);
        QFETCH(int, size);

        std::optional<QSslConfiguration> configuration;
        if (tls)
            configuration = certificate();
        Controller controller;
        QVERIFY(controller.start(localLimits(), configuration));
        const QByteArray post = request("POST", "/api/v1/test/upload",
            controller.key(Role::Viewer), QByteArray(size, 'a'));
        Client client(controller.port(), tls);
        // Twice: what is held goes back and grows again
        for (int round = 0; round < 2; ++round) {
            if (headFirst) {
                client.send(post.chopped(size));
                QTest::qWait(100);
                client.send(post.last(size));
            } else {
                client.send(post);
            }
            const HttpReply reply = client.read(20000);
            QVERIFY2(reply.status == 200, reply.head.constData());
            QCOMPARE(objectOf(reply).value("bytes").toInt(), size);
        }
    }

    // --- A body is held only for who has a key ----------------------------

    void largeBodyWithoutKeyIs401_data()
    {
        QTest::addColumn<bool>("tls");
        QTest::addColumn<QString>("credential");
        QTest::addColumn<QByteArray>("length");
        QTest::addColumn<bool>("inPieces");
        QTest::addColumn<int>("status");
        QTest::addColumn<QString>("reason");    // in the log

        const auto row = [](const char *name, const QString &credential,
                            const QString &reason,
                            const QByteArray &length = "8193",
                            bool inPieces = false, int status = 401) {
            for (const bool tls : {false, true})
                QTest::addRow("%s%s", name, tls ? "-tls" : "") << tls
                    << credential << length << inPieces << status << reason;
        };
        row("none", "none", "missing");
        row("bad", "bad", "unknown");
        row("revoked", "revoked", "revoked");
        row("expired", "expired", "expired");
        row("notANumber", "none", "missing", "8k");
        row("overTheMost", "none", "missing", "8388608");
        row("inPieces", "none", "missing", "1048576", true);
        row("noDatabase", "noDatabase", "", "8193", false, 500);
    }

    // Answered at the head, with no byte of the body sent
    void largeBodyWithoutKeyIs401()
    {
        QFETCH(bool, tls);
        QFETCH(QString, credential);
        QFETCH(QByteArray, length);
        QFETCH(bool, inPieces);
        QFETCH(int, status);
        QFETCH(QString, reason);

        std::optional<QSslConfiguration> configuration;
        if (tls)
            configuration = certificate();
        Controller controller;
        QVERIFY(controller.start(localLimits(), configuration));
        QByteArray key = controller.key(Role::Admin);
        if (credential == "none")
            key.clear();
        else if (credential == "bad")
            key = "ostk_" + QByteArray(43, 'A');
        else if (credential == "revoked")
            QVERIFY(controller.sql("UPDATE keys SET revoked = 1"));
        else if (credential == "expired")
            QVERIFY(controller.sql("UPDATE keys SET expires = 1"));
        else
            QVERIFY(controller.sql("DROP TABLE keys"));
        const QByteArray head = request("POST", "/api/v1/test/upload", key, {},
                                        "content-length: " + length + "\r\n");

        Client client(controller.port(), tls);
        const int ran = echoes;
        if (inPieces) {
            for (qsizetype at = 0; at < head.size(); at += 20) {
                client.send(head.mid(at, 20));
                QTest::qWait(5);
            }
        } else {
            client.send(head);
        }
        const HttpReply reply = client.read();
        QVERIFY2(reply.status == status, (reply.head + reply.body).constData());
        QCOMPARE(reply.header("Content-Type"), "application/json");
        QCOMPARE(reply.header("Cache-Control"), "no-store");
        QCOMPARE(reply.header("X-Content-Type-Options"), "nosniff");
        QCOMPARE(reply.header("Connection"), "close");
        QCOMPARE(reply.header("WWW-Authenticate"),
                 status == 401 ? "Bearer" : "");
        QCOMPARE(reply.code(), status == 401 ? "unauthorized" : "internal");
        QCOMPARE(echoes, ran);
        // It is left open: closed with a body on its way, the answer can be lost
        QVERIFY(!client.closedWithin(200));
        if (status != 401)
            return;
        const auto entries =
            auditEvents(controller.folder() + "/audit", "auth_failed");
        QCOMPARE(entries.size(), 1);
        QCOMPARE(entries.at(0).value("reason").toString(), reason);
        QCOMPARE(entries.at(0).value("client").toString(), "127.0.0.1");
        // The same as the one of a request that gets to the table
        Client other(controller.port(), tls);
        other.send(request("GET", kOpenApi));
        QCOMPARE(reply.body, other.read().body);
    }

    void answerArrivesWhileTheBodyIsSent_data()
    {
        QTest::addColumn<bool>("tls");
        QTest::newRow("plain") << false;
        QTest::newRow("tls") << true;
    }

    // A client that sends all of it before it reads: what comes is taken and
    // thrown away, so it is not left writing, and it gets the whole answer
    void answerArrivesWhileTheBodyIsSent()
    {
        QFETCH(bool, tls);

        std::optional<QSslConfiguration> configuration;
        if (tls)
            configuration = certificate();
        Controller controller;
        QVERIFY(controller.start(localLimits(), configuration));
        Client client(controller.port(), tls);
        client.send(request("POST", "/api/v1/test/upload", {},
                            QByteArray(8 * 1024 * 1024, 'a')));
        QVERIFY(QTest::qWaitFor([&client] {
            return client.socket.bytesToWrite()
                + client.socket.encryptedBytesToWrite() == 0;
        }, 30000));
        const HttpReply reply = client.read();
        QVERIFY2(reply.status == 401, reply.head.constData());
        QCOMPARE(reply.code(), "unauthorized");
        QVERIFY(!client.closedWithin(200));
    }

    void bufferGoesBackAfterTheRequest_data()
    {
        answerArrivesWhileTheBodyIsSent_data();
    }

    void bufferGoesBackAfterTheRequest()
    {
        QFETCH(bool, tls);

        std::optional<QSslConfiguration> configuration;
        if (tls)
            configuration = certificate();
        const Limits limits = localLimits();
        Controller controller;
        QVERIFY(controller.start(limits, configuration));
        const QByteArray key = controller.key(Role::Viewer);
        Client client(controller.port(), tls);
        // With TLS, the server ends the handshake after the client does
        client.send(request("GET", kHealth));
        QCOMPARE(client.read().status, 200);
        const QTcpSocket *socket = controller.sockets().first();
        // A head, and 8 KiB of a body
        const qint64 first = limits.url + limits.headers + 4096 + 8192;
        QCOMPARE(socket->readBufferSize(), first);

        client.send(request("POST", "/api/v1/test/upload", key,
                            QByteArray(100000, 'a')));
        QCOMPARE(client.read().status, 200);
        // One that needs no key
        client.send(request("POST", "/api/v1/test/upload", {},
                            QByteArray(8192, 'a')));
        QCOMPARE(client.read().status, 200);
        QCOMPARE(socket->readBufferSize(), first);
        client.send(request("POST", "/api/v1/test/upload", {}, {},
                            "Content-Length: 100000\r\n"));
        QCOMPARE(client.read().status, 401);
    }

    void twoRequestsTogether_data()
    {
        answerArrivesWhileTheBodyIsSent_data();
    }

    // The second one comes with the first, with a large body
    void twoRequestsTogether()
    {
        QFETCH(bool, tls);

        std::optional<QSslConfiguration> configuration;
        if (tls)
            configuration = certificate();
        Controller controller;
        QVERIFY(controller.start(localLimits(), configuration));
        const QByteArray body(1023 * 1024, 'a');
        const QByteArray health = request("GET", kHealth);

        Client keyed(controller.port(), tls);
        keyed.send(health + request("POST", "/api/v1/test/upload",
                                    controller.key(Role::Viewer), body));
        QCOMPARE(keyed.read().status, 200);
        const HttpReply taken = keyed.read(20000);
        QCOMPARE(taken.status, 200);
        QCOMPARE(objectOf(taken).value("bytes").toInt(), body.size());

        Client client(controller.port(), tls);
        const int ran = echoes;
        client.send(health + request("POST", "/api/v1/test/upload", {}, body));
        QCOMPARE(client.read().status, 200);
        QCOMPARE(client.read().status, 401);
        QCOMPARE(echoes, ran);
    }

    void keyFailureIsLoggedOnce()
    {
        Controller controller;
        QVERIFY(controller.start());
        for (const qsizetype size : {qsizetype(10), qsizetype(1023 * 1024)}) {
            Client client(controller.port());
            client.send(request("POST", kValidate, {}, QByteArray(size, 'a')));
            QCOMPARE(client.read().status, 401);
        }
        QTest::qWait(200);      // for what still comes to be taken
        QCOMPARE(auditEvents(controller.folder() + "/audit",
                             "auth_failed").size(), 2);
    }

    // --- The credit for checks --------------------------------------------

    // Checking a large scenario takes long, in the thread that does everything:
    // a key out of credit is refused, and a stop does not wait for them all
    void checksLeaveRoomForStop()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        const Limits limits = slowCheckLimits();
        Controller controller;
        QVERIFY(controller.start(limits));
        addDrone(controller, drone);
        const QByteArray greedy = controller.key(Role::Operator);
        const QByteArray other = controller.key(Role::Admin);
        const HttpReply made = send(controller, "POST", kJobs, other,
            scenarioOf({sending(drone.address(), "1")}));
        QCOMPARE(made.status, 201);
        const QByteArray stop = QByteArray(kJobs) + '/'
            + objectOf(made).value("id").toString().toLatin1() + "/stop";

        const QByteArray body = largeScenario();
        std::vector<std::unique_ptr<Client>> checks;
        for (const char *path : {kValidate, kJobs, kValidate, kJobs}) {
            checks.push_back(std::make_unique<Client>(controller.port()));
            checks.back()->send(request("POST", path, greedy, body));
        }
        // Behind them, and of a key that is out of credit too: a stop costs none
        Client stopper(controller.port());
        stopper.send(request("POST", stop, other));
        QCOMPARE(stopper.read(60000).status, 202);

        int checked = 0;
        for (const auto &client : checks) {
            const HttpReply reply = client->read(60000);
            if (reply.status == 422) {
                ++checked;
                continue;
            }
            QVERIFY2(reply.status == 429, reply.head.constData());
            QCOMPARE(reply.code(), "check_later");
            QVERIFY(reply.header("Retry-After").toInt() >= 1);
        }
        QCOMPARE(checked, 1);
    }

    // A start reads and parses the scenario too: also out of credit
    void startsLeaveRoomForStop()
    {
        FakeDrone drone;
        drone.txPolls = -1;     // it sends until it is stopped
        QVERIFY(drone.start());
        const Limits limits = slowCheckLimits();
        Controller controller;
        controller.times.beatMs = 600000;
        QVERIFY(controller.start(limits));
        addDrone(controller, drone);
        const QByteArray greedy = controller.key(Role::Operator);
        const auto make = [&controller](const QByteArray &body) {
            // Each with a key of its own: theirs is not the credit of a start
            const HttpReply made = send(controller, "POST", kJobs,
                controller.key(Role::Operator), body);
            if (made.status != 201)
                qWarning("not made: %s", made.body.constData());
            return objectOf(made).value("id").toString();
        };
        const QString running =
            make(scenarioOf({sending(drone.address(), "1")}));
        const QString large = make(largeScenario(drone.address()));
        QVERIFY(!running.isEmpty() && !large.isEmpty());
        const QByteArray job = QByteArray(kJobs) + '/' + running.toLatin1();
        const QByteArray other = controller.key(Role::Operator);
        QCOMPARE(send(controller, "POST", job + "/start", other).status, 202);

        std::vector<std::unique_ptr<Client>> starts;
        for (int i = 0; i < 4; ++i) {
            starts.push_back(std::make_unique<Client>(controller.port()));
            starts.back()->send(request("POST",
                QByteArray(kJobs) + '/' + large.toLatin1() + "/start", greedy));
        }
        Client stopper(controller.port());
        stopper.send(request("POST", job + "/stop", greedy));
        QCOMPARE(stopper.read(60000).status, 202);

        int checked = 0;
        for (const auto &client : starts) {
            const HttpReply reply = client->read(60000);
            if (reply.status == 409) {
                QCOMPARE(reply.code(), "port_in_use");
                ++checked;
                continue;
            }
            QVERIFY2(reply.status == 429, reply.body.constData());
            QCOMPARE(reply.code(), "check_later");
            QVERIFY(reply.header("Retry-After").toInt() >= 1);
        }
        QCOMPARE(checked, 1);
        QTRY_COMPARE_WITH_TIMEOUT(jobState(controller, running), "cancelled",
                                  30000);
    }

    // With no room for one more, the scenario is not even read
    void fullOfJobsReadsNoScenario()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        Controller controller;
        controller.jobCaps.running = 0;
        QVERIFY(controller.start());
        addDrone(controller, drone);
        const QByteArray key = controller.key(Role::Operator);
        const HttpReply made = send(controller, "POST", kJobs, key,
            scenarioOf({sending(drone.address(), "1")}));
        QCOMPARE(made.status, 201);
        const QString id = objectOf(made).value("id").toString();
        QVERIFY(QFile::remove(controller.folder() + "/jobs/" + id
                              + "/scenario.json"));
        const HttpReply reply = send(controller, "POST",
            QByteArray(kJobs) + '/' + id.toLatin1() + "/start", key);
        QCOMPARE(reply.code(), "too_many_jobs");
        QCOMPARE(reply.status, 429);
    }

    void smallChecksAreNotRefused()
    {
        Controller controller;
        QVERIFY(controller.start());
        const QByteArray key = controller.key(Role::Viewer);
        const QByteArray body = scenarioOf({sending("none", "1")});
        for (int i = 0; i < 30; ++i)
            QCOMPARE(send(controller, "POST", kValidate, key, body).status, 422);
    }

    // The credit is of each key, only the checks take of it, and it comes back
    void otherKeysAreNotRefused()
    {
        const Limits limits = slowCheckLimits();
        Controller controller;
        QVERIFY(controller.start(limits));
        const QByteArray greedy = controller.key(Role::Viewer);
        const QByteArray other = controller.key(Role::Viewer);
        const QByteArray body = largeScenario();

        QCOMPARE(send(controller, "POST", kValidate, greedy, body).status, 422);
        const HttpReply refused =
            send(controller, "POST", kValidate, greedy, body);
        QCOMPARE(refused.status, 429);
        QCOMPARE(send(controller, "GET", kJobs, greedy).status, 200);
        QCOMPARE(send(controller, "POST", kValidate, other, body).status, 422);
        QTest::qWait(refused.header("Retry-After").toInt() * 1000);
        QCOMPARE(send(controller, "POST", kValidate, greedy, body).status, 422);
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
            const HttpReply reply = client.read();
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
        const HttpReply reply = post(QByteArray(11, 'a'), key);
        QCOMPARE(reply.status, 413);
        QCOMPARE(reply.code(), "too_large");
        // The key comes first
        QCOMPARE(post(QByteArray(11, 'a'), {}).status, 401);

        // And those of every route, which Qt answers
        Client body(controller.port());
        body.send(request("POST", "/api/v1/test/upload", key, {},
                          "Content-Length: 4194305\r\n"));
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

    void connectionsPerAddress_data()
    {
        QTest::addColumn<bool>("tls");
        QTest::newRow("plain") << false;
        QTest::newRow("tls") << true;
    }

    void connectionsPerAddress()
    {
        QFETCH(bool, tls);
        std::optional<QSslConfiguration> configuration;
        if (tls)
            configuration = certificate();
        Controller controller;
        QVERIFY(controller.start(remoteLimits(), configuration));
        std::vector<std::unique_ptr<Client>> clients;
        for (int i = 0; i < 16; ++i) {
            clients.push_back(std::make_unique<Client>(controller.port(), tls));
            clients.back()->send(request("GET", kHealth));
            QCOMPARE(clients.back()->read().status, 200);
        }
        Client one(controller.port(), tls);
        one.send(request("GET", kHealth));
        QVERIFY(one.read().status != 200);
        QTRY_COMPARE(controller.sockets().size(), 16);  // nothing of it stays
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
        // Nothing of it stays, and one that goes leaves its place
        QTRY_COMPARE(controller.sockets().size(), 64);
        clients.pop_back();
        QTRY_COMPARE(controller.sockets().size(), 63);
        QCOMPARE(get(controller.port(), kHealth).status, 200);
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
        row("jobLimits", "[Limits]\nMaxRate=7\nMaxDuration=8\n"
                         "[Storage]\nMaxBytes=3000000000\n");
        row("noJobLimits", "[Limits]\nMaxRate=0\nMaxDuration=0\n");
        row("maxRateText", "[Limits]\nMaxRate=1.5\n", "Limits/MaxRate");
        row("maxRateNegative", "[Limits]\nMaxRate=-1\n", "Limits/MaxRate");
        row("maxRateBig", "[Limits]\nMaxRate=1000001\n", "Limits/MaxRate");
        row("maxDurationEmpty", "[Limits]\nMaxDuration=\n",
            "Limits/MaxDuration");
        row("maxDurationBig", "[Limits]\nMaxDuration=1000001\n",
            "Limits/MaxDuration");
        row("storageZero", "[Storage]\nMaxBytes=0\n", "Storage/MaxBytes");
        row("storageText", "[Storage]\nMaxBytes=2G\n", "Storage/MaxBytes");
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
        const bool said = text.contains("MaxRate=7");
        const bool none = text.contains("MaxRate=0");
        QCOMPARE(read->jobs.maxRateMbps, said ? 7 : none ? 0 : 1000);
        QCOMPARE(read->jobs.maxDurationSec, said ? 8 : none ? 0 : 3600);
        QCOMPARE(read->jobs.maxStorageBytes,
                 said ? 3000000000LL : 2147483648LL);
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

    // --- Agents: who may, and what is added -------------------------------

    void agentRoles_data()
    {
        QTest::addColumn<QByteArray>("method");
        QTest::addColumn<QString>("path");      // %1: the id of the agent
        QTest::addColumn<QByteArray>("body");
        QTest::addColumn<QString>("role");
        QTest::addColumn<int>("status");

        const struct {
            const char *name;
            const char *method;
            const char *path;
            QByteArray body;
            Role least;
            int done;
        } routes[] = {
            {"list", "GET", "/api/v1/agents", {}, Role::Viewer, 200},
            {"add", "POST", "/api/v1/agents",
             R"({"address":"127.0.0.1:2"})", Role::Admin, 201},
            {"change", "PATCH", "/api/v1/agents/%1", R"({"token":null})",
             Role::Admin, 200},
            {"remove", "DELETE", "/api/v1/agents/%1", {}, Role::Admin, 204},
            {"capabilities", "GET", "/api/v1/agents/%1/capabilities", {},
             Role::Viewer, 200},
            {"ports", "GET", "/api/v1/ports?agent_id=%1", {}, Role::Viewer,
             200}};
        for (const auto &route : routes)
            for (const Role role : {Role::Viewer, Role::Operator, Role::Admin})
                QTest::addRow("%s-%s", route.name, qPrintable(roleName(role)))
                    << QByteArray(route.method) << QString(route.path)
                    << route.body << roleName(role)
                    << (role < route.least ? 403 : route.done);
    }

    void agentRoles()
    {
        QFETCH(QByteArray, method);
        QFETCH(QString, path);
        QFETCH(QByteArray, body);
        QFETCH(QString, role);
        QFETCH(int, status);

        Controller controller;
        controller.times.beats = false;
        QVERIFY(controller.start());
        const QString id = add(controller, "127.0.0.1:1");
        const QByteArray key = controller.key(*roleFromName(role));

        const HttpReply reply =
            send(controller, method,
                 (path.contains('%') ? path.arg(id) : path).toUtf8(), key,
                 body);
        QVERIFY2(reply.status == status, (reply.head + reply.body).constData());
        if (status == 204)
            QCOMPARE(reply.body, "");
        if (status == 403) {
            QCOMPARE(agentList(controller).size(), 1);
            QCOMPARE(agentAt(controller).value("id").toString(), id);
        }
    }

    void viewerCannotRegister()
    {
        Controller controller;
        controller.times.beats = false;
        QVERIFY(controller.start());
        const HttpReply reply =
            send(controller, "POST", kAgents, controller.key(Role::Viewer),
                 addBody("127.0.0.1"));
        QCOMPARE(reply.status, 403);
        QCOMPARE(agentList(controller).size(), 0);
        QCOMPARE(auditEvents(controller.folder() + "/audit", "agent_add")
                     .size(), 0);
    }

    void noSuchAgent_data()
    {
        QTest::addColumn<QByteArray>("method");
        QTest::addColumn<QByteArray>("path");
        QTest::addColumn<QByteArray>("body");
        QTest::addColumn<int>("status");

        QTest::newRow("change") << QByteArray("PATCH")
            << QByteArray("/api/v1/agents/none")
            << QByteArray(R"({"token":null})") << 404;
        QTest::newRow("remove") << QByteArray("DELETE")
            << QByteArray("/api/v1/agents/none") << QByteArray() << 404;
        QTest::newRow("capabilities") << QByteArray("GET")
            << QByteArray("/api/v1/agents/none/capabilities") << QByteArray()
            << 404;
        QTest::newRow("ports") << QByteArray("GET")
            << QByteArray("/api/v1/ports?agent_id=none") << QByteArray()
            << 404;
        QTest::newRow("portsOfNoId") << QByteArray("GET")
            << QByteArray("/api/v1/ports?agent_id=") << QByteArray() << 404;
        QTest::newRow("portsOfNobody") << QByteArray("GET")
            << QByteArray("/api/v1/ports") << QByteArray() << 400;
    }

    void noSuchAgent()
    {
        QFETCH(QByteArray, method);
        QFETCH(QByteArray, path);
        QFETCH(QByteArray, body);
        QFETCH(int, status);

        Controller controller;
        controller.times.beats = false;
        QVERIFY(controller.start());
        const HttpReply reply = send(controller, method, path,
                                     controller.key(Role::Admin), body);
        QCOMPARE(reply.status, status);
        QCOMPARE(reply.code(), status == 404 ? "not_found" : "bad_request");
    }

    void registerAgent_data()
    {
        QTest::addColumn<QByteArray>("body");
        QTest::addColumn<int>("status");
        QTest::addColumn<QString>("expected");  // the address, or error.code
        QTest::addColumn<QByteArray>("secret"); // not said back

        const auto good = [](const char *name, const QByteArray &body,
                             const QString &address) {
            QTest::newRow(name) << body << 201 << address << QByteArray();
        };
        const auto bad = [](const char *name, const QByteArray &body,
                            int status, const char *code,
                            const QByteArray &secret = {}) {
            QTest::newRow(name) << body << status << QString(code) << secret;
        };
        good("host", addBody("127.0.0.1"), "127.0.0.1:7878");
        good("hostAndPort", addBody("localhost:9000"), "localhost:9000");
        good("upperCase", addBody("LocalHost"), "localhost:7878");
        good("ipv6", addBody("[::1]:80"), "[::1]:80");
        good("name", addBody("drone-1.example_x"), "drone-1.example_x:7878");
        good("remoteWithoutToken", addBody("192.0.2.1"), "192.0.2.1:7878");
        good("remoteWithPin", addBody("192.0.2.1", kToken, kPin),
             "192.0.2.1:7878");
        good("longestName", addBody(QString(253, 'a')),
             QString(253, 'a') + ":7878");
        good("localWithToken", addBody("127.0.0.1", kToken),
             "127.0.0.1:7878");
        good("pinWithoutColons",
             addBody("127.0.0.1", {}, QString(64, 'a')), "127.0.0.1:7878");

        const auto address = [&bad](const char *name, const QString &text) {
            bad(name, json({{"address", text}}), 422, "bad_address",
                text.toUtf8());
        };
        address("empty", "");
        address("space", "a b");
        address("portZero", "host:0");
        address("portBig", "host:70000");
        address("url", "http://host");
        address("path", "host/x");
        address("tooLong", QString(254, 'a'));
        address("accent", QString::fromUtf8("dron\xc3\xa9"));
        address("bareIpv6", "::1");
        address("badIpv6", "[zz::1]");
        address("badScope", "[fe80::1%a b]");
        address("nameInBrackets", "[host name]");

        bad("shortToken", addBody("127.0.0.1", "short-secret"), 422,
            "bad_token", "short-secret");
        bad("emptyToken", R"({"address":"127.0.0.1","token":""})", 422,
            "bad_token");
        bad("badPin", addBody("127.0.0.1", {}, "0123456789"), 422, "bad_pin",
            "0123456789");
        bad("emptyPin", R"({"address":"127.0.0.1","tls_pin":""})", 422,
            "bad_pin");
        bad("notJson", "{\"address\":\"secret-thing", 400, "bad_request",
            "secret-thing");
        bad("array", "[1]", 400, "bad_request");
        bad("noBody", "", 400, "bad_request");
        bad("noAddress", "{}", 400, "bad_request");
        bad("unknownMember",
            R"({"address":"127.0.0.1","name":"secret-thing"})", 400,
            "bad_request", "secret-thing");
        bad("addressNumber", R"({"address":1})", 400, "bad_request");
        bad("tokenNumber", R"({"address":"127.0.0.1","token":1})", 400,
            "bad_request");
        bad("tokenNull", R"({"address":"127.0.0.1","token":null})", 400,
            "bad_request");
        bad("tooLarge", addBody(QString(9000, 'a')), 413, "too_large",
            "aaaaaaaaaa");
    }

    void registerAgent()
    {
        QFETCH(QByteArray, body);
        QFETCH(int, status);
        QFETCH(QString, expected);
        QFETCH(QByteArray, secret);

        Controller controller;
        controller.times.beats = false;
        QVERIFY(controller.start());
        const HttpReply reply = send(controller, "POST", kAgents,
                                     controller.key(Role::Admin), body);
        QVERIFY2(reply.status == status, (reply.head + reply.body).constData());
        QCOMPARE(agentList(controller).size(), status == 201 ? 1 : 0);
        if (status != 201) {
            QCOMPARE(reply.code(), expected);
            QVERIFY2(secret.isEmpty() || !reply.body.contains(secret),
                     reply.body.constData());
            return;
        }
        const QJsonObject agent = objectOf(reply);
        QCOMPARE(agent.value("address").toString(), expected);
        QCOMPARE(agent.value("tls").toBool(), body.contains("tls_pin"));
        QCOMPARE(agent.value("has_token").toBool(), body.contains("token"));
        QCOMPARE(agent.value("state").toString(), "connecting");
        QVERIFY(agent.value("checked_at").isNull());
        QVERIFY(agent.value("error").isNull());
        QCOMPARE(agent.value("id").toString().size(), 36);
        QCOMPARE(agent.keys(), QStringList({"address", "checked_at", "error",
                                            "has_token", "id", "state",
                                            "tls"}));
        QCOMPARE(agent, agentAt(controller));
    }

    void sameAddressOnce()
    {
        Controller controller;
        controller.times.beats = false;
        QVERIFY(controller.start());
        add(controller, "LocalHost");
        const ApiReply again =
            controller.agents->add(addBody("localhost:7878"), "test");
        QCOMPARE(again.status, 409);
        QCOMPARE(again.body.value("error").toObject().value("code").toString(),
                 "agent_exists");
        QCOMPARE(agentList(controller).size(), 1);
    }

    void sixtyFourAgentsAtMost()
    {
        Controller controller;
        controller.times.beats = false;
        QVERIFY(controller.start());
        for (int port = 1; port <= 64; ++port)
            QVERIFY(!add(controller, QString("127.0.0.1:%1").arg(port))
                         .isEmpty());
        const ApiReply more =
            controller.agents->add(addBody("127.0.0.1:65"), "test");
        QCOMPARE(more.status, 422);
        QCOMPARE(more.body.value("error").toObject().value("code").toString(),
                 "too_many_agents");
        QCOMPARE(agentList(controller).size(), 64);
        // As they were added, also after a restart
        const QJsonArray before = agentList(controller);
        controller.stop();
        QVERIFY(controller.serve());
        QCOMPARE(agentList(controller).size(), 64);
        QCOMPARE(agentList(controller).size(), before.size());
    }

    void clearTextTokenToRemoteRefused_data()
    {
        QTest::addColumn<QString>("address");
        QTest::newRow("address") << "192.0.2.1";
        QTest::newRow("name") << "drone.example";
        QTest::newRow("any") << "0.0.0.0";
    }

    void clearTextTokenToRemoteRefused()
    {
        QFETCH(QString, address);

        Controller controller;
        controller.times.beats = false;     // nothing is connected to
        QVERIFY(controller.start());
        const auto refused = [](const ApiReply &reply) {
            return reply.status == 422
                && reply.body.value("error").toObject().value("code")
                       .toString() == "token_needs_tls";
        };
        AgentRegistry &agents = *controller.agents;
        QVERIFY(refused(agents.add(addBody(address, kToken), "test")));
        QCOMPARE(agentList(controller).size(), 0);

        // Added without one: a change does not give it one
        const QString id = add(controller, address);
        QVERIFY(!id.isEmpty());
        QVERIFY(refused(agents.change(
            id, json({{"token", QString(kToken)}}), "test")));
        QCOMPARE(agentAt(controller).value("has_token").toBool(), false);

        // With a pin it may have one, and then the pin stays
        QCOMPARE(agents.change(id, json({{"token", QString(kToken)},
                                         {"tls_pin", kPin}}), "test").status,
                 200);
        QVERIFY(refused(agents.change(id, R"({"tls_pin":null})", "test")));
        QCOMPARE(agentAt(controller).value("tls").toBool(), true);
    }

    void patchKeepsTheRest()
    {
        Controller controller;
        controller.times.beats = false;
        QVERIFY(controller.start());
        const QString id = add(controller, "127.0.0.1", kToken, kPin);
        const QByteArray key = controller.key(Role::Admin);
        const QByteArray path = "/api/v1/agents/" + id.toUtf8();
        const auto row = [&controller] {
            QSqlQuery query(controller.store.database());
            return query.exec("SELECT token, pin FROM agents") && query.next()
                ? query.value(0).toString() + ' ' + query.value(1).toString()
                : QString("?");
        };
        QCOMPARE(row(), QString(kToken) + ' ' + kPin);

        HttpReply reply = send(controller, "PATCH", path, key,
                               json({{"token", QString(kOtherToken)}}));
        QCOMPARE(reply.status, 200);
        QCOMPARE(row(), QString(kOtherToken) + ' ' + kPin);
        const QString pin = QStringLiteral("CD:").repeated(32).chopped(1);
        QCOMPARE(send(controller, "PATCH", path, key,
                      json({{"tls_pin", pin}})).status, 200);
        QCOMPARE(row(), QString(kOtherToken) + ' ' + pin);
        reply = send(controller, "PATCH", path, key, R"({"token":null})");
        QCOMPARE(reply.status, 200);
        QCOMPARE(row(), ' ' + pin);
        QCOMPARE(objectOf(reply).value("has_token").toBool(), false);
        QCOMPARE(objectOf(reply).value("tls").toBool(), true);

        for (const QByteArray &body :
             {QByteArray("{}"), QByteArray(R"({"address":"127.0.0.2"})"),
              QByteArray(R"({"tls_pin":1})"), QByteArray("nonsense"),
              QByteArray()}) {
            reply = send(controller, "PATCH", path, key, body);
            QCOMPARE(reply.status, 400);
            QCOMPARE(reply.code(), "bad_request");
        }
        QCOMPARE(row(), ' ' + pin);
        QCOMPARE(agentAt(controller).value("address").toString(),
                 "127.0.0.1:7878");
    }

    // --- Agents: secrets and the log --------------------------------------

    // Every answer of the program, its log and what it prints
    void agentTokenNeverReturned()
    {
        FakeDrone drone, other;
        drone.token = kToken;
        QVERIFY(drone.start());
        QVERIFY(other.start());
        const QString pin = QStringLiteral("5E:").repeated(32).chopped(1);

        QTemporaryDir dir;
        const QString config = writeIni(dir, ini(freePort()));
        const Run made = runController({"key", "create", "--role", "admin",
                                        "--label", "a", "--config", config});
        QVERIFY2(made.exitCode == 0, made.dump().constData());
        const QByteArray key = made.doc().value("key").toString().toLatin1();

        QByteArray seen;
        {
            Serve serve;
            QVERIFY2(serve.start(config), serve.err.constData());
            const quint16 port = readSettingsPort(config);
            const auto call = [&seen, port, &key](const QByteArray &method,
                                                  const QByteArray &path,
                                                  const QByteArray &body = {}) {
                Client client(port);
                client.send(request(method, path, key, body));
                const HttpReply reply = client.read();
                seen += reply.head + reply.body;
                return reply;
            };
            const HttpReply first =
                call("POST", kAgents, addBody(drone.address(), kToken));
            QCOMPARE(first.status, 201);
            const HttpReply second = call(
                "POST", kAgents, addBody(other.address(), kOtherToken, pin));
            QCOMPARE(second.status, 201);
            const QByteArray id =
                objectOf(first).value("id").toString().toUtf8();
            const QByteArray id2 =
                objectOf(second).value("id").toString().toUtf8();

            QTRY_VERIFY_WITH_TIMEOUT(
                call("GET", "/api/v1/ports?agent_id=" + id).body
                    .contains("eth-fake0"), 30000);
            call("GET", kAgents);
            call("GET", "/api/v1/agents/" + id + "/capabilities");
            call("GET", "/api/v1/agents/" + id2 + "/capabilities");
            // What is refused
            const QByteArray token = kToken;
            call("POST", kAgents, addBody(drone.address(), kToken));    // 409
            call("POST", kAgents, addBody("192.0.2.1", kToken));
            call("POST", kAgents, addBody("a b", kToken, pin));
            call("POST", kAgents, addBody("127.0.0.1:1", "short-secret"));
            call("POST", kAgents, "{\"token\":\"" + token);
            call("POST", kAgents,
                 "{\"address\":\"a\",\"" + token + "\":1}");
            call("PATCH", "/api/v1/agents/none",
                 json({{"token", QString(kToken)}}));
            call("PATCH", "/api/v1/agents/" + id,
                 "{\"token\":\"" + token + "\",\"x\":1}");
            call("PATCH", "/api/v1/agents/" + id,
                 json({{"token", QString(kToken)}}));
            call("PATCH", "/api/v1/agents/" + id2, R"({"tls_pin":null})");
            QCOMPARE(call("DELETE", "/api/v1/agents/" + id2).status, 204);
            seen += serve.err + serve.process.readAllStandardError()
                + serve.process.readAllStandardOutput();
        }
        QVERIFY(drone.tokensSent().contains(QByteArray(kToken)));
        const QByteArray bare = pin.toLatin1().replace(':', QByteArray());
        for (const QByteArray &secret :
             {QByteArray(kToken), QByteArray(kOtherToken),
              QByteArray("short-secret"), pin.toLatin1(), bare,
              bare.toLower()}) {
            QVERIFY2(!seen.contains(secret), secret.constData());
            QVERIFY2(!keptIn(dir.path() + "/data/audit", secret),
                     secret.constData());
        }
        QVERIFY(keptIn(dir.path() + "/data/audit", "agent_remove"));
    }

    void oldTokenLeavesTheFile()
    {
        Controller controller;
        controller.times.beats = false;
        QVERIFY(controller.start());
        const QString id = add(controller, "127.0.0.1", kToken);
        QVERIFY(keptIn(controller.folder(), kToken));   // not blind
        QCOMPARE(controller.agents->change(
                     id, json({{"token", QString(kOtherToken)}}), "test")
                     .status, 200);
        QVERIFY(!keptIn(controller.folder(), kToken));
        QVERIFY(keptIn(controller.folder(), kOtherToken));
        QCOMPARE(controller.agents->remove(id, "test").status, 204);
        QVERIFY(!keptIn(controller.folder(), kOtherToken));
    }

    void agentChangesAreLoggedFirst()
    {
        Controller controller;
        controller.times.beats = false;
        QVERIFY(controller.start());
        const QString audit = controller.folder() + "/audit";
        const QString id = add(controller, "127.0.0.1", kToken);
        QCOMPARE(controller.agents->change(
                     id, json({{"token", QJsonValue::Null},
                               {"tls_pin", kPin}}), "ab12").status, 200);
        QCOMPARE(controller.agents->remove(id, "cd34").status, 204);

        QCOMPARE(auditEvents(audit, "agent_add").size(), 1);
        QJsonObject entry = auditEvents(audit, "agent_add").first();
        QCOMPARE(entry.value("by").toString(), "test");
        QCOMPARE(entry.value("agent").toString(), id);
        QCOMPARE(entry.value("address").toString(), "127.0.0.1:7878");
        QCOMPARE(entry.value("token"), QJsonValue(true));
        QCOMPARE(entry.value("tls_pin"), QJsonValue(false));
        QCOMPARE(auditEvents(audit, "agent_change").size(), 1);
        entry = auditEvents(audit, "agent_change").first();
        QCOMPARE(entry.value("by").toString(), "ab12");
        QCOMPARE(entry.value("agent").toString(), id);
        QCOMPARE(entry.value("token"), QJsonValue(false));
        QCOMPARE(entry.value("tls_pin"), QJsonValue(true));
        QCOMPARE(auditEvents(audit, "agent_remove").size(), 1);
        entry = auditEvents(audit, "agent_remove").first();
        QCOMPARE(entry.value("by").toString(), "cd34");
        QCOMPARE(entry.value("agent").toString(), id);
        QCOMPARE(entry.value("address").toString(), "127.0.0.1:7878");

        // Before the database: an entry also for what it then does not take
        QVERIFY(controller.sql("DROP TABLE agents"));
        const ApiReply lost =
            controller.agents->add(addBody("127.0.0.1"), "test");
        QCOMPARE(lost.status, 500);
        QCOMPARE(agentList(controller).size(), 0);
        QCOMPARE(auditEvents(audit, "agent_add").size(), 2);
        // And a table that cannot be read stops the start
        AgentRegistry again(controller.store, *controller.log,
                            controller.times);
        QString error;
        QVERIFY(!again.load(&error));
        QVERIFY2(error.startsWith("controller.db: "), qPrintable(error));
    }

    void whatCannotBeLoggedIsNotDone()
    {
        Controller controller;
        controller.times.beats = false;
        QVERIFY(controller.start());
        const QString id = add(controller, "127.0.0.1", kToken);
        AuditLog closed;    // never opened: nothing can be written in it
        AgentRegistry agents(controller.store, closed, controller.times);
        QString error;
        QVERIFY2(agents.load(&error), qPrintable(error));
        const QJsonObject before = agents.list().body;

        const ApiReply replies[] = {
            agents.add(addBody("127.0.0.2"), "test"),
            agents.change(id, R"({"token":null})", "test"),
            agents.remove(id, "test")};
        for (const ApiReply &reply : replies) {
            QCOMPARE(reply.status, 503);
            QCOMPARE(reply.body.value("error").toObject().value("code")
                         .toString(), "audit_unavailable");
        }
        QCOMPARE(agents.list().body, before);
        QSqlQuery query(controller.store.database());
        QVERIFY(query.exec("SELECT count(*), token FROM agents")
                && query.next());
        QCOMPARE(query.value(0).toInt(), 1);
        QCOMPARE(query.value(1).toString(), kToken);
    }

    // --- Agents: the beats ------------------------------------------------

    void agentGoesOnline()
    {
        FakeDrone drone;
        drone.token = kToken;
        drone.agent = R"({"name":"fake"})";
        QVERIFY(drone.start());
        Controller controller;
        QVERIFY(controller.start());
        const QByteArray key = controller.key(Role::Viewer);
        const QString id = add(controller, drone.address(), kToken);
        QTRY_COMPARE_WITH_TIMEOUT(portCount(controller, id), 2, 30000);
        QCOMPARE(stateOf(controller), "online");
        QVERIFY(agentAt(controller).value("error").isNull());

        const HttpReply ports = send(
            controller, "GET", "/api/v1/ports?agent_id=" + id.toUtf8(), key);
        QCOMPARE(ports.status, 200);
        QJsonObject answer = objectOf(ports);
        QCOMPARE(answer.keys(), QStringList({"agent_id", "checked_at",
                                             "ports", "warnings"}));
        QCOMPARE(answer.value("agent_id").toString(), id);
        QVERIFY(answer.value("checked_at").toString().endsWith('Z'));
        QCOMPARE(answer.value("warnings").toArray(), QJsonArray());
        const QJsonObject port = answer.value("ports").toArray().at(0)
                                     .toObject();
        QCOMPARE(port.keys(), QStringList({"description", "id", "lease",
                                           "link", "mtu", "name",
                                           "speed_mbps", "transmit_mode"}));
        QCOMPARE(port.value("id").toString(), id + ":1");
        QCOMPARE(port.value("name").toString(), "eth-fake0");
        QCOMPARE(port.value("link").toString(), "up");

        answer = objectOf(send(
            controller, "GET",
            "/api/v1/agents/" + id.toUtf8() + "/capabilities", key));
        QCOMPARE(answer.keys(), QStringList({"agent", "agent_id",
                                             "checked_at", "ports",
                                             "warnings"}));
        QCOMPARE(answer.value("agent").toObject().value("name").toString(),
                 "fake");
        const QJsonObject capabilities =
            answer.value("ports").toArray().at(1).toObject();
        QCOMPARE(capabilities.value("id").toString(), id + ":2");
        QCOMPARE(capabilities.value("capabilities").toObject(),
                 FakeDrone::capabilities().toJson());
    }

    void heartbeatMarksOffline()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        Controller controller;
        QVERIFY(controller.start());
        add(controller, drone.address());
        QTRY_COMPARE_WITH_TIMEOUT(stateOf(controller), "online", 30000);
        drone.close();
        QTRY_COMPARE_WITH_TIMEOUT(stateOf(controller), "offline", 60000);
        QCOMPARE(errorOf(controller), "unreachable");
        QVERIFY(agentAt(controller).value("checked_at").isString());
    }

    void agentComesBack()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        Controller controller;
        QVERIFY(controller.start());
        const QString address = drone.address();
        add(controller, address);
        QTRY_COMPARE_WITH_TIMEOUT(stateOf(controller), "online", 30000);
        drone.close();
        QTRY_COMPARE_WITH_TIMEOUT(stateOf(controller), "offline", 60000);
        QVERIFY(drone.reopen());
        QTRY_COMPARE_WITH_TIMEOUT(stateOf(controller), "online", 30000);
        QVERIFY(agentAt(controller).value("error").isNull());
    }

    void lastKnownWhileOffline()
    {
        FakeDrone drone;
        drone.agent = R"({"name":"fake"})";
        QVERIFY(drone.start());
        Controller controller;
        QVERIFY(controller.start());
        const QString id = add(controller, drone.address());
        QTRY_COMPARE_WITH_TIMEOUT(portCount(controller, id), 2, 30000);
        drone.close();
        QTRY_COMPARE_WITH_TIMEOUT(stateOf(controller), "offline", 60000);
        QCOMPARE(portCount(controller, id), 2);
        QVERIFY(portsOf(controller, id).value("checked_at").isString());
        QVERIFY(controller.agents->capabilities(id).body.value("agent")
                    .isObject());
    }

    // It takes the connection and answers nothing: the third time in a row
    void silentAgentGoesOffline()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        Controller controller;
        controller.times.callMs = 2000;
        QVERIFY(controller.start());
        add(controller, drone.address());
        QTRY_COMPARE_WITH_TIMEOUT(stateOf(controller), "online", 30000);
        const int before = drone.calls("checkVersion");
        drone.change([&drone] { drone.silent["checkVersion"] = -1; });
        // The third one is waiting for its answer
        QTRY_VERIFY_WITH_TIMEOUT(drone.calls("checkVersion") >= before + 3,
                                 60000);
        QCOMPARE(stateOf(controller), "online");
        QCOMPARE(errorOf(controller), "connection_lost");
        QTRY_COMPARE_WITH_TIMEOUT(stateOf(controller), "offline", 30000);
    }

    void slowAgentDoesNotBlockOthers()
    {
        FakeDrone mute, drone;
        mute.silent["checkVersion"] = -1;
        QVERIFY(mute.start());
        QVERIFY(drone.start());
        Controller controller;
        controller.times.callMs = 60000;
        QVERIFY(controller.start());
        const QByteArray key = controller.key(Role::Viewer);
        const QString stuck = add(controller, mute.address());
        QTRY_VERIFY_WITH_TIMEOUT(mute.calls("checkVersion") == 1, 30000);
        const QString id = add(controller, drone.address());
        QTRY_COMPARE_WITH_TIMEOUT(portCount(controller, id), 2, 30000);
        QCOMPARE(stateOf(controller, 1), "online");
        QCOMPARE(stateOf(controller, 0), "connecting");
        const HttpReply reply = send(
            controller, "GET",
            "/api/v1/ports?agent_id=" + stuck.toUtf8(), key);
        QCOMPARE(reply.status, 200);
        QCOMPARE(reply.body, json({{"agent_id", stuck},
                                   {"checked_at", QJsonValue::Null},
                                   {"ports", QJsonArray()},
                                   {"warnings", QJsonArray()}}));
    }

    void wrongTokenIsTriedOnce()
    {
        FakeDrone drone, other;
        drone.token = kToken;
        QVERIFY(drone.start());
        QVERIFY(other.start());
        Controller controller;
        QVERIFY(controller.start());
        add(controller, drone.address(), kOtherToken);
        QTRY_COMPARE_WITH_TIMEOUT(stateOf(controller), "offline", 30000);
        QCOMPARE(errorOf(controller), "auth_failed");
        // Many beats of another agent later
        add(controller, other.address());
        QTRY_VERIFY_WITH_TIMEOUT(other.calls("checkVersion") >= 6, 30000);
        QCOMPARE(drone.calls("checkVersion"), 1);
        QCOMPARE(stateOf(controller), "offline");
    }

    // drone paused the address after somebody else's wrong tokens
    void pauseIsRespected()
    {
        FakeDrone drone;
        drone.token = kToken;
        QVERIFY(drone.start());
        Controller controller;
        QVERIFY(controller.start());
        add(controller, drone.address(), kToken);
        QTRY_COMPARE_WITH_TIMEOUT(stateOf(controller), "online", 30000);
        drone.change([&drone] { drone.pauses = {1, 1, 1}; });
        QTRY_COMPARE_WITH_TIMEOUT(errorOf(controller), "auth_paused", 30000);
        const int paused = int(drone.tokensSent().size()) - 1;
        // Three refusals and the next attempt: online all the time
        bool other = false;
        QVERIFY(QTest::qWaitFor([&] {
            other = other || stateOf(controller) != "online";
            return drone.calls("checkVersion") >= paused + 4;
        }, 30000));
        QVERIFY(!other);
        QVERIFY2(drone.askedAt(paused + 1) - drone.askedAt(paused) >= 900,
                 QByteArray::number(drone.askedAt(paused + 1)
                                    - drone.askedAt(paused)).constData());
        QTRY_COMPARE_WITH_TIMEOUT(errorOf(controller), QString(), 30000);
    }

    // It answers the version and not about its ports: busy, not down
    void busyDroneStaysOnline()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        Controller controller;
        controller.times.callMs = 2000;
        controller.times.portRetryMs = 600000;
        QVERIFY(controller.start());
        const QString id = add(controller, drone.address());
        QTRY_COMPARE_WITH_TIMEOUT(portCount(controller, id), 2, 30000);
        drone.change([&drone] { drone.silent["getPortConfig"] = -1; });
        QTRY_VERIFY_WITH_TIMEOUT(
            warningsOf(portsOf(controller, id)).contains("did not answer"),
            30000);
        const int asked = drone.calls("getPortConfig");
        const int beats = drone.calls("checkVersion");
        QTRY_VERIFY_WITH_TIMEOUT(drone.calls("checkVersion") >= beats + 4,
                                 30000);
        QCOMPARE(drone.calls("getPortConfig"), asked);
        QCOMPARE(stateOf(controller), "online");
        QCOMPARE(errorOf(controller), QString());
        QCOMPARE(portCount(controller, id), 2);
        QVERIFY(warningsOf(controller.agents->capabilities(id).body)
                    .contains("did not answer"));
    }

    void busyPortsAreAskedAgain()
    {
        FakeDrone drone;
        drone.agent = "{}";     // or a warning says it is too old to have one
        QVERIFY(drone.start());
        Controller controller;
        controller.times.callMs = 2000;
        controller.times.portRetryMs = 1500;
        QVERIFY(controller.start());
        const QString id = add(controller, drone.address());
        QTRY_COMPARE_WITH_TIMEOUT(portCount(controller, id), 2, 30000);
        drone.change([&drone] { drone.silent["getPortConfig"] = 1; });
        QTRY_VERIFY_WITH_TIMEOUT(
            warningsOf(portsOf(controller, id)).contains("did not answer"),
            30000);
        QTRY_COMPARE_WITH_TIMEOUT(warningsOf(portsOf(controller, id)),
                                  QString(), 30000);
        QCOMPARE(stateOf(controller), "online");
    }

    // What the old configuration would still bring is not heard
    void patchDuringAHeartbeat()
    {
        FakeDrone drone;
        drone.token = kToken;
        drone.slowMs["checkVersion"] = 2000;
        QVERIFY(drone.start());
        Controller controller;
        QVERIFY(controller.start());
        const QString id = add(controller, drone.address(), kOtherToken);
        QTRY_VERIFY_WITH_TIMEOUT(drone.calls("checkVersion") == 1, 30000);
        QElapsedTimer timer;
        timer.start();
        QCOMPARE(controller.agents->change(
                     id, json({{"token", QString(kToken)}}), "test").status,
                 200);
        // It does not wait for the answer on the way
        QVERIFY2(timer.elapsed() < 1500,
                 QByteArray::number(timer.elapsed()).constData());
        bool refused = false;
        QVERIFY(QTest::qWaitFor([&] {
            refused = refused || errorOf(controller) == "auth_failed";
            return drone.calls("checkVersion") >= 4;
        }, 60000));
        QVERIFY(!refused);
        QCOMPARE(stateOf(controller), "online");
        QCOMPARE(drone.tokensSent().first(), kOtherToken);
        QCOMPARE(drone.tokensSent().last(), kToken);
    }

    void patchKeepsWhatWasKnown()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        Controller controller;
        QVERIFY(controller.start());
        const QString id = add(controller, drone.address());
        QTRY_COMPARE_WITH_TIMEOUT(portCount(controller, id), 2, 30000);
        drone.change([&drone] { drone.silent["checkVersion"] = -1; });
        const ApiReply reply =
            controller.agents->change(id, R"({"token":null})", "test");
        QCOMPARE(reply.status, 200);
        QCOMPARE(reply.body.value("state").toString(), "connecting");
        QVERIFY(reply.body.value("error").isNull());
        QVERIFY(reply.body.value("checked_at").isString());
        QCOMPARE(portCount(controller, id), 2);
    }

    void pinMismatchGoesOffline_data()
    {
        QTest::addColumn<bool>("tls");
        QTest::addColumn<bool>("pinned");       // the certificate it shows
        QTest::addColumn<bool>("otherVersion");
        QTest::addColumn<QString>("state");
        QTest::addColumn<QString>("code");

        QTest::newRow("mismatch") << true << false << false << "offline"
                                  << "tls_pin_mismatch";
        QTest::newRow("incompatible") << false << false << true << "offline"
                                      << "incompatible";
        QTest::newRow("pinned") << true << true << false << "online"
                                << QString();
    }

    void pinMismatchGoesOffline()
    {
        QFETCH(bool, tls);
        QFETCH(bool, pinned);
        QFETCH(bool, otherVersion);
        QFETCH(QString, state);
        QFETCH(QString, code);

        FakeDrone drone;
        drone.otherVersion = otherVersion;
        QVERIFY(drone.start(tls ? RpcTlsMode::Required : RpcTlsMode::Off));
        Controller controller;
        QVERIFY(controller.start());
        const QString pin = !tls ? QString() : !pinned ? kPin
            : QString::fromLatin1(rpcCertificateFingerprint(
                  certificate().localCertificate()));
        add(controller, drone.address(), {}, pin);
        QTRY_VERIFY_WITH_TIMEOUT(stateOf(controller) != "connecting"
                                     || !errorOf(controller).isEmpty(), 30000);
        // At the first attempt
        QCOMPARE(stateOf(controller), state);
        QCOMPARE(errorOf(controller), code);
    }

    void noConnectionBetweenBeats()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        Controller controller;
        controller.times.beatMs = 600000;
        QVERIFY(controller.start());
        const QString id = add(controller, drone.address());
        QTRY_COMPARE_WITH_TIMEOUT(portCount(controller, id), 2, 30000);
        QTRY_COMPARE_WITH_TIMEOUT(drone.connections(), 0, 30000);
        QCOMPARE(drone.calls("checkVersion"), 1);
    }

    void removeAndCloseDoNotWait()
    {
        FakeDrone mute, mute2, mute3;
        for (FakeDrone *drone : {&mute, &mute2, &mute3}) {
            drone->silent["checkVersion"] = -1;
            QVERIFY(drone->start());
        }
        Controller controller;
        controller.times.connectMs = 60000;
        controller.times.callMs = 60000;
        QVERIFY(controller.start());
        const QString first = add(controller, mute.address());
        add(controller, mute2.address());
        QTRY_VERIFY_WITH_TIMEOUT(mute.calls("checkVersion") == 1
                                     && mute2.calls("checkVersion") == 1,
                                 30000);
        QElapsedTimer timer;
        timer.start();
        QCOMPARE(controller.agents->remove(first, "test").status, 204);
        // And one whose thread has hardly started
        const QString third = add(controller, mute3.address());
        QCOMPARE(controller.agents->remove(third, "test").status, 204);
        QVERIFY2(timer.elapsed() < 1000,
                 QByteArray::number(timer.elapsed()).constData());
        add(controller, mute3.address());
        timer.restart();
        controller.stop();
        QVERIFY2(timer.elapsed() < 1000,
                 QByteArray::number(timer.elapsed()).constData());
    }

    // What stopping an agent rests on: after quit(), an event loop that the
    // thread starts later returns at once
    void loopAfterQuitReturnsAtOnce()
    {
        QSemaphore go;
        qint64 took = -1;
        std::unique_ptr<QThread> thread(QThread::create([&go, &took] {
            go.acquire();
            QElapsedTimer timer;
            timer.start();
            for (int i = 0; i < 2; ++i) {
                QEventLoop loop;
                QTimer::singleShot(30000, &loop, &QEventLoop::quit);
                loop.exec();
            }
            took = timer.elapsed();
        }));
        thread->start();
        thread->quit();
        go.release();
        QVERIFY(thread->wait(90000));
        QVERIFY2(took >= 0 && took < 5000,
                 QByteArray::number(took).constData());
    }

    void agentsSurviveARestart()
    {
        FakeDrone drone;
        drone.token = kToken;
        QVERIFY(drone.start());
        Controller controller;
        QVERIFY(controller.start());
        const QString id = add(controller, drone.address(), kToken);
        QTRY_COMPARE_WITH_TIMEOUT(stateOf(controller), "online", 30000);
        controller.stop();
        QVERIFY(controller.serve());
        QCOMPARE(agentAt(controller).value("id").toString(), id);
        QCOMPARE(portCount(controller, id), 0);     // it was in memory
        QTRY_COMPARE_WITH_TIMEOUT(portCount(controller, id), 2, 30000);
        QCOMPARE(stateOf(controller), "online");
    }

    // --- Agents: what a drone says ----------------------------------------

    // Read, one of the 64 MiB of an RPC message would take GiB of memory
    void hugeAnswerIsNotRead()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        Controller controller;
        QVERIFY(controller.start());
        const QString id = add(controller, drone.address());
        QTRY_COMPARE_WITH_TIMEOUT(portCount(controller, id), 2, 30000);
        // In the name and the description of the two ports
        drone.change([&drone] {
            drone.portText = std::string(300 * 1024, 'a');
        });
        QTRY_VERIFY_WITH_TIMEOUT(
            warningsOf(portsOf(controller, id)).contains("over 1 MiB"), 10000);
        QCOMPARE(portsOf(controller, id).value("ports").toArray().at(0)
                     .toObject().value("name").toString(), "eth-fake0");
        QCOMPARE(stateOf(controller), "online");
    }

    void hostileAgentIsBounded_data()
    {
        QTest::addColumn<int>("ports");
        QTest::addColumn<bool>("agentKept");
        QTest::addColumn<QString>("warning");

        QTest::newRow("manyPorts") << 256 << true << "more than 256 ports";
        QTest::newRow("repeatedIds") << 2 << true << QString();
        QTest::newRow("hugeNames") << 2 << true << "over 256 characters";
        // Cut to 256 characters they would still not fit in one answer
        QTest::newRow("controlNames") << 256 << false << "names of";
        QTest::newRow("hugeManifests") << 256 << true << "manifests of";
        QTest::newRow("manyWarnings") << 256 << true
                                      << "more warnings are left out";
        QTest::newRow("agentNotObject") << 2 << false << "not a JSON object";
        QTest::newRow("agentOver256KiB") << 2 << false << "over 256 KiB";
    }

    void hostileAgentIsBounded()
    {
        QFETCH(int, ports);
        QFETCH(bool, agentKept);
        QFETCH(QString, warning);
        const QByteArray kind = QTest::currentDataTag();

        FakeDrone drone;
        drone.agent = R"({"name":"fake"})";
        const auto many = [&drone](int count) {
            for (int id = 1; id <= count; ++id)
                drone.portIds << quint32(id);
        };
        // 255 characters, a pair that the cut would split, and a NUL
        const QString huge = QString(QChar(0)) + QString(254, 'a')
            + QString::fromUtf8("\xf0\x9f\x98\x80") + QString(100000, 'b');
        if (kind == "manyPorts") {
            many(300);
        } else if (kind == "repeatedIds") {
            drone.portIds = {1, 1, 2, 2, 1};
        } else if (kind == "hugeNames") {
            drone.portText = huge.toStdString();
            drone.holders = {{1, huge}, {2, huge}};
        } else if (kind == "controlNames") {
            many(256);
            const QString control(300, QChar(1));
            drone.portText = control.toStdString();
            for (int id = 1; id <= 256; ++id)
                drone.holders[quint32(id)] = control;
            // No raw strings with an odd number of quotes: moc loses its way
            drone.agent = "{\"name\":\"" + QByteArray(100000, 'a') + "\"}";
        } else if (kind == "hugeManifests") {
            many(256);
            EngineCapabilities caps = FakeDrone::capabilities();
            caps.engineId = QString(400, QChar(1));
            const QByteArray manifest = json(caps.toJson());
            // More than is kept of an agent, and less than is read of drone
            QVERIFY(256 * manifest.size() > 700 * 1024
                    && 256 * manifest.size() < 1000 * 1024);
            for (int id = 1; id <= 256; ++id)
                drone.manifests[quint32(id)] = manifest;
        } else if (kind == "manyWarnings") {
            many(256);
            for (int id = 1; id <= 256; ++id)
                drone.manifests[quint32(id)] = "{";
        } else if (kind == "agentNotObject") {
            drone.agent = "[1]";
        } else if (kind == "agentOver256KiB") {
            drone.agent = "{\"name\":\"" + QByteArray(300 * 1024, 'a')
                + "\"}";
        }
        QVERIFY(drone.start());
        Controller controller;
        controller.times.callMs = 60000;
        QVERIFY(controller.start());
        const QByteArray key = controller.key(Role::Viewer);
        const QString id = add(controller, drone.address());
        QTRY_COMPARE_WITH_TIMEOUT(portCount(controller, id), ports, 120000);

        QCOMPARE(send(controller, "GET", kAgents, key).status, 200);
        const HttpReply list = send(
            controller, "GET", "/api/v1/ports?agent_id=" + id.toUtf8(), key);
        const HttpReply capabilities = send(
            controller, "GET",
            "/api/v1/agents/" + id.toUtf8() + "/capabilities", key);
        QCOMPARE(list.status, 200);
        QCOMPARE(capabilities.status, 200);
        const qsizetype bytes = list.body.size() + capabilities.body.size();
        qInfo("%lld bytes", qint64(bytes));
        // All of one agent, and what is around it in the two answers
        QVERIFY(bytes <= 512 * 1024 + 1024);

        const QJsonObject answer = objectOf(list);
        const QJsonObject about = objectOf(capabilities);
        const QString warnings = warningsOf(answer);
        QVERIFY2(warnings.contains(warning), qPrintable(warnings));
        QVERIFY(answer.value("warnings").toArray().size() <= 32);
        QCOMPARE(about.value("warnings"), answer.value("warnings"));
        QCOMPARE(about.value("agent").isObject(), agentKept);
        QCOMPARE(about.value("agent").isNull(), !agentKept);
        QCOMPARE(about.value("ports").toArray().size(), ports);

        int noName = 0, noManifest = 0;
        const QJsonArray entries = answer.value("ports").toArray();
        for (const QJsonValue &value : entries) {
            const QJsonObject port = value.toObject();
            QVERIFY(port.value("speed_mbps").isDouble());
            QVERIFY(port.value("mtu").isDouble());
            QVERIFY(port.value("id").toString().startsWith(id + ':'));
            noName += port.value("name").isNull();
            QVERIFY(port.value("name").toString().size() <= 256);
        }
        const QJsonArray manifests = about.value("ports").toArray();
        for (const QJsonValue &value : manifests)
            noManifest += value.toObject().value("capabilities").isNull();
        if (kind == "controlNames")
            QVERIFY(noName > 0 && noName < 256);
        else
            QCOMPARE(noName, 0);
        if (kind == "hugeManifests")
            QVERIFY(noManifest > 0 && noManifest < 256);
        else if (kind != "controlNames")
            QCOMPARE(noManifest, 0);
        if (kind == "hugeNames") {
            const QJsonObject port = entries.at(0).toObject();
            for (const QString &text :
                 {port.value("name").toString(),
                  port.value("description").toString(),
                  port.value("lease").toObject().value("owner").toString()}) {
                QCOMPARE(text, huge.left(255));
            }
        }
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
            const HttpReply good = get(port, kOpenApi, key);
            QCOMPARE(good.status, 200);
            const HttpReply bad = get(port, kOpenApi, key + "x");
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
        QString error;
#ifdef Q_OS_WIN
        QVERIFY(setAccess(folder, "(A;;FR;;;WD)"));     // Everyone reads it
#else
        QVERIFY(QFile::setPermissions(folder, QFile::ReadOwner
            | QFile::WriteOwner | QFile::ExeOwner | QFile::ReadGroup
            | QFile::ExeGroup | QFile::ReadOther | QFile::ExeOther));
#endif
        QVERIFY(!store.open(folder, &error));
        QVERIFY2(error.contains("others"), qPrintable(error));
        QVERIFY(!QFile::exists(folder + "/controller.db"));
    }

    // Windows: the owner and the access list of what was there already
    void sharedFolderRefused_data()
    {
        QTest::addColumn<QString>("entry");
        QTest::addColumn<bool>("onDatabase");
        QTest::addColumn<int>("type");  // of an entry that must be stored

        const QString users = "(A;OICI;FA;;;BU)";
        QTest::newRow("usersOnFolder") << users << false << 0;
        QTest::newRow("usersOnDatabaseOnly") << users << true << 0;
        QTest::newRow("noList") << "D:NO_ACCESS_CONTROL" << false << -1;
        QTest::newRow("onlyInherited") << "(A;OICIIO;FA;;;AU)" << false << 0;
        // ACCESS_ALLOWED_CALLBACK_ACE_TYPE and ACCESS_ALLOWED_OBJECT_ACE_TYPE
        QTest::newRow("conditional")
            << "(XA;;FA;;;BU;(Member_of {SID(BA)}))" << false << 9;
        QTest::newRow("objectEntry")
            << "(OA;;FA;bf967aba-0de6-11d0-a285-00aa003049e2;;BU)" << false
            << 5;
    }

    void sharedFolderRefused()
    {
#ifndef Q_OS_WIN
        QSKIP("Linux goes by the mode of the folder: openFolderRefused");
#else
        QFETCH(QString, entry);
        QFETCH(bool, onDatabase);

        QTemporaryDir dir;
        const QString config = writeIni(dir, ini(freePort()));
        const QString folder = dir.path() + "/data";
        QString error;
        if (onDatabase) {
            Store made;
            QVERIFY2(made.open(folder, &error), qPrintable(error));
        } else {
            QVERIFY(QDir().mkdir(folder));
        }
        QFETCH(int, type);
        const QString target =
            onDatabase ? folder + "/controller.db" : folder;
        QVERIFY(setAccess(target, entry));
        // The row tests what it says: the file system kept that type
        const QList<int> types = accessTypes(target);
        QStringList stored;
        for (const int one : types)
            stored << QString::number(one);
        QVERIFY2(type < 0 || types.contains(type),
                 qPrintable(stored.join(' ')));
        {
            Store store;
            QVERIFY(!store.open(folder, &error));
        }
        QVERIFY2(error.contains("others have access"), qPrintable(error));
        QVERIFY2(!error.contains("S-1-"), qPrintable(error));
        if (!onDatabase)    // refused before anything is made in it
            QVERIFY(!QFile::exists(folder + "/controller.db"));
        const Run run = runController({"key", "list", "--config", config});
        QVERIFY2(run.exitCode == 2, run.dump().constData());
        QVERIFY(dir.remove());
#endif
    }

    void ownFolderAccepted_data()
    {
        QTest::addColumn<QString>("entry");     // empty: the list stays
        QTest::addColumn<bool>("byController");

        QTest::newRow("madeByController") << QString() << true;
        QTest::newRow("inheritedInProfile") << QString() << false;
        QTest::newRow("systemAndAdministrators")
            << "(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)" << false;
        QTest::newRow("creatorOwner") << "(A;OICIIO;FA;;;CO)" << false;
        QTest::newRow("ownerRights") << "(A;OICI;FA;;;OW)" << false;
        QTest::newRow("usersDenied") << "(D;;FA;;;BG)" << false;
    }

    void ownFolderAccepted()
    {
#ifndef Q_OS_WIN
        QSKIP("Linux goes by the mode of the folder: openFolderRefused");
#else
        QFETCH(QString, entry);
        QFETCH(bool, byController);

        QTemporaryDir dir;
        // A parent with the list of the profile: the one QTemporaryDir makes
        // lets Everyone read the attributes of what is in it
        const QString parent = dir.path() + "/profile";
        QVERIFY(QDir().mkdir(parent));
        QVERIFY(setAccess(parent, "(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)"));
        const QString folder = parent + "/data";
        if (!byController)
            QVERIFY(QDir().mkdir(folder));
        if (!entry.isEmpty())
            QVERIFY(setAccess(folder, entry));
        // Twice: the second one finds the database there
        for (int i = 0; i < 2; ++i) {
            Store store;
            QString error;
            QVERIFY2(store.open(folder, &error), qPrintable(error));
        }
        QVERIFY(dir.remove());
#endif
    }

    // A token that was changed or removed is not left in any file
    void deletedTextLeavesTheFile()
    {
        QTemporaryDir dir;
        const QString folder = dir.path() + "/data";
        const QByteArray first = "first-token-0123456789-0123456789";
        const QByteArray second = "second-token-0123456789";
        const auto kept = [&folder](const QByteArray &text) {
            QDirIterator files(folder, QDir::Files | QDir::Hidden,
                               QDirIterator::Subdirectories);
            while (files.hasNext())
                if (readFile(files.next()).contains(text))
                    return true;
            return false;
        };
        int secureDelete = 0;
        {
            Store store;
            QString error;
            QVERIFY2(store.open(folder, &error), qPrintable(error));
            QSqlQuery query(store.database());
            QVERIFY(query.exec("INSERT INTO agents VALUES ('a', 'h:7878', '"
                               + first + "', '', 0)"));
            QVERIFY(kept(first));   // the search is not blind
            QVERIFY(query.exec("UPDATE agents SET token = '" + second + "'"));
            QVERIFY(query.exec("DELETE FROM agents"));
            QVERIFY(query.exec("PRAGMA secure_delete") && query.next());
            secureDelete = query.value(0).toInt();
        }
        QVERIFY(!kept(first));
        QVERIFY(!kept(second));
        QCOMPARE(secureDelete, 1);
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

    // --- Jobs -------------------------------------------------------------

    void viewerCannotRun()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        Controller controller;
        QVERIFY(controller.start());
        addDrone(controller, drone);
        const QByteArray viewer = controller.key(Role::Viewer);
        const QByteArray worker = controller.key(Role::Operator);
        const QByteArray body = scenarioOf({sending(drone.address(), "1")});

        QCOMPARE(send(controller, "POST", kValidate, viewer, body).status, 200);
        QCOMPARE(send(controller, "POST", kJobs, viewer, body).status, 403);
        const HttpReply made = send(controller, "POST", kJobs, worker, body);
        QCOMPARE(made.status, 201);
        const QByteArray path = QByteArray(kJobs) + '/'
            + objectOf(made).value("id").toString().toLatin1();
        QCOMPARE(send(controller, "POST", path + "/start", viewer).status, 403);
        QCOMPARE(send(controller, "POST", path + "/stop", viewer).status, 403);
        QCOMPARE(send(controller, "DELETE", path, worker).status, 403);
        QCOMPARE(send(controller, "GET", path, viewer).status, 200);
        QCOMPARE(send(controller, "GET", kJobs, viewer).status, 200);
        QCOMPARE(send(controller, "GET", path + "/stats", viewer).status, 200);
        QCOMPARE(send(controller, "GET", path + "/artifacts", viewer).status,
                 200);
        const HttpReply none = send(controller, "GET",
            "/api/v1/reports/" + path.mid(path.lastIndexOf('/') + 1), viewer);
        QCOMPARE(none.status, 404);
        QCOMPARE(codeOf(none), "no_report");
        QVERIFY(drone.changes.isEmpty());
        // The body of a scenario, and no more: the head says it, and it is
        // answered without waiting for the rest
        Client client(controller.port());
        client.send(request("POST", kValidate, viewer, {},
                            "Content-Length: 1048577\r\n"));
        QCOMPARE(client.read().status, 413);
    }

    void unsupportedFeatureIs422()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        Controller controller;
        QVERIFY(controller.start());
        addDrone(controller, drone);
        const QByteArray key = controller.key(Role::Operator);
        const QByteArray body = scenarioOf({sending(drone.address(), "2", {}, {},
            R"(,"transmit_mode":"interleaved","exact_rates":true)")});

        for (const char *path : {kValidate, kJobs}) {
            const HttpReply reply = send(controller, "POST", path, key, body);
            QVERIFY2(reply.status == 422, reply.body.constData());
            QCOMPARE(codeOf(reply), "invalid_scenario");
            const QJsonObject issue = issuesOf(reply).at(0).toObject();
            QCOMPARE(issue.value("code").toString(), "unsupported_feature");
            QCOMPARE(issue.value("field").toString(), "ports[0].exact_rates");
        }
        const HttpReply broken = send(controller, "POST", kJobs, key, "{");
        QCOMPARE(broken.status, 422);
        QCOMPARE(issuesOf(broken).at(0).toObject().value("code").toString(),
                 "invalid_json");
        QCOMPARE(controller.jobs->list({}).body.value("jobs").toArray().size(),
                 0);
        const HttpReply absent = send(controller, "POST", kValidate, key,
            scenarioOf({sending(drone.address(), "7")}));
        QCOMPARE(absent.status, 422);
        QCOMPARE(codeOf(absent), "port_not_found");
    }

    void unknownAgentIs422()
    {
        Controller controller;
        QVERIFY(controller.start());
        const QByteArray key = controller.key(Role::Operator);
        const QByteArray body = scenarioOf({sending("127.0.0.1:1", "1"),
                                            sending("127.0.0.1:2", "1")});
        for (const char *path : {kValidate, kJobs}) {
            const HttpReply reply = send(controller, "POST", path, key, body);
            QVERIFY2(reply.status == 422, reply.body.constData());
            QCOMPARE(codeOf(reply), "unknown_agent");
            QCOMPARE(issuesOf(reply).size(), 2);
            QCOMPARE(issuesOf(reply).at(1).toObject().value("field")
                         .toString(), "ports[1].agent");
        }
    }

    void limitsNeedAdmin()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        Controller controller;
        QVERIFY(controller.start());
        addDrone(controller, drone);
        const QByteArray worker = controller.key(Role::Operator);
        const QByteArray admin = controller.key(Role::Admin);
        const QByteArray usual = scenarioOf({sending(drone.address(), "1")});
        const QByteArray fast = scenarioOf({sending(drone.address(), "1",
            R"(,"rate":{"value":2000000,"unit":"pps"})")});
        const auto post = [&](const QByteArray &query, const QByteArray &key,
                              const QByteArray &body) {
            return send(controller, "POST", kValidate + query, key, body);
        };

        HttpReply reply = post({}, worker, fast);
        QCOMPARE(reply.status, 422);
        QCOMPARE(codeOf(reply), "rate_over_limit");
        QCOMPARE(issuesOf(reply).at(0).toObject().value("field").toString(),
                 "ports[0].streams[0]");
        QCOMPARE(post("?timeout_sec=3600", worker, usual).status, 200);
        reply = post("?timeout_sec=3601", worker, usual);
        QCOMPARE(reply.status, 422);
        QCOMPARE(codeOf(reply), "duration_over_limit");
        reply = post("?timeout_sec=3601", worker, fast);
        QCOMPARE(codeOf(reply), "invalid_scenario");
        QCOMPARE(issuesOf(reply).size(), 2);
        QCOMPARE(post("?override_limits=true", worker, usual).status, 403);
        QCOMPARE(post("?override_limits=false", worker, usual).status, 200);
        QCOMPARE(post("?override_limits=true&timeout_sec=3601", admin, fast)
                     .status, 200);
        for (const char *bad : {"?timeout_sec=0", "?timeout_sec=1000001",
                 "?timeout_sec=", "?timeout_sec=1&timeout_sec=2",
                 "?replace_streams=yes", "?replace_stream=true",
                 "?override_limits"}) {
            reply = post(bad, admin, usual);
            QVERIFY2(reply.status == 400, bad);
            QCOMPARE(codeOf(reply), "bad_request");
        }
    }

    void overrideNeedsAdminAlsoToStart()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        Controller controller;
        QVERIFY(controller.start());
        addDrone(controller, drone);
        const QByteArray worker = controller.key(Role::Operator);
        const QByteArray admin = controller.key(Role::Admin);
        const HttpReply made = send(controller, "POST",
            QByteArray(kJobs) + "?override_limits=true", admin,
            scenarioOf({sending(drone.address(), "1")}));
        QCOMPARE(made.status, 201);
        const QString id = objectOf(made).value("id").toString();
        const QByteArray start =
            QByteArray(kJobs) + '/' + id.toLatin1() + "/start";

        const HttpReply refused = send(controller, "POST", start, worker);
        QCOMPARE(refused.status, 403);
        QCOMPARE(codeOf(refused), "forbidden");
        QVERIFY(drone.changes.isEmpty());
        QCOMPARE(send(controller, "POST", start, admin).status, 202);
        QTRY_COMPARE_WITH_TIMEOUT(jobState(controller, id), "completed", 30000);
    }

    void idempotentCreate_data()
    {
        QTest::addColumn<QByteArray>("headers");    // of the second request
        QTest::addColumn<QByteArray>("query");
        QTest::addColumn<bool>("otherBody");
        QTest::addColumn<bool>("otherKey");
        QTest::addColumn<int>("status");

        const QByteArray same = "Idempotency-Key: run-1.A_b\r\n";
        const auto row = [](const char *name, const QByteArray &headers,
                            int status, const QByteArray &query = {},
                            bool otherBody = false, bool otherKey = false) {
            QTest::newRow(name)
                << headers << query << otherBody << otherKey << status;
        };
        row("repeated", same, 200);
        row("otherBody", same, 409, {}, true);
        row("otherOptions", same, 409, "?replace_streams=true");
        row("otherApiKey", same, 201, {}, false, true);
        row("otherValue", "Idempotency-Key: run-2\r\n", 201);
        row("none", {}, 201);
        row("most", "Idempotency-Key: " + QByteArray(128, 'a') + "\r\n", 201);
        row("tooLong", "Idempotency-Key: " + QByteArray(129, 'a') + "\r\n",
            400);
        row("empty", "Idempotency-Key:\r\n", 400);
        row("space", "Idempotency-Key: a b\r\n", 400);
        row("comma", "Idempotency-Key: a,b\r\n", 400);
        row("twice", same + same, 400);
    }

    void idempotentCreate()
    {
        QFETCH(QByteArray, headers);
        QFETCH(QByteArray, query);
        QFETCH(bool, otherBody);
        QFETCH(bool, otherKey);
        QFETCH(int, status);

        Controller controller;
        controller.times.beats = false;
        QVERIFY(controller.start());
        add(controller, "127.0.0.1:1");
        const QByteArray key = controller.key(Role::Operator);
        const QByteArray other = controller.key(Role::Operator);
        const QByteArray body = scenarioOf({sending("127.0.0.1:1", "1")});
        const auto post = [&](const QByteArray &with, const QByteArray &path,
                              const QByteArray &who, const QByteArray &what) {
            Client client(controller.port());
            client.send(request("POST", path, who, what, with));
            return client.read();
        };
        const HttpReply first =
            post("Idempotency-Key: run-1.A_b\r\n", kJobs, key, body);
        QCOMPARE(first.status, 201);

        const HttpReply second = post(headers, kJobs + query,
            otherKey ? other : key, otherBody ? body + ' ' : body);
        QVERIFY2(second.status == status, second.body.constData());
        if (status == 200)
            QCOMPARE(objectOf(second).value("id"), objectOf(first).value("id"));
        if (status == 201)
            QVERIFY(objectOf(second).value("id")
                    != objectOf(first).value("id"));
        if (status == 409)
            QCOMPARE(codeOf(second), "idempotency_conflict");
        if (status == 400)
            QCOMPARE(codeOf(second), "bad_request");
    }

    void pathInIdIs404_data()
    {
        QTest::addColumn<QByteArray>("id");

        QTest::newRow("dots") << QByteArray("..");
        QTest::newRow("encodedDots") << QByteArray("%2e%2e");
        QTest::newRow("encodedSlash") << QByteArray("..%2f..%2fcontroller.db");
        QTest::newRow("nul") << QByteArray("a%00b");
        QTest::newRow("file") << QByteArray("controller.db");
        QTest::newRow("unknown")
            << QByteArray("00000000-0000-0000-0000-000000000000");
    }

    void pathInIdIs404()
    {
        QFETCH(QByteArray, id);

        Controller controller;
        QVERIFY(controller.start());
        const QByteArray key = controller.key(Role::Admin);
        const QByteArray job = QByteArray(kJobs) + '/' + id;
        const std::pair<QByteArray, QByteArray> requests[] = {
            {"GET", job}, {"DELETE", job}, {"POST", job + "/start"},
            {"POST", job + "/stop"}, {"GET", job + "/stats"},
            {"GET", job + "/artifacts"}, {"GET", "/api/v1/reports/" + id}};
        for (const auto &[method, path] : requests) {
            const HttpReply reply = send(controller, method, path, key);
            QVERIFY2(reply.status == 404, path + ' ' + reply.body);
            QCOMPARE(codeOf(reply), "not_found");
        }
    }

    void storageFullRefusesJobs_data()
    {
        QTest::addColumn<bool>("bytes");

        QTest::newRow("bytes") << true;
        QTest::newRow("jobs") << false;
    }

    void storageFullRefusesJobs()
    {
        QFETCH(bool, bytes);

        const QByteArray body = scenarioOf({sending("127.0.0.1:1", "1")});
        Controller controller;
        controller.times.beats = false;
        if (bytes)
            controller.jobLimits.maxStorageBytes = body.size() + 10;
        else
            controller.jobCaps.stored = 1;
        QVERIFY(controller.start());
        add(controller, "127.0.0.1:1");
        const QByteArray key = controller.key(Role::Admin);
        const auto post = [&](const QByteArray &headers) {
            Client client(controller.port());
            client.send(request("POST", kJobs, key, body, headers));
            return client.read();
        };
        const HttpReply first = post("Idempotency-Key: one\r\n");
        QCOMPARE(first.status, 201);

        const HttpReply full = post("Idempotency-Key: two\r\n");
        QCOMPARE(full.status, 507);
        QCOMPARE(codeOf(full), "storage_full");
        QCOMPARE(QDir(controller.folder() + "/jobs")
                     .entryList(QDir::Dirs | QDir::NoDotAndDotDot).size(), 1);
        // What was accepted cannot fail when it is asked again
        QCOMPARE(post("Idempotency-Key: one\r\n").status, 200);
        QCOMPARE(send(controller, "DELETE", QByteArray(kJobs) + '/'
                      + objectOf(first).value("id").toString().toLatin1(), key)
                     .status, 204);
        QCOMPARE(post({}).status, 201);
    }

    void agentInUseIsNotDeleted()
    {
        FakeDrone drone;
        drone.txPolls = -1;
        QVERIFY(drone.start());
        Controller controller;
        controller.times.beatMs = 600000;
        QVERIFY(controller.start());
        const QString agent = addDrone(controller, drone);
        const QByteArray key = controller.key(Role::Admin);
        const HttpReply made = send(controller, "POST", kJobs, key,
            scenarioOf({sending(drone.address(), "1")}));
        QCOMPARE(made.status, 201);
        const QString id = objectOf(made).value("id").toString();
        const QByteArray job = QByteArray(kJobs) + '/' + id.toLatin1();
        QCOMPARE(send(controller, "POST", job + "/start", key).status, 202);
        const QByteArray path = QByteArray(kAgents) + '/' + agent.toLatin1();

        const HttpReply refused = send(controller, "DELETE", path, key);
        QCOMPARE(refused.status, 409);
        QCOMPARE(codeOf(refused), "agent_in_use");
        QCOMPARE(agentList(controller).size(), 1);
        QCOMPARE(send(controller, "POST", job + "/stop", key).status, 202);
        QTRY_COMPARE_WITH_TIMEOUT(jobState(controller, id), "cancelled", 30000);
        QCOMPARE(send(controller, "DELETE", path, key).status, 204);
    }

    void reportTooLargeIsCut()
    {
        FakeDrone drone;
        drone.sequences = true;
        drone.latency.set_latency_samples(1000);
        drone.latency.set_latency_min(1000000);
        drone.latency.set_latency_max(2000000);
        drone.latency.set_latency_stddev(1234.5);
        QStringList streams;
        for (int i = 1; i <= 2600; i++) {
            drone.statGuids << quint32(i);
            streams << QStringLiteral(
                R"({"stream":{"stream_id":{"id":%1},)"
                R"("core":{"is_enabled":true,"frame_len":64},"protocol":[)"
                R"({"protocol_id":{"id":100},"[OstProto.mac]":{}},)"
                R"({"protocol_id":{"id":105},"[OstProto.sign]":)"
                R"({"stream_guid":%1}}]}})").arg(i);
        }
        QVERIFY(drone.start());
        Controller controller;
        controller.times.beatMs = 600000;
        // Under ASan its check takes more than the credit of a key
        Limits limits = localLimits();
        limits.checkCredit = 1h;
        QVERIFY(controller.start(limits));
        addDrone(controller, drone);
        const QByteArray key = controller.key(Role::Admin);
        const HttpReply made = send(controller, "POST", kJobs, key,
            scenarioOf({QStringLiteral(
                R"({"agent":"%1","port":"1","stream_stats":true,"streams":[%2]})")
                    .arg(drone.address(), streams.join(','))}));
        QVERIFY2(made.status == 201, made.body.constData());
        const QString id = objectOf(made).value("id").toString();
        const QByteArray job = QByteArray(kJobs) + '/' + id.toLatin1();
        QCOMPARE(send(controller, "POST", job + "/start", key).status, 202);
        QTRY_COMPARE_WITH_TIMEOUT(jobState(controller, id), "completed", 30000);

        const HttpReply report =
            send(controller, "GET", "/api/v1/reports/" + id.toLatin1(), key);
        QCOMPARE(report.status, 200);
        const QJsonObject port =
            objectOf(report).value("ports").toArray().at(0).toObject();
        QCOMPARE(port.value("tx_pkts").toInt(), 100);
        QVERIFY(!port.contains("stream_stats"));
        QVERIFY2(objectOf(report).value("warnings").toString().contains(
                     "of each stream"), report.body.constData());
        const QString folder = controller.folder() + "/jobs/" + id;
        const QByteArray whole = readFile(folder + "/report.json");
        QVERIFY(whole.size() > 768 * 1024);
        QCOMPARE(QJsonDocument::fromJson(whole).object().value("ports")
                     .toArray().at(0).toObject().value("stream_stats")
                     .toArray().size(), 2600);
        const QJsonArray files = objectOf(send(controller, "GET",
            job + "/artifacts", key)).value("artifacts").toArray();
        QCOMPARE(files.size(), 3);
        QCOMPARE(files.at(2).toObject().value("name").toString(),
                 "summary.json");
        QCOMPARE(send(controller, "DELETE", job, key).status, 204);
        QVERIFY(!QDir(folder).exists());
    }

    void auditFailureStartsNothing()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        Controller controller;
        controller.times.beatMs = 600000;
        QVERIFY(controller.start());
        addDrone(controller, drone);
        const QByteArray key = controller.key(Role::Admin);
        const QByteArray body = scenarioOf({sending(drone.address(), "1")});
        const HttpReply made = send(controller, "POST", kJobs, key, body);
        QCOMPARE(made.status, 201);
        const QString id = objectOf(made).value("id").toString();
        const QByteArray job = QByteArray(kJobs) + '/' + id.toLatin1();
        // Nothing more can be written: the log is not as it was left
        QFile log(controller.folder() + "/audit/audit-000001.jsonl");
        QVERIFY(log.open(QIODevice::Append) && log.write("x") == 1);
        log.close();

        const std::pair<QByteArray, QByteArray> requests[] = {
            {"POST", kJobs}, {"POST", job + "/start"}, {"DELETE", job}};
        for (const auto &[method, path] : requests) {
            const HttpReply reply = send(controller, method, path, key,
                path == kJobs ? body : QByteArray());
            QVERIFY2(reply.status == 503, path + ' ' + reply.body);
            QCOMPARE(codeOf(reply), "audit_unavailable");
        }
        QVERIFY(drone.changes.isEmpty());
        QCOMPARE(jobState(controller, id), "draft");
        QCOMPARE(QDir(controller.folder() + "/jobs")
                     .entryList(QDir::Dirs | QDir::NoDotAndDotDot),
                 QStringList{id});
    }

    void noSecretsAnywhere()
    {
        FakeDrone drone;
        drone.token = kToken;
        drone.txPolls = -1;
        QVERIFY(drone.start());
        Controller controller;
        controller.times.beatMs = 600000;
        QVERIFY(controller.start());
        addDrone(controller, drone, kToken);
        const QByteArray key = controller.key(Role::Admin);
        QByteArray told;
        const auto ask = [&](const QByteArray &method, const QByteArray &path,
                             const QByteArray &body = {}) {
            const HttpReply reply = send(controller, method, path, key, body);
            told += reply.head + reply.body;
            return reply;
        };
        const HttpReply made = ask("POST", kJobs,
            scenarioOf({sending(drone.address(), "1")}));
        QCOMPARE(made.status, 201);
        const QByteArray id = objectOf(made).value("id").toString().toLatin1();
        const QByteArray job = QByteArray(kJobs) + '/' + id;
        QCOMPARE(ask("POST", job + "/start").status, 202);
        QTRY_VERIFY_WITH_TIMEOUT(!objectOf(ask("GET", job + "/stats"))
            .value("ports").toArray().isEmpty(), 20000);
        QCOMPARE(ask("POST", job + "/stop").status, 202);
        QTRY_COMPARE_WITH_TIMEOUT(jobState(controller, id), "cancelled", 30000);
        QCOMPARE(ask("GET", "/api/v1/reports/" + id).status, 200);
        ask("GET", job);
        ask("GET", job + "/artifacts");
        ask("GET", kJobs);

        QVERIFY(drone.leaseCalls.contains("release"));  // there was a lease
        QVERIFY(!told.contains(kToken));
        QVERIFY(!told.contains(FakeDrone::kFakeLeaseId));
        QVERIFY(!keptIn(controller.folder(), FakeDrone::kFakeLeaseId));
        QVERIFY(!keptIn(controller.folder() + "/jobs", kToken));
        QVERIFY(!keptIn(controller.folder() + "/audit", kToken));
    }

    // The process is killed: it renews no more, and the lease runs out in drone,
    // which then stops the ports (tst_myservice checks that half)
    void controllerDeathStopsTraffic() { killedWithAJob(false); }
    // Also a lease that was reserved, for a long term: the job asks for it as
    // for its own, or it would outlive the Controller for that long
    void controllerDeathEndsTheAdoptedLease() { killedWithAJob(true); }

private:
    void killedWithAJob(bool reserved)
    {
        FakeDrone drone;
        drone.txPolls = -1;
        drone.leaseTtlMs = 3000;
        QVERIFY(drone.start());
        QTemporaryDir dir;
        const QString config = writeIni(dir, ini(freePort()));
        const Run made = runController({"key", "create", "--role", "admin",
                                        "--label", "a", "--config", config});
        QVERIFY2(made.exitCode == 0, made.dump().constData());
        const QByteArray key = made.doc().value("key").toString().toLatin1();
        const quint16 port = readSettingsPort(config);
        const auto post = [&](const QByteArray &path,
                              const QByteArray &body = {}) {
            Client client(port);
            client.send(request("POST", path, key, body));
            return client.read();
        };
        const auto renewals = [&drone] {
            qsizetype count = 0;
            drone.change([&] { count = drone.leaseCalls.count("renew"); });
            return count;
        };
        QByteArray job;
        {
            Serve serve;
            QVERIFY2(serve.start(config), serve.err.constData());
            const HttpReply agent =
                post(kAgents, addBody(drone.address()));
            QCOMPARE(agent.status, 201);
            const QByteArray ports = "/api/v1/ports?agent_id="
                + objectOf(agent).value("id").toString().toLatin1();
            QTRY_VERIFY_WITH_TIMEOUT(!objectOf(get(port, ports, key))
                .value("ports").toArray().isEmpty(), 30000);
            const HttpReply created = post(kJobs,
                scenarioOf({sending(drone.address(), "1")}));
            QVERIFY2(created.status == 201,
                     created.body + serve.process.readAllStandardError());
            job = QByteArray(kJobs) + '/'
                + objectOf(created).value("id").toString().toLatin1();
            if (reserved) {
                const QByteArray lease = "/api/v1/ports/"
                    + objectOf(agent).value("id").toString().toLatin1()
                    + ":1/leases?ttl_sec=300";
                QCOMPARE(post(lease).status, 202);
                QTRY_VERIFY_WITH_TIMEOUT(get(port, "/api/v1/leases", key).body
                    .contains("\"active\""), 30000);
            }
            QCOMPARE(post(job + "/start").status, 202);
            QTRY_COMPARE_WITH_TIMEOUT(drone.calls("startTransmit"), 1, 20000);
            QTRY_VERIFY_WITH_TIMEOUT(renewals() >= 2, 20000);
            QVERIFY(!drone.leaseHasEnded());
            // Its own or the reserved one, one acquisition; 30 s at a time
            drone.change([&] {
                QCOMPARE(drone.leaseCalls.count("acquire"), 1);
                QCOMPARE(drone.askedTtlMs, 30000u);
            });
        }
        QTRY_VERIFY_WITH_TIMEOUT(drone.leaseHasEnded(), 30000);
        const qsizetype last = renewals();
        QTest::qWait(1500);
        QCOMPARE(renewals(), last);
        QVERIFY(drone.stopCalls.isEmpty()); // only the lease stops it

        Serve again;
        QVERIFY2(again.start(config), again.err.constData());
        QCOMPARE(objectOf(get(port, job, key)).value("state").toString(),
                 "lost");
        const auto ended =
            auditEvents(dir.path() + "/data/audit", "job_ended");
        QCOMPARE(ended.size(), 1);
        QCOMPARE(ended.at(0).value("result").toString(), "lost");
        QCOMPARE(auditEvents(dir.path() + "/data/audit", "job_started").size(),
                 1);
    }

private slots:
    // --- Leases -----------------------------------------------------------

    // Who gets to them, and what only HTTP has
    void leaseRoutes()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        Controller controller;
        controller.times.beatMs = 600000;
        controller.leaseCaps.perMinute = 1;
        controller.leaseCaps.closeMs = 100;
        QVERIFY(controller.start());
        const QString agent = addDrone(controller, drone);
        const QByteArray viewer = controller.key(Role::Viewer);
        const QByteArray owner = controller.key(Role::Operator);
        const QByteArray other = controller.key(Role::Operator);
        const QByteArray ports = "/api/v1/ports/" + agent.toLatin1();
        const QByteArray first = ports + ":1/leases";
        const auto leases = [&] {
            return objectOf(send(controller, "GET", "/api/v1/leases", viewer))
                .value("leases").toArray();
        };

        QCOMPARE(send(controller, "POST", first, viewer).status, 403);
        QCOMPARE(send(controller, "POST", first, owner, "{}").status, 413);
        QCOMPARE(send(controller, "POST", first + "?ttl_sec=4", owner).status,
                 400);
        const HttpReply made =
            send(controller, "POST", first + "?ttl_sec=300", owner);
        QVERIFY2(made.status == 202, made.body.constData());
        const QByteArray lease = "/api/v1/leases/"
            + objectOf(made).value("id").toString().toLatin1();
        QCOMPARE(leases().size(), 1);

        const HttpReply over =
            send(controller, "POST", ports + ":2/leases", owner);
        QCOMPARE(over.status, 429);
        QCOMPARE(codeOf(over), "too_many_leases");
        QVERIFY2(over.header("Retry-After").toInt() >= 1,
                 over.head.constData());

        QCOMPARE(send(controller, "DELETE", lease, viewer).status, 403);
        QCOMPARE(send(controller, "DELETE", lease, other).status, 403);
        QCOMPARE(send(controller, "DELETE", lease, owner).status, 202);
        QTRY_VERIFY_WITH_TIMEOUT(leases().isEmpty(), 30000);
        QCOMPARE(send(controller, "DELETE", lease, owner).status, 404);
    }

    void agentWithLeaseIsNotDeleted()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        Controller controller;
        controller.times.beatMs = 600000;
        controller.leaseCaps.closeMs = 100;
        QVERIFY(controller.start());
        const QString agent = addDrone(controller, drone);
        const QByteArray key = controller.key(Role::Admin);
        drone.change([&drone] { drone.slowMs["acquireLease"] = 500; });
        const HttpReply made = send(controller, "POST",
            "/api/v1/ports/" + agent.toLatin1() + ":1/leases", key);
        QCOMPARE(made.status, 202);
        const QByteArray path = QByteArray(kAgents) + '/' + agent.toLatin1();
        const auto state = [&controller] {
            return controller.leases->list().body.value("leases").toArray()
                .at(0).toObject().value("state").toString();
        };
        const auto refused = [&] {
            const HttpReply reply = send(controller, "DELETE", path, key);
            return reply.status == 409 && codeOf(reply) == "agent_in_use";
        };

        QCOMPARE(state(), "pending");
        QVERIFY(refused());
        QTRY_COMPARE_WITH_TIMEOUT(state(), "active", 30000);
        QVERIFY(refused());
        QCOMPARE(agentList(controller).size(), 1);
        QCOMPARE(send(controller, "DELETE", "/api/v1/leases/"
            + objectOf(made).value("id").toString().toLatin1(), key).status,
            202);
        QTRY_VERIFY_WITH_TIMEOUT(!drone.isLeased(1), 30000);
        QCOMPARE(send(controller, "DELETE", path, key).status, 204);
    }

    // The lease_id of drone and its token: in no answer, file of the log or
    // stderr, and the lease_id in no file at all
    void leaseSecretNeverReturned()
    {
        FakeDrone drone;
        drone.token = kToken;
        QVERIFY(drone.start());
        QTemporaryDir dir;
        const QString config = writeIni(dir, ini(freePort()));
        const Run made = runController({"key", "create", "--role", "admin",
                                        "--label", "a", "--config", config});
        QVERIFY2(made.exitCode == 0, made.dump().constData());
        const QByteArray key = made.doc().value("key").toString().toLatin1();

        QByteArray seen;
        {
            Serve serve;
            QVERIFY2(serve.start(config), serve.err.constData());
            const quint16 port = readSettingsPort(config);
            const auto call = [&](const QByteArray &method,
                                  const QByteArray &path,
                                  const QByteArray &body = {}) {
                Client client(port);
                client.send(request(method, path, key, body));
                const HttpReply reply = client.read();
                seen += reply.head + reply.body;
                return reply;
            };
            const auto leases = [&call] {
                return call("GET", "/api/v1/leases").body;
            };
            const HttpReply agent =
                call("POST", kAgents, addBody(drone.address(), kToken));
            QCOMPARE(agent.status, 201);
            const QByteArray id =
                objectOf(agent).value("id").toString().toLatin1();
            QTRY_VERIFY_WITH_TIMEOUT(
                call("GET", "/api/v1/ports?agent_id=" + id).body
                    .contains("eth-fake0"), 30000);
            const QByteArray first = "/api/v1/ports/" + id + ":1/leases";
            const HttpReply asked = call("POST", first);
            QCOMPARE(asked.status, 202);
            QTRY_VERIFY_WITH_TIMEOUT(leases().contains("\"active\""), 30000);
            QCOMPARE(call("POST", first + "?ttl_sec=300").status, 202);
            QTRY_VERIFY_WITH_TIMEOUT(
                drone.calls("acquireLease") == 3, 30000);
            drone.change([&drone] { drone.holders[2] = "ana"; });
            QCOMPARE(call("POST", "/api/v1/ports/" + id + ":2/leases").status,
                     202);
            QTRY_VERIFY_WITH_TIMEOUT(leases().contains("port_leased"), 30000);
            const QByteArray lease = "/api/v1/leases/"
                + objectOf(asked).value("id").toString().toLatin1();
            // What cannot be written is told on stderr
            QFile log(dir.path() + "/data/audit/audit-000001.jsonl");
            QVERIFY(log.open(QIODevice::Append) && log.write("x") == 1);
            log.close();
            QCOMPARE(call("DELETE", lease).status, 202);
            QTRY_VERIFY_WITH_TIMEOUT(!drone.isLeased(1), 30000);
            QTRY_VERIFY_WITH_TIMEOUT(
                (serve.err += serve.process.readAllStandardError())
                    .contains("cannot be logged"), 30000);
            seen += serve.err + serve.process.readAllStandardOutput();
        }
        QVERIFY(drone.tokensSent().contains(QByteArray(kToken)));
        QVERIFY(!seen.contains(FakeDrone::kFakeLeaseId));
        QVERIFY(!seen.contains(kToken));
        QVERIFY(!keptIn(dir.path(), FakeDrone::kFakeLeaseId));
        QVERIFY(!keptIn(dir.path() + "/data/audit", kToken));
        QVERIFY(keptIn(dir.path() + "/data/audit", "lease_requested"));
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
