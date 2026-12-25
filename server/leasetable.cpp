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

#include "leasetable.h"

#include <QElapsedTimer>
#include <QRandomGenerator>

namespace {

constexpr int kMaxOwnerLength = 64;     // code points: no pair is split

int boundedTtl(int ttlMs)
{
    if (ttlMs <= 0)     // not given
        return LeaseTable::kDefaultTtlMs;
    return qBound(LeaseTable::kMinTtlMs, ttlMs, LeaseTable::kMaxTtlMs);
}

// The owner is shown to other users and written to logs
QString cleanedOwner(const QString &owner)
{
    QString kept;
    int length = 0;
    // By code point: there are format characters outside the BMP
    for (const auto c : owner.toUcs4()) {
        switch (QChar::category(char32_t(c))) {
        case QChar::Other_Control:
        case QChar::Other_Format:
        case QChar::Separator_Line:
        case QChar::Separator_Paragraph:
            continue;
        default:
            break;
        }
        kept += QStringView(QChar::fromUcs4(char32_t(c)));
        if (++length == kMaxOwnerLength)
            break;
    }
    return kept.isEmpty() ? QStringLiteral("unnamed") : kept;
}

} // namespace

LeaseTable::LeaseTable(std::function<qint64()> nowMs)
    : nowMs_(std::move(nowMs))
{
    if (!nowMs_) {
        QElapsedTimer timer;
        timer.start();
        nowMs_ = [timer]() { return timer.elapsed(); };
    }
}

LeaseTable::Grant LeaseTable::acquire(const QList<int> &ports,
                                      const QString &owner, int ttlMs,
                                      quint64 connection)
{
    const auto refused = [](const char *code, const QString &error) {
        return Grant{{}, 0, {}, QString::fromLatin1(code), error, {}};
    };

    Grant grant;
    for (int port : ports) {
        if (port < 0)
            return refused("invalid_request",
                           QString("Port %1: no such port").arg(port));
        if (!grant.ports.contains(port))
            grant.ports.append(port);
    }
    if (grant.ports.isEmpty())
        return refused("invalid_request", QStringLiteral("no port to lease"));

    QMutexLocker lock(&mutex_);
    for (int port : std::as_const(grant.ports)) {
        if (const Lease *lease = leaseOf(port))
            return refused("port_leased", QString("Port %1: leased by \"%2\"")
                                              .arg(port).arg(lease->owner));
        if (stopping_.contains(port))
            return refused("port_leased",
                    QString("Port %1: being stopped after its lease")
                        .arg(port));
    }

    quint32 words[4];
    QRandomGenerator::system()->fillRange(words);
    grant.id = QByteArray(reinterpret_cast<const char *>(words),
                          sizeof(words));
    grant.ttlMs = boundedTtl(ttlMs);
    grant.owner = cleanedOwner(owner);
    leases_.insert(grant.id, {grant.owner, grant.ttlMs, connection,
                              grant.ports, nowMs_() + grant.ttlMs});
    return grant;
}

void LeaseTable::confirm(const QByteArray &id)
{
    QMutexLocker lock(&mutex_);
    const auto it = leases_.constFind(id);
    if (it != leases_.cend())   // not taken away meanwhile
        forgetLost(it->connection, it->ports);
}

LeaseTable::Grant LeaseTable::renew(const QByteArray &id, int ttlMs,
                                    quint64 connection)
{
    QMutexLocker lock(&mutex_);
    const auto it = leases_.find(id);
    if (it == leases_.end())
        return Grant{{}, 0, {}, QStringLiteral("lease_expired"),
                     QStringLiteral("the lease expired or does not exist"),
                     {}};

    it->ttlMs = boundedTtl(ttlMs);
    it->connection = connection;
    it->deadline = nowMs_() + it->ttlMs;
    forgetLost(connection, it->ports);
    return Grant{id, it->ttlMs, it->ports, {}, {}, it->owner};
}

bool LeaseTable::release(const QByteArray &id, Broken *released)
{
    QMutexLocker lock(&mutex_);
    const auto it = leases_.constFind(id);
    if (it == leases_.cend())
        return false;
    if (released)
        *released = {it->owner, it->ports};
    leases_.erase(it);
    return true;
}

LeaseTable::Access LeaseTable::access(int port, quint64 connection) const
{
    QMutexLocker lock(&mutex_);
    const Lease *lease = leaseOf(port);
    if (lease && connection && lease->connection == connection)
        return Access::Owner;
    if (lost_.value(connection).contains(port))
        return Access::Lost;
    return lease || stopping_.contains(port) ? Access::Leased : Access::Free;
}

void LeaseTable::callStarted(quint64 connection)
{
    QMutexLocker lock(&mutex_);
    if (connection)
        calls_[connection]++;
}

void LeaseTable::callEnded(quint64 connection)
{
    QMutexLocker lock(&mutex_);
    const auto it = calls_.find(connection);
    if (it == calls_.end() || --it.value() > 0)
        return;
    calls_.erase(it);

    const qint64 now = nowMs_();
    for (Lease &lease : leases_)
        if (lease.connection == connection)
            lease.deadline = now + lease.ttlMs;
}

void LeaseTable::connectionClosed(quint64 connection)
{
    QMutexLocker lock(&mutex_);
    calls_.remove(connection);
    lost_.remove(connection);
    for (Lease &lease : leases_)
        if (lease.connection == connection)
            lease.connection = 0;
}

QList<LeaseTable::Broken> LeaseTable::takeExpired()
{
    QMutexLocker lock(&mutex_);
    const qint64 now = nowMs_();
    QList<Broken> broken;
    for (auto it = leases_.begin(); it != leases_.end(); ) {
        if (now < it->deadline || calls_.contains(it->connection)) {
            ++it;
            continue;
        }
        broken.append(breakLease(*it));
        it = leases_.erase(it);
    }
    return broken;
}

QList<LeaseTable::Broken> LeaseTable::takeAway(const QList<int> &ports)
{
    QMutexLocker lock(&mutex_);
    QList<Broken> taken;
    for (int port : ports) {
        for (auto it = leases_.begin(); it != leases_.end(); ++it) {
            if (it->ports.contains(port)) {
                taken.append(breakLease(*it));
                leases_.erase(it);
                break;
            }
        }
    }
    return taken;
}

void LeaseTable::stopped(const QList<int> &ports)
{
    QMutexLocker lock(&mutex_);
    for (int port : ports)
        stopping_.remove(port);
}

std::optional<LeaseTable::Holder> LeaseTable::holder(int port) const
{
    QMutexLocker lock(&mutex_);
    const Lease *lease = leaseOf(port);
    if (!lease)
        return std::nullopt;
    return Holder{lease->owner, lease->ttlMs};
}

const LeaseTable::Lease *LeaseTable::leaseOf(int port) const
{
    // A lease has at least a port of its own: never more of them than ports
    for (const Lease &lease : leases_)
        if (lease.ports.contains(port))
            return &lease;
    return nullptr;
}

LeaseTable::Broken LeaseTable::breakLease(const Lease &lease)
{
    for (int port : lease.ports) {
        stopping_.insert(port);
        if (lease.connection)
            lost_[lease.connection].insert(port);
    }
    return {lease.owner, lease.ports};
}

void LeaseTable::forgetLost(quint64 connection, const QList<int> &ports)
{
    const auto it = lost_.find(connection);
    if (it == lost_.end())
        return;
    for (int port : ports)
        it->remove(port);
    if (it->isEmpty())
        lost_.erase(it);
}
