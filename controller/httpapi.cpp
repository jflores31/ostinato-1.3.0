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

#include "httpapi.h"

#include "agentregistry.h"
#include "auditlog.h"
#include "jobmanager.h"
#include "leasemanager.h"
#include "version.h"

#include <QDateTime>
#include <QFile>
#include <QHttpHeaders>
#include <QHttpServerRequest>
#include <QHttpServerResponder>
#include <QHttpServerWebSocketUpgradeResponse>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSslServer>
#include <QTcpServer>
#include <QWebSocket>

#include <algorithm>
#include <cstdio>
#include <stdexcept>

namespace {

constexpr int kEverySecondMs = 1000;
// A connection with more than this to be sent does not take its answers. No
// answer of a route may be larger: Qt HTTP Server wakes the socket after each
// one, and who was still reading it would be cut
constexpr qint64 kMaxUnsentBytes = 1024 * 1024;
// A larger body is held only for who has a key
constexpr qint64 kBodyWithoutKey = 8 * 1024;
// The credit for checks comes back at one part in this of the time that passes
constexpr qint64 kCreditShare = 5;
// What a refused request still sends is taken for this long before the close
constexpr int kLingerMs = 200;

// The properties of the deadline of a connection: it counts the time of a
// request, bytes of another one came with the last one, the head of the one
// that is coming has been seen whole, and nothing more is taken from it
constexpr char kInRequest[] = "inRequest";
constexpr char kMore[] = "more";
constexpr char kHeadSeen[] = "headSeen";
constexpr char kRefused[] = "refused";
// And of one that asked for a WebSocket and was let in: the index of its route,
// the {id} in it and the id of the key, never the key
constexpr char kRoute[] = "route";
constexpr char kId[] = "id";
constexpr char kKeyId[] = "keyId";

// The most of a request that is looked at for the end of its head: what Qt HTTP
// Server takes of one, and room for the line ends it does not count
qint64 mostOfHead(const Limits &limits)
{
    return limits.url + limits.headers + 4096;
}

// No body is taken larger than the largest a route takes: Qt HTTP Server holds
// all of one while it arrives, whoever sends it
Limits withBodiesOf(const QList<Route> &routes, Limits limits)
{
    qint64 most = 0;
    for (const Route &route : routes)
        most = std::max<qint64>(most, route.maxBody);
    limits.body = std::min(most, limits.body);
    return limits;
}

// What the connection holds from the start of the request that is coming. Qt
// HTTP Server reads one in a transaction: taken back to look, and left as it was
QByteArray startOfRequest(QTcpSocket *socket, qint64 size)
{
    const bool open = socket->isTransactionStarted();
    const qint64 left = socket->bytesAvailable();
    if (open)
        socket->rollbackTransaction();
    const QByteArray start = socket->peek(size);
    if (open) {
        socket->startTransaction();
        socket->skip(socket->bytesAvailable() - left);
    }
    return start;
}

// 0, or the status a request is refused with for what its head says. 'full':
// 'start' is all that is looked at; *whole: the head, if its end is in it
int refusalOf(const QByteArray &start, bool full, QByteArray *whole)
{
    qsizetype from = 0;     // as Qt HTTP Server, which skips these
    while (from < start.size() && QByteArrayView("\r\n \t").contains(start[from]))
        ++from;
    const qsizetype end = start.indexOf("\r\n\r\n", from);
    const QByteArray head = start.mid(from, end < 0 ? -1 : end - from);
    // Qt HTTP Server takes some of these for the end of a line
    for (qsizetype i = 0; i < head.size(); ++i)
        if (head[i] == '\n' && (i == 0 || head[i - 1] != '\r'))
            return 400;
    if (head.toLower().contains("transfer-encoding"))
        return 411;
    if (end >= 0)
        *whole = head;
    return end < 0 && full ? 400 : 0;
}

// The values of each header 'name' of a head
QByteArrayList headersOf(const QByteArray &head, QByteArrayView name)
{
    QByteArrayList values;
    const QByteArrayList lines = head.split('\n');
    for (const QByteArray &line : lines) {
        const qsizetype colon = line.indexOf(':');
        if (colon >= 0 && name.compare(QByteArrayView(line).first(colon),
                                       Qt::CaseInsensitive) == 0)
            values.append(line.mid(colon + 1).trimmed());
    }
    return values;
}

// It announces a body of more than kBodyWithoutKey, or one that cannot be told
bool saysLargeBody(const QByteArray &head)
{
    const QByteArrayList lengths = headersOf(head, "content-length");
    return std::any_of(lengths.begin(), lengths.end(),
                       [](const QByteArray &length) {
        bool number = false;
        return length.toULongLong(&number) > quint64(kBodyWithoutKey)
            || !number;
    });
}

// Those every answer has
QHttpHeaders ownHeaders()
{
    QHttpHeaders headers;
    headers.append(QHttpHeaders::WellKnownHeader::CacheControl, "no-store");
    headers.append(QHttpHeaders::WellKnownHeader::XContentTypeOptions,
                   "nosniff");
    return headers;
}

ApiReply notServed()
{
    return apiError(500, "internal", "the request could not be served");
}

// A 401 or a 500 that Qt HTTP Server does not get to know of. The connection is
// not closed: with a body on its way, the client could lose the answer
void answerInItsPlace(QTcpSocket *socket, const ApiReply &reply,
                      QHttpHeaders headers)
{
    const QByteArray body =
        QJsonDocument(reply.body).toJson(QJsonDocument::Compact);
    headers.append(QHttpHeaders::WellKnownHeader::ContentType,
                   "application/json");
    headers.append(QHttpHeaders::WellKnownHeader::ContentLength,
                   QByteArray::number(body.size()));
    headers.append(QHttpHeaders::WellKnownHeader::Connection, "close");
    socket->write(reply.status == 401
                      ? "HTTP/1.1 401 Unauthorized\r\n"
                      : "HTTP/1.1 500 Internal Server Error\r\n");
    for (qsizetype i = 0; i < headers.size(); ++i) {
        const QLatin1StringView name = headers.nameAt(i);
        socket->write(name.data(), name.size());
        socket->write(": " + headers.valueAt(i).toByteArray() + "\r\n");
    }
    socket->write("\r\n" + body);
}

// Takes what is held and keeps none of it. Qt HTTP Server reads in a
// transaction, where what is read stays until it is committed
void discard(QTcpSocket *socket)
{
    socket->readAll();
    if (socket->isTransactionStarted())
        socket->commitTransaction();
}

// One more connection is over the limits: there are 'all', 'same' of them from
// its address
bool isFull(const Limits &limits, qsizetype all, qsizetype same)
{
    return (limits.connections && all >= limits.connections)
        || (limits.connectionsPerAddress
            && same >= limits.connectionsPerAddress);
}

void writeRefusal(QTcpSocket *socket, int status)
{
    socket->write(status == 411 ? "HTTP/1.1 411 Length Required\r\n"
                  : status == 429 ? "HTTP/1.1 429 Too Many Requests\r\n"
                                  : "HTTP/1.1 400 Bad Request\r\n");
    socket->write("Connection: close\r\nContent-Length: 0\r\n"
                  "Cache-Control: no-store\r\n"
                  "X-Content-Type-Options: nosniff\r\n\r\n");
}

void refuse(QTcpSocket *socket, int status)
{
    writeRefusal(socket, status);
    discard(socket);        // nothing is left for Qt HTTP Server
    // Closed with bytes unread, the connection is reset and the client can lose
    // the answer: what is on its way is taken first
    QTimer::singleShot(kLingerMs, socket, &QTcpSocket::disconnectFromHost);
}

void arm(QTimer *deadline, bool inRequest, std::chrono::milliseconds time)
{
    deadline->setProperty(kInRequest, inRequest);
    deadline->start(time);
}

bool doesNotRead(const QTcpSocket *socket)
{
    return unsentBytes(socket) > kMaxUnsentBytes;
}

// A server that gives 'watch' every connection before Qt HTTP Server takes it
// from here, and keeps from it those that 'watch' does not let in
template <class Server>
class WatchedServer : public Server
{
public:
    explicit WatchedServer(std::function<bool(QTcpSocket *)> watch)
        : watch_(std::move(watch))
    {
    }

