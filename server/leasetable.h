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

#ifndef _SERVER_LEASE_TABLE_H
#define _SERVER_LEASE_TABLE_H

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QMutex>
#include <QSet>
#include <QString>

#include <functional>
#include <optional>

// Port reservations of drone (ADR-0006, decision 2). Thread safe; it takes no
// port lock (lock order: the port's first, then this one). A connection 0 is
// not known: it never owns a lease.
class LeaseTable
{
public:
    static constexpr int kMinTtlMs = 5000, kMaxTtlMs = 300000,
                         kDefaultTtlMs = 30000;

    // nowMs: a monotonic clock in ms; {}: QElapsedTimer
    explicit LeaseTable(std::function<qint64()> nowMs = {});

    struct Grant {
        QByteArray id;
        int ttlMs = 0;
        QList<int> ports;
        QString code, error;    // code empty: granted
        QString owner;          // as the table keeps it
    };
    // All the ports or none. The caller checks that they exist, and either
    // confirms the lease or releases it: what the connection had lost stays
    // lost until then
    Grant acquire(const QList<int> &ports, const QString &owner, int ttlMs,
                  quint64 connection);
    void confirm(const QByteArray &id);
    // The lease moves to this connection
    Grant renew(const QByteArray &id, int ttlMs, quint64 connection);
    struct Broken { QString owner; QList<int> ports; };
    // released, if the lease was there: what it was
    bool release(const QByteArray &id, Broken *released = nullptr);

    enum class Access { Free, Owner, Leased, Lost };
    Access access(int port, quint64 connection) const;

    void callStarted(quint64 connection);   // its leases do not expire while
    void callEnded(quint64 connection);     // it runs; then the term restarts
    // Forgets what it had lost; its leases go on until they expire
    void connectionClosed(quint64 connection);

    // A broken lease: its ports are to be stopped.
    // Nobody gets their ports until stopped()
    QList<Broken> takeExpired();
    // Same, breaking the whole lease of each one
    QList<Broken> takeAway(const QList<int> &ports);
    void stopped(const QList<int> &ports);

    struct Holder { QString owner; int ttlMs = 0; };
    std::optional<Holder> holder(int port) const;

private:
    struct Lease {
        QString owner;
        int ttlMs = 0;
        quint64 connection = 0; // 0: its connection closed
        QList<int> ports;
        qint64 deadline = 0;
    };

    // All of these with mutex_ locked
    const Lease *leaseOf(int port) const;
    Broken breakLease(const Lease &lease);
    void forgetLost(quint64 connection, const QList<int> &ports);

    std::function<qint64()> nowMs_;
    mutable QMutex mutex_;
    QHash<QByteArray, Lease> leases_;           // by id
    QSet<int> stopping_;
    QHash<quint64, QSet<int>> lost_;            // by connection
    QHash<quint64, int> calls_;                 // in progress, by connection
};

#endif
