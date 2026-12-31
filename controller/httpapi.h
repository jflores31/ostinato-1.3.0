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

#ifndef _CONTROLLER_HTTP_API_H
#define _CONTROLLER_HTTP_API_H

// The REST API: one table of routes and one place that gives a request to them

#include "apikeys.h"
#include "settings.h"

#include <QAbstractHttpServer>
#include <QElapsedTimer>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QPointer>
#include <QStringList>
#include <QTimer>
#include <QUrlQuery>

#include <functional>
#include <memory>
#include <utility>

class QHttpHeaders;
class QHttpServerWebSocketUpgradeResponse;
class QSslSocket;
class QTcpSocket;
class QWebSocket;

// Who may use a route
enum class Access { Public, Viewer, Operator, Admin };

// A larger answer is a 500 that says so
constexpr qsizetype kMaxAnswerBytes = 768 * 1024;

struct ApiRequest
{
    QStringList ids;        // of the {...} of the pattern, in order
    QByteArray body;
    QUrlQuery query;
    ApiKey key;             // empty if the route is public
    QList<QByteArray> idempotencyKeys;  // of each Idempotency-Key header
};

struct ApiReply
{
    int status = 200;
    QJsonObject body;
    int retryAfterSec = 0;  // 0: no Retry-After
};

// What a route that is a WebSocket gives one to. 'tcp': the socket inside it;
// 'id': the {id} of the route; 'key': the id of the one it came with
using LiveHandler = std::function<void(std::unique_ptr<QWebSocket>,
    QTcpSocket *, const QString &id, const QString &key)>;

struct Route
{
    // No default: a route without an access does not compile
    Route(QByteArray method, QString pattern, Access access, qint64 maxBody,
          std::function<ApiReply(const ApiRequest &)> handler,
          bool checks = false, LiveHandler live = {})
        : method(std::move(method)), pattern(std::move(pattern)),
          access(access), maxBody(maxBody), handler(std::move(handler)),
          checks(checks), live(std::move(live))
    {
    }

    QByteArray method;
    QString pattern;
    Access access;
    qint64 maxBody;
    std::function<ApiReply(const ApiRequest &)> handler;
    bool checks;    // a scenario: it takes of the credit of the key
    LiveHandler live;   // only a WebSocket gets through, if 'handler' says 200
};

// The answer to a request that is refused or fails
ApiReply apiError(int status, const char *code, const char *message,
                  const QJsonArray &issues = {});

class AgentRegistry;
class JobManager;
class LeaseManager;

// The routes of the Controller. What they are given has to outlive them
QList<Route> apiRoutes(AgentRegistry &agents, JobManager &jobs,
                       LeaseManager &leases);

// An address as the log has it: an IPv4 one inside IPv6 is written as IPv4
QString logAddress(const QHostAddress &address);

// What was written and has not left: with TLS, also what is encrypted by now
qint64 unsentBytes(const QTcpSocket *socket);

class HttpApi : public QAbstractHttpServer
{
public:
    // 'store' and 'log' (open) have to outlive it
    HttpApi(QList<Route> routes, const Store &store, AuditLog &log,
            const Limits &limits);
    ~HttpApi() override;

    bool listen(const QHostAddress &address, quint16 port,
                const std::optional<QSslConfiguration> &tls, QString *error);
    quint16 port() const;

protected:
    bool handleRequest(const QHttpServerRequest &request,
                       QHttpServerResponder &responder) override;
    void missingHandler(const QHttpServerRequest &request,
                        QHttpServerResponder &responder) override;

private:
    using Peer = std::pair<QHostAddress, quint16>;

    struct Found
    {
        const Route *route = nullptr;   // of that method and that address
        QStringList ids;
        QByteArrayList allowed;         // the methods of the address
    };
    Found find(const QHttpServerRequest &request) const;
    // 'upgradeKey': null unless a WebSocket is asked for, and then where the
    // id of the key that asks goes
    ApiReply answer(const QHttpServerRequest &request, QHttpHeaders &headers,
                    QString *upgradeKey = nullptr);
    bool leavesPlaces(const QHostAddress &address) const;
    QHttpServerWebSocketUpgradeResponse upgrade(
        const QHttpServerRequest &request);
    void takeUpgraded();
    ApiReply noKey(const KeyCheck &check, const QHostAddress &client,
                   QHttpHeaders &headers);
    bool holdBody(QTcpSocket *socket, const QByteArray &head);
    bool watch(QTcpSocket *socket);
    void admit(QSslSocket *socket);

    const QList<Route> routes_;
    const Store &store_;
    AuditLog &log_;
    const Limits limits_;
    QTimer everySecond_;
    QHash<Peer, QPointer<QTimer>> deadlines_;   // of each connection
    QHash<QSslSocket *, QHostAddress> handshakes_;  // TLS ones in progress
    // By the id of a key, when its credit for checks is whole again, in ns of
    // 'clock_'
    QHash<QString, qint64> creditWhole_;
    QElapsedTimer clock_;
    bool started_ = false;
};

#endif