    QTcpSocket *nextPendingConnection() override
    {
        QTcpSocket *socket = Server::nextPendingConnection();
        while (socket && !watch_(socket))
            socket = Server::nextPendingConnection();
        return socket;
    }

private:
    std::function<bool(QTcpSocket *)> watch_;
};

// QSslServer says nothing of a connection until its ClientHello comes, so
// 'admit' gets it as soon as it is accepted
class TlsServer : public WatchedServer<QSslServer>
{
public:
    TlsServer(std::function<bool(QTcpSocket *)> watch,
              std::function<void(QSslSocket *)> admit)
        : WatchedServer<QSslServer>(std::move(watch)),
          admit_(std::move(admit))
    {
    }

protected:
    void incomingConnection(qintptr handle) override
    {
        QSslServer::incomingConnection(handle);
        const auto sockets =
            findChildren<QSslSocket *>(Qt::FindDirectChildrenOnly);
        for (QSslSocket *socket : sockets)
            if (socket->socketDescriptor() == handle)
                admit_(socket);
    }

private:
    std::function<void(QSslSocket *)> admit_;
};

// The segments of the path, each decoded once; nothing if one is not plain
std::optional<QStringList> segmentsOf(const QUrl &url)
{
    QStringList segments;
    const QByteArrayList parts =
        url.path(QUrl::FullyEncoded).toLatin1().split('/');
    for (const QByteArray &part : parts) {
        const QByteArray text = QByteArray::fromPercentEncoding(part);
        const bool plain = std::all_of(text.begin(), text.end(), [](char c) {
            return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')
                || (c >= '0' && c <= '9')
                || QByteArrayView("._:-").contains(c);
        });
        if (!plain || text == "." || text == "..")
            return std::nullopt;
        segments.append(QString::fromLatin1(text));
    }
    return segments;
}

// *ids: the segments that are where the pattern has {...}
bool matches(const QString &pattern, const QStringList &segments,
             QStringList *ids)
{
    const QStringList parts = pattern.split('/');
    if (parts.size() != segments.size())
        return false;
    for (qsizetype i = 0; i < parts.size(); ++i) {
        if (parts.at(i).startsWith('{') && !segments.at(i).isEmpty())
            ids->append(segments.at(i));
        else if (parts.at(i) != segments.at(i))
            return false;
    }
    return true;
}

// Empty for one that no route takes
QByteArray nameOf(QHttpServerRequest::Method method)
{
    switch (method) {
    case QHttpServerRequest::Method::Get:    return "GET";
    case QHttpServerRequest::Method::Post:   return "POST";
    case QHttpServerRequest::Method::Put:    return "PUT";
    case QHttpServerRequest::Method::Patch:  return "PATCH";
    case QHttpServerRequest::Method::Delete: return "DELETE";
    default:                                 return {};
    }
}

} // namespace

