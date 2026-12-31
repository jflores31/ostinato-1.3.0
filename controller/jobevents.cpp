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

#include "jobevents.h"

#include "apikeys.h"
#include "httpapi.h"

#include <QJsonDocument>
#include <QSslSocket>

#include <algorithm>
#include <cstdio>

namespace {

constexpr int kMaxMessage = 1024;           // of a client: it has nothing to say
constexpr int kReadBuffer = 8 * 1024;       // a turn of the loop takes no more
constexpr qint64 kMaxUnsent = 4 * 1024 * 1024;  // only a flood of pings gets here

QByteArray compact(const QJsonObject &object)
{
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

QByteArray message(const QDateTime &time, const char *type,
                   const QJsonObject &data)
{
    return compact({{"time", time.toUTC().toString(Qt::ISODateWithMs)},
                    {"type", type},
                    {"data", data}});
}

bool letsIn(const QList<ApiKey> &keys, const QString &id, qint64 now)
{
    return std::any_of(keys.cbegin(), keys.cend(), [&](const ApiKey &key) {
        return key.id == id && !whyNotValid(key, now);
    });
}

} // namespace

JobEvents::JobEvents(const Store &store, const EventLimits &limits)
    : store_(store), limits_(limits)
{
    connect(&timer_, &QTimer::timeout, this, [this] { tick(); });
}

JobEvents::~JobEvents()
{
    // Nothing of a socket calls back while they go
    for (const auto &[socket, listener] : listeners_) {
        socket->disconnect(this);
        disconnect(listener.reading);
    }
}

bool JobEvents::isFull() const
{
    return int(listeners_.size()) >= limits_.listeners;
}

bool JobEvents::hasListeners(const QString &job) const
{
    return std::any_of(listeners_.cbegin(), listeners_.cend(),
        [&job](const auto &entry) {
            return entry.second.job == job && !entry.second.closing;
        });
}

void JobEvents::add(std::unique_ptr<QWebSocket> socket, QTcpSocket *tcp,
                    const QString &job, const QString &key)
{
    // Gone before it got here: its signals have been and will not come again
    if (!tcp || socket->state() != QAbstractSocket::ConnectedState)
        return;
    QWebSocket *added = socket.release();
    added->setParent(this);
    added->setMaxAllowedIncomingFrameSize(kMaxMessage);
    added->setMaxAllowedIncomingMessageSize(kMaxMessage);
    tcp->setReadBufferSize(kReadBuffer);
    Listener &listener =
        listeners_.emplace(added, Listener{tcp, job, key}).first->second;
    connect(added, &QWebSocket::disconnected, this,
            [this, added] { drop(added); });
    connect(added, &QWebSocket::pong, this, [this, added] {
        const auto found = listeners_.find(added);
        if (found != listeners_.end())
            found->second.unanswered = 0;
    });
    // Connected after that of Qt, which has just answered the pings that came
    listener.reading =
        connect(tcp, &QTcpSocket::readyRead, this, [this, added, tcp] {
            if (unsentBytes(tcp) > kMaxUnsent)
                drop(added);
            // With TLS, what does not fit in the room to read is decrypted only
            // when more than there is is asked for, and QWebSocket never does
            else if (qobject_cast<QSslSocket *>(tcp) && tcp->isOpen())
                tcp->peek(tcp->bytesAvailable() + 1);
        });
    if (!timer_.isActive())
        timer_.start(limits_.tickMs);
}

void JobEvents::sendState(const QString &job, const QJsonObject &data)
{
    const QByteArray state = compact(data);
    const QString text = QString::fromUtf8(
        message(QDateTime::currentDateTimeUtc(), "state", data));
    for (auto it = listeners_.begin(); it != listeners_.end();) {
        auto &[key, listener] = *it++;      // what follows may take it out
        QWebSocket *socket = key;
        if (listener.job != job || listener.closing || listener.state == state)
            continue;
        listener.state = state;
        socket->sendTextMessage(text);
        socket->flush();    // or the counters that follow find it still unsent
    }
}

void JobEvents::sendStats(const QString &job, const QJsonValue &ports,
                          const QDateTime &at)
{
    QString text;
    for (auto it = listeners_.begin(); it != listeners_.end();) {
        auto &[socket, listener] = *it++;   // what follows may take it out
        // Who has not read what went before gets none: the next ones say more
        if (listener.job != job || listener.closing || listener.statsAt == at
                || !listener.tcp || unsentBytes(listener.tcp) > 0)
            continue;
        if (text.isEmpty()) {
            const QByteArray bytes = message(at, "stats", {{"ports", ports}});
            if (bytes.size() > kMaxAnswerBytes)
                return;
            text = QString::fromUtf8(bytes);
        }
        listener.statsAt = at;
        socket->sendTextMessage(text);
    }
}

void JobEvents::close(const QString &job, const QString &why)
{
    for (auto it = listeners_.begin(); it != listeners_.end();) {
        auto &[socket, listener] = *it++;   // what follows may take it out
        if (listener.job == job && !listener.closing)
            finish(socket, listener, QWebSocketProtocol::CloseCodeNormal, why);
    }
}

// No loop may run after it: what is written leaves now, if it can
void JobEvents::closeAll()
{
    for (auto it = listeners_.begin(); it != listeners_.end();) {
        auto &[key, listener] = *it++;      // what follows may take it out
        QWebSocket *socket = key;
        if (!listener.tcp)
            continue;
        if (!listener.closing)
            finish(socket, listener, QWebSocketProtocol::CloseCodeGoingAway,
                   "closing");
        socket->flush();    // still there if it has been dropped: deleteLater()
    }
}

void JobEvents::tick()
{
    QString error;
    const auto keys = listKeys(store_, &error);
    if (!keys) {
        fprintf(stderr, "ostinato-controller: %s\n", qPrintable(error));
        fflush(stderr);
    }
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    for (auto it = listeners_.begin(); it != listeners_.end();) {
        auto &[socket, listener] = *it++;   // what follows may take it out
        // Also a close that Qt has begun, or a connection that is gone
        if (listener.closing
                || socket->state() != QAbstractSocket::ConnectedState) {
            if (++listener.closing > limits_.closeTicks)
                drop(socket);
        } else if (!keys) {
            finish(socket, listener,
                   QWebSocketProtocol::CloseCodeBadOperation, "internal");
        } else if (!letsIn(*keys, listener.key, now)) {
            finish(socket, listener,
                   QWebSocketProtocol::CloseCodePolicyViolated,
                   "key_not_valid");
        } else if (++listener.ticks >= limits_.pingTicks) {
            listener.ticks = 0;
            if (listener.unanswered >= 2) {
                drop(socket);
            } else {
                ++listener.unanswered;
                socket->ping();
            }
        }
    }
    if (listeners_.empty())
        timer_.stop();
}

void JobEvents::finish(QWebSocket *socket, Listener &listener,
                       QWebSocketProtocol::CloseCode code, const QString &why)
{
    listener.closing = 1;   // before: close() may take it out at once
    socket->close(code, why);
}

void JobEvents::drop(QWebSocket *socket)
{
    const auto found = listeners_.find(socket);
    if (found == listeners_.end())
        return;
    disconnect(found->second.reading);
    listeners_.erase(found);
    socket->disconnect(this);
    socket->abort();
    socket->deleteLater();  // we may be inside one of its signals
}
