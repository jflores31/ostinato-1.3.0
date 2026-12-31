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

#ifndef _CONTROLLER_JOB_EVENTS_H
#define _CONTROLLER_JOB_EVENTS_H

// Those who watch a job over WebSocket. Nothing of what one does waits for
// another, or for the caller

#include <QDateTime>
#include <QJsonObject>
#include <QJsonValue>
#include <QObject>
#include <QPointer>
#include <QTcpSocket>
#include <QTimer>
#include <QWebSocket>

#include <map>
#include <memory>

class Store;

struct EventLimits
{
    int listeners = 32;
    // The times are counted in ticks, not with a clock: a thread that was busy
    // has made one, however long it was, and has not read the answers yet
    int tickMs = 1000;
    int pingTicks = 15;     // cut instead of a third one with two unanswered
    int closeTicks = 5;     // to answer a close
};

class JobEvents : public QObject
{
public:
    // 'store' has to outlive it
    explicit JobEvents(const Store &store, const EventLimits &limits = {});
    ~JobEvents() override;

    bool isFull() const;
    bool hasListeners(const QString &job) const;    // or nothing is serialized
    // 'tcp' is the socket inside 'socket'; 'key': the id of the one it came with
    void add(std::unique_ptr<QWebSocket> socket, QTcpSocket *tcp,
             const QString &job, const QString &key);
    void sendState(const QString &job, const QJsonObject &data);
    void sendStats(const QString &job, const QJsonValue &ports,
                   const QDateTime &at);
    void close(const QString &job, const QString &why);     // 1000
    void closeAll();                                        // 1001

private:
    struct Listener
    {
        QPointer<QTcpSocket> tcp;   // null if its server took it with it
        QString job;
        QString key;
        QByteArray state;       // the last one sent
        QDateTime statsAt;      // of the last counters sent
        int ticks = 0;          // since the last ping was due
        int unanswered = 0;     // pings
        int closing = 0;        // 0: it is not; else 1 and the ticks since
        // Of the readyRead of 'tcp', undone without touching it: a drop may come
        // from its destructor, when it is not a QTcpSocket any more
        QMetaObject::Connection reading;
    };

    void tick();
    void finish(QWebSocket *socket, Listener &listener,
                QWebSocketProtocol::CloseCode code, const QString &why);
    void drop(QWebSocket *socket);

    const Store &store_;
    const EventLimits limits_;
    QTimer timer_;
    std::map<QWebSocket *, Listener> listeners_;    // the sockets are children
};

#endif