ApiReply apiError(int status, const char *code, const char *message,
                  const QJsonArray &issues)
{
    return {status, {{"error", QJsonObject{{"code", code},
                                           {"message", message},
                                           {"issues", issues}}}}};
}

QList<Route> apiRoutes(AgentRegistry &agents, JobManager &jobs,
                       LeaseManager &leases)
{
    constexpr qint64 kAgentBody = 8 * 1024;
    // A scenario. Whoever has a key can make the server hold about three times
    // this in each connection
    constexpr qint64 kScenarioBody = 1024 * 1024;
    Q_INIT_RESOURCE(controller);
    return {
        Route("POST", "/api/v1/scenarios/validate", Access::Viewer,
              kScenarioBody, [&jobs](const ApiRequest &request) {
                  return jobs.validate(request);
              }, true),
        Route("GET", "/api/v1/jobs", Access::Viewer, 0,
              [&jobs](const ApiRequest &request) {
                  return jobs.list(request.query);
              }),
        Route("POST", "/api/v1/jobs", Access::Operator, kScenarioBody,
              [&jobs](const ApiRequest &request) {
                  return jobs.create(request);
              }, true),
        Route("GET", "/api/v1/jobs/{id}", Access::Viewer, 0,
              [&jobs](const ApiRequest &request) {
                  return jobs.show(request.ids.at(0));
              }),
        Route("DELETE", "/api/v1/jobs/{id}", Access::Admin, 0,
              [&jobs](const ApiRequest &request) {
                  return jobs.remove(request.ids.at(0), request.key);
              }),
        Route("POST", "/api/v1/jobs/{id}/start", Access::Operator, 0,
              [&jobs](const ApiRequest &request) {
                  return jobs.start(request.ids.at(0), request.key);
              }, true),
        Route("POST", "/api/v1/jobs/{id}/stop", Access::Operator, 0,
              [&jobs](const ApiRequest &request) {
                  return jobs.stop(request.ids.at(0), request.key);
              }),
        Route("GET", "/api/v1/jobs/{id}/stats", Access::Viewer, 0,
              [&jobs](const ApiRequest &request) {
                  return jobs.stats(request.ids.at(0));
              }),
        Route("GET", "/api/v1/jobs/{id}/artifacts", Access::Viewer, 0,
              [&jobs](const ApiRequest &request) {
                  return jobs.artifacts(request.ids.at(0));
              }),
        Route("GET", "/api/v1/jobs/{id}/events", Access::Viewer, 0,
              [&jobs](const ApiRequest &request) {
                  return jobs.canListen(request.ids.at(0));
              }, false,
              [&jobs](std::unique_ptr<QWebSocket> socket, QTcpSocket *tcp,
                      const QString &id, const QString &key) {
                  jobs.listen(std::move(socket), tcp, id, key);
              }),
        Route("GET", "/api/v1/reports/{id}", Access::Viewer, 0,
              [&jobs](const ApiRequest &request) {
                  return jobs.report(request.ids.at(0));
              }),
        Route("GET", "/api/v1/agents", Access::Viewer, 0,
              [&agents](const ApiRequest &) { return agents.list(); }),
        Route("POST", "/api/v1/agents", Access::Admin, kAgentBody,
              [&agents](const ApiRequest &request) {
                  return agents.add(request.body, request.key.id);
              }),
        Route("PATCH", "/api/v1/agents/{id}", Access::Admin, kAgentBody,
              [&agents](const ApiRequest &request) {
                  return agents.change(request.ids.at(0), request.body,
                                       request.key.id);
              }),
        Route("DELETE", "/api/v1/agents/{id}", Access::Admin, 0,
              [&agents, &jobs, &leases](const ApiRequest &request) {
                  // All in the main thread: nothing is started in between
                  if (jobs.usesAgent(request.ids.at(0)))
                      return apiError(409, "agent_in_use",
                                      "a job that runs has a port of it");
                  if (leases.usesAgent(request.ids.at(0)))
                      return apiError(409, "agent_in_use",
                                      "a port of it is leased: release it");
                  return agents.remove(request.ids.at(0), request.key.id);
              }),
        Route("GET", "/api/v1/agents/{id}/capabilities", Access::Viewer, 0,
              [&agents](const ApiRequest &request) {
                  return agents.capabilities(request.ids.at(0));
              }),
        Route("GET", "/api/v1/ports", Access::Viewer, 0,
              [&agents](const ApiRequest &request) {
                  if (!request.query.hasQueryItem("agent_id"))
                      return apiError(400, "bad_request",
                                      "agent_id is missing");
                  return agents.ports(request.query.queryItemValue(
                      "agent_id", QUrl::FullyDecoded));
              }),
        Route("POST", "/api/v1/ports/{id}/leases", Access::Operator, 0,
              [&leases](const ApiRequest &request) {
                  return leases.acquire(request.ids.at(0), request.query,
                                        request.key);
              }),
        Route("GET", "/api/v1/leases", Access::Viewer, 0,
              [&leases](const ApiRequest &) { return leases.list(); }),
        Route("DELETE", "/api/v1/leases/{id}", Access::Operator, 0,
              [&leases](const ApiRequest &request) {
                  return leases.release(request.ids.at(0), request.key);
              }),
        Route("GET", "/api/v1/health", Access::Public, 0,
              [](const ApiRequest &) {
                  return ApiReply{200, {{"ok", true}}};
              }),
        Route("GET", "/api/v1/openapi.json", Access::Viewer, 0,
              [](const ApiRequest &) {
                  QFile file(":/controller/openapi.json");
                  if (!file.open(QIODevice::ReadOnly))
                      throw std::runtime_error("openapi.json is not there");
                  return ApiReply{
                      200, QJsonDocument::fromJson(file.readAll()).object()};
              }),
    };
}

QString logAddress(const QHostAddress &address)
{
    bool isIPv4;
    const quint32 ipv4 = address.toIPv4Address(&isIPv4);
    return isIPv4 ? QHostAddress(ipv4).toString() : address.toString();
}

qint64 unsentBytes(const QTcpSocket *socket)
{
    qint64 unsent = socket->bytesToWrite();
    if (const auto *ssl = qobject_cast<const QSslSocket *>(socket))
        unsent += ssl->encryptedBytesToWrite();
    return unsent;
}

HttpApi::HttpApi(QList<Route> routes, const Store &store, AuditLog &log,
                 const Limits &limits)
    : routes_(std::move(routes)), store_(store), log_(log),
      limits_(withBodiesOf(routes_, limits))
{
    // HTTP/2 stays off: it takes ALPN in the TLS configuration, which has none
    QHttpServerConfiguration configuration;
    // Its limits of connections stay off: 6.12.1 never takes one that asked for
    // a WebSocket off its count, so anybody could take every place for good
    configuration.setRateLimitPerSecond(limits.requestsPerSecond);
    configuration.setKeepAliveTimeout(limits.idle);
    configuration.setMaximumUrlSize(limits.url);
    configuration.setMaximumTotalHeaderSize(limits.headers);
    configuration.setMaximumHeaderFieldSize(limits.headers);
    configuration.setMaximumBodySize(limits_.body);
    setConfiguration(configuration);
    clock_.start();

    connect(&everySecond_, &QTimer::timeout, this,
            [this] { log_.everySecond(); });
    addWebSocketUpgradeVerifier(this, [this](const QHttpServerRequest &request) {
        return upgrade(request);
    });
    connect(this, &QAbstractHttpServer::newWebSocketConnection, this,
            [this] { takeUpgraded(); });
}

HttpApi::~HttpApi()
{
    // What the log left out in the last minute is told before this
    if (started_)
        log_.append("closed", {{"version", QString(version)}});
}

bool HttpApi::listen(const QHostAddress &address, quint16 port,
                     const std::optional<QSslConfiguration> &tls,
                     QString *error)
{
    const auto watched = [this](QTcpSocket *socket) { return watch(socket); };
    QTcpServer *server;
    if (tls) {
        auto *ssl = new TlsServer(
            watched, [this](QSslSocket *socket) { admit(socket); });
        ssl->setSslConfiguration(*tls);
        ssl->setHandshakeTimeout(int(limits_.handshake.count()));
        server = ssl;
    } else {
        server = new WatchedServer<QTcpServer>(watched);
    }
    const auto failed = [server, error](const QString &why) {
        *error = why;
        delete server;
        return false;
    };
    if (!server->listen(address, port))
        return failed(server->errorString());
    // Nothing is served unless it can be written that it was
    QString why;
    if (!log_.append("opened", {{"version", QString(version)}}, &why))
        return failed("the audit log cannot be written: " + why);
    started_ = true;
    if (!bind(server))
        return failed("the server cannot be used");
    everySecond_.start(kEverySecondMs);
    return true;
}

quint16 HttpApi::port() const
{
    return serverPorts().value(0);
}

bool HttpApi::handleRequest(const QHttpServerRequest &request,
                            QHttpServerResponder &responder)
{
    // The request is whole: what its function takes does not count
    QTimer *deadline =
        deadlines_.value({request.remoteAddress(), request.remotePort()});
    bool more = false;
    if (deadline) {
        // What came of the next request together with this one. Said before the
        // answer is written, which may tell of it at once
        more = static_cast<QTcpSocket *>(deadline->parent())->bytesAvailable();
        deadline->stop();
        deadline->setProperty(kInRequest, false);
        deadline->setProperty(kMore, more);
    }

    QHttpHeaders headers = ownHeaders();
    const ApiReply reply = answer(request, headers);
    auto status = static_cast<QHttpServerResponder::StatusCode>(reply.status);
    if (request.method() == QHttpServerRequest::Method::Head
            || reply.status == 204) {    // neither has a body
        responder.write(headers, status);
    } else {
        headers.append(QHttpHeaders::WellKnownHeader::ContentType,
                       "application/json");
        QByteArray body =
            QJsonDocument(reply.body).toJson(QJsonDocument::Compact);
        if (body.size() > kMaxAnswerBytes) {
            const ApiReply over = apiError(500, "answer_too_large",
                                           "the answer is too large to be sent");
            status =
                static_cast<QHttpServerResponder::StatusCode>(over.status);
            body = QJsonDocument(over.body).toJson(QJsonDocument::Compact);
        }
        responder.write(body, headers, status);
    }
    // From now, for what waits or for the next one: no readyRead() may tell of
    // it, nor bytesWritten() if the client does not read
    if (deadline)
        arm(deadline, more, more ? limits_.request : limits_.idle);
    return true;
}

// handleRequest() takes every request and upgrade() every WebSocket: should Qt
// send something here, it goes through the same table
void HttpApi::missingHandler(const QHttpServerRequest &request,
                             QHttpServerResponder &responder)
{
    handleRequest(request, responder);
}

// The answer to who has no valid key, and its note in the log
ApiReply HttpApi::noKey(const KeyCheck &check, const QHostAddress &client,
                        QHttpHeaders &headers)
{
    QJsonObject fields{{"reason", check.reason},
                       {"client", logAddress(client)}};
    if (!check.id.isEmpty())
        fields.insert("id", check.id);
    // With no 'from': all share one count
    log_.appendLimited("auth_failed", fields);
    headers.append(QHttpHeaders::WellKnownHeader::WWWAuthenticate, "Bearer");
    return apiError(401, "unauthorized", "a valid key is needed");
}

// A large body is waited for only with a key, looked at before Qt HTTP Server
// holds any of it; answer() still decides who gets to a function. false: it is
// answered, and nothing more is to be taken from the connection
bool HttpApi::holdBody(QTcpSocket *socket, const QByteArray &head)
{
    const auto check = checkKey(store_, headersOf(head, "authorization"),
                                QDateTime::currentSecsSinceEpoch());
    if (check && check->key) {
        socket->setReadBufferSize(mostOfHead(limits_) + limits_.body);
        return true;
    }
    QHttpHeaders headers = ownHeaders();
    const ApiReply reply = check
        ? noKey(*check, socket->peerAddress(), headers) : notServed();
    answerInItsPlace(socket, reply, headers);
    return false;
}

HttpApi::Found HttpApi::find(const QHttpServerRequest &request) const
{
    const QByteArray method = nameOf(request.method());
    const auto segments = segmentsOf(request.url());
    Found found;
    for (const Route &candidate : routes_) {
        QStringList ids;
        if (!segments || !matches(candidate.pattern, *segments, &ids))
            continue;
        found.allowed.append(candidate.method);
        if (candidate.method == method) {
            found.route = &candidate;
            found.ids = ids;
        }
    }
    return found;
}

// The one place that decides who gets to a function
ApiReply HttpApi::answer(const QHttpServerRequest &request,
                         QHttpHeaders &headers, QString *upgradeKey)
{
    const QByteArray method = nameOf(request.method());
    const auto [route, ids, allowed] = find(request);
    if (allowed.isEmpty())
        return apiError(404, "not_found", "there is no such route");
    if (!route) {
        headers.append(QHttpHeaders::WellKnownHeader::Allow,
                       allowed.join(", "));
        return apiError(405, "method_not_allowed",
                        "the route does not take that method");
    }

    ApiRequest apiRequest{ids, request.body(), request.query(), {},
                          request.headers().values("Idempotency-Key")};
    if (route->access != Access::Public) {
        const auto check = checkKey(
            store_,
            request.headers().values(
                QHttpHeaders::WellKnownHeader::Authorization),
            QDateTime::currentSecsSinceEpoch());
        if (!check)
            return notServed();
        if (!check->key)
            return noKey(*check, request.remoteAddress(), headers);
        // Viewer is 0 in Role and 1 in Access
        if (int(check->key->role) + 1 < int(route->access))
            return apiError(403, "forbidden", "the key may not do that");
        apiRequest.key = *check->key;
    }
    if (apiRequest.body.size() > route->maxBody)
        return apiError(413, "too_large", "the body is too large");

    const auto run = [&, route = route]() -> ApiReply {
        try {
            ApiReply reply = route->handler(apiRequest);
            if (reply.retryAfterSec)
                headers.append(QHttpHeaders::WellKnownHeader::RetryAfter,
                               QByteArray::number(reply.retryAfterSec));
            return reply;
        } catch (const std::exception &exception) {
            fprintf(stderr, "ostinato-controller: %s %s: %s\n",
                    method.constData(), qPrintable(route->pattern),
                    exception.what());
        } catch (...) {
            fprintf(stderr, "ostinato-controller: %s %s: it failed\n",
                    method.constData(), qPrintable(route->pattern));
        }
        fflush(stderr);
        return notServed();
    };
    if (!route->checks) {
        const ApiReply reply = run();
        if (!route->live || reply.status != 200)
            return reply;
        if (upgradeKey) {
            *upgradeKey = apiRequest.key.id;
            return reply;
        }
        headers.append(QHttpHeaders::WellKnownHeader::Upgrade, "websocket");
        return apiError(426, "upgrade_required", "the route is a WebSocket");
    }

    // Checks take long in the thread that does everything, a stop too: each key
    // has a credit of time for them, and is refused while it is below zero
    qint64 &whole = creditWhole_[apiRequest.key.id];
    const qint64 start = clock_.nsecsElapsed();
    const qint64 wait = whole - start - kCreditShare
        * std::chrono::nanoseconds(limits_.checkCredit).count();
    if (wait > 0) {
        headers.append(QHttpHeaders::WellKnownHeader::RetryAfter,
                       QByteArray::number((wait + 999999999) / 1000000000));
        return apiError(429, "check_later",
                        "the key has to wait for its next check");
    }
    const ApiReply reply = run();
    whole = std::max(whole, start)
        + kCreditShare * (clock_.nsecsElapsed() - start);
    return reply;
}

// A WebSocket keeps its place for hours. Of those of an address, half are for
// its other requests: behind a proxy, who watches would keep out who stops
bool HttpApi::leavesPlaces(const QHostAddress &address) const
{
    if (!limits_.connectionsPerAddress)
        return true;
    quint32 taken = 0;
    for (const auto &[peer, deadline] : deadlines_.asKeyValueRange())
        taken += peer.first == address && deadline
            && deadline->property(kRoute).isValid()
            && static_cast<QTcpSocket *>(deadline->parent())->state()
                   != QAbstractSocket::UnconnectedState;
    return taken < limits_.connectionsPerAddress / 2;
}

// A request for a WebSocket. A denial takes no header and no body, and writes
// its text in the first line as it is: only a code of ours goes there
QHttpServerWebSocketUpgradeResponse HttpApi::upgrade(
    const QHttpServerRequest &request)
{
    QTimer *deadline =
        deadlines_.value({request.remoteAddress(), request.remotePort()});
    if (!deadline)
        return QHttpServerWebSocketUpgradeResponse::deny(500, "internal");

    int status = 400;
    QByteArray code = "bad_request";
    const Found found = find(request);
    if (found.route && found.route->live) {
        QHttpHeaders headers;
        QString key;
        ApiReply reply = answer(request, headers, &key);
        if (reply.status == 200 && !leavesPlaces(request.remoteAddress()))
            reply = apiError(429, "too_many_listeners",
                             "too many are watching from that address");
        if (reply.status == 200) {
            const int route = int(found.route - routes_.constData());
            deadline->setProperty(kRoute, route);
            deadline->setProperty(kId, found.ids.value(0));
            deadline->setProperty(kKeyId, key);
            // Until the WebSocket is there it is a request, with its time
            arm(deadline, true, limits_.request);
            return QHttpServerWebSocketUpgradeResponse::accept();
        }
        status = reply.status;
        code = reply.body.value("error").toObject().value("code").toString()
                   .toLatin1();
    }
    // Qt HTTP Server 6.12.1 leaves the connection of a denial open, and would
    // take what follows, frames of a WebSocket, for another request. It is
    // closed once the answer is written, which is after this returns
    deadline->setProperty(kRefused, true);
    arm(deadline, false, limits_.idle);
    QTimer::singleShot(kLingerMs,
                       static_cast<QTcpSocket *>(deadline->parent()),
                       &QTcpSocket::disconnectFromHost);
    return QHttpServerWebSocketUpgradeResponse::deny(status, code);
}

// The WebSockets that are made: a turn of the loop after they are accepted, when
// Qt has taken from the socket what watch() had connected to it
void HttpApi::takeUpgraded()
{
    while (auto socket = nextPendingWebSocketConnection()) {
        QTimer *deadline = deadlines_.value(
            {socket->peerAddress(), socket->peerPort()});
        if (!deadline || !deadline->property(kRoute).isValid())
            continue;           // dropped
        deadline->stop();       // not deleted: watch() counts places with it
        const Route &route = routes_.at(deadline->property(kRoute).toInt());
        try {
            route.live(std::move(socket),
                       static_cast<QTcpSocket *>(deadline->parent()),
                       deadline->property(kId).toString(),
                       deadline->property(kKeyId).toString());
        } catch (const std::exception &exception) {
            fprintf(stderr, "ostinato-controller: %s: %s\n",
                    qPrintable(route.pattern), exception.what());
            fflush(stderr);
        } catch (...) {
            fprintf(stderr, "ostinato-controller: %s: it failed\n",
                    qPrintable(route.pattern));
            fflush(stderr);
        }
    }
}

// Qt HTTP Server has no time limit for a request that arrives drop by drop, and
// it looks at its limit of an idle connection only every 5 s: each connection
// has one deadline, for the request that is coming or for the next one. false:
// there is no room for it
bool HttpApi::watch(QTcpSocket *socket)
{
    const QHostAddress address = socket->peerAddress();
    deadlines_.removeIf([](auto entry) {
        const QTimer *deadline = entry.value();
        return !deadline || static_cast<QTcpSocket *>(deadline->parent())
                                ->state() == QAbstractSocket::UnconnectedState;
    });
    const auto same = std::count_if(
        deadlines_.keyBegin(), deadlines_.keyEnd(),
        [&address](const Peer &peer) { return peer.first == address; });
    if (isFull(limits_, deadlines_.size(), same)) {
        connect(socket, &QTcpSocket::disconnected,
                socket, &QObject::deleteLater);
        // At once, or those that come fast would pile up
        writeRefusal(socket, 429);
        socket->disconnectFromHost();
        if (socket->state() == QAbstractSocket::UnconnectedState)
            socket->deleteLater();      // it had gone already
        return false;
    }

    // What is read ahead of being taken, or requests sent one after the other
    // pile up in memory. Qt HTTP Server waits for all the body, so a whole
    // request has to fit: holdBody() makes room for a large one
    const qint64 atFirst = mostOfHead(limits_) + kBodyWithoutKey;
    socket->setReadBufferSize(atFirst);
    auto *deadline = new QTimer(socket);
    deadline->setSingleShot(true);
    // Started by the first byte of a request and by no other: a byte now and
    // then does not put it off
    const auto incoming = [this, socket, deadline, atFirst] {
        // Looked at here, before Qt HTTP Server takes each request: what it
        // answers by itself (429) never gets to handleRequest()
        if (doesNotRead(socket)) {
            socket->abort();
            return;
        }
        if (deadline->property(kRefused).toBool()) {
            discard(socket);
            return;
        }
        // Out of a transaction, what is held begins a request
        if (!socket->isTransactionStarted()) {
            deadline->setProperty(kHeadSeen, false);
            socket->setReadBufferSize(atFirst);
        }
        // Qt HTTP Server wakes it after an answer too, with nothing to read
        if (!socket->bytesAvailable())
            return;
        // The head is looked at until its end, before Qt HTTP Server gets to
        // the body
        if (!deadline->property(kHeadSeen).toBool()) {
            const qint64 most = mostOfHead(limits_);
            const QByteArray start = startOfRequest(socket, most);
            QByteArray head;
            if (const int status =
                    refusalOf(start, start.size() == most, &head)) {
                deadline->setProperty(kRefused, true);
                refuse(socket, status);
                return;
            }
            deadline->setProperty(kHeadSeen, !head.isEmpty());
            if (saysLargeBody(head) && !holdBody(socket, head)) {
                // It keeps the time of its request: the answer going out does
                // not put it off
                deadline->setProperty(kRefused, true);
                deadline->setProperty(kMore, true);
                discard(socket);
            }
        }
        if (!deadline->property(kInRequest).toBool())
            arm(deadline, true, limits_.request);
    };
    connect(socket, &QTcpSocket::readyRead, deadline, incoming);
    // An answer goes out: now it is the next request that is waited for
    connect(socket, &QTcpSocket::bytesWritten, deadline, [this, deadline] {
        if (!deadline->property(kMore).toBool())
            arm(deadline, false, limits_.idle);
    });
    connect(deadline, &QTimer::timeout, socket, &QTcpSocket::abort);
    arm(deadline, false, limits_.idle);
    incoming();     // what may have come before this
    deadlines_.insert({address, socket->peerPort()}, deadline);
    return true;
}

// Handshakes are not among the connections of watch(): they have their own limits
void HttpApi::admit(QSslSocket *socket)
{
    const QHostAddress address = socket->peerAddress();
    const auto same =
        std::count(handshakes_.cbegin(), handshakes_.cend(), address);
    if (isFull(limits_, handshakes_.size(), same)) {
        socket->abort();
        socket->deleteLater();
        return;
    }
    handshakes_.insert(socket, address);
    const auto over = [this, socket] { handshakes_.remove(socket); };
    connect(socket, &QSslSocket::disconnected, this, over);
    const auto gone = connect(socket, &QObject::destroyed, this, over);
    connect(socket, &QSslSocket::encrypted, this, [over, gone] {
        over();
        disconnect(gone);   // or Qt complains if it makes a WebSocket of it
    });
}
