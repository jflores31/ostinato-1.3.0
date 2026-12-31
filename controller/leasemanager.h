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

#ifndef _CONTROLLER_LEASE_MANAGER_H
#define _CONTROLLER_LEASE_MANAGER_H

// The port leases asked for through the API, only in memory: if the Controller
// dies, drone lets them expire. Each request to a drone has a thread of its
// own, which touches neither the table, the log nor the registry. No route
// waits for a drone

#include "httpapi.h"

#include <QDeadlineTimer>
#include <QHash>
#include <QList>
#include <QObject>
#include <QStringList>
#include <QTimer>

#include <memory>
#include <optional>
#include <utility>
#include <vector>

class AgentRegistry;
struct BorrowedLease;

struct LeaseCaps
{
    int leases = 256;       // in the table
    int requests = 16;      // to drones at once
    int perDrone = 4;       // of them to one: a mute one keeps no more
    int perMinute = 60;     // new ones of one key
    int keptMs = 300000;    // a failed or lost one stays in sight
    int connectMs = 4000;
    int callMs = 5000;
    int closeMs = 10000;    // for all of them together, when it closes
};

class LeaseManager
{
public:
    // 'log' (open) and 'agents' have to outlive it
    LeaseManager(AuditLog &log, const AgentRegistry &agents,
                 const LeaseCaps &caps = {});
    ~LeaseManager();        // close(caps.closeMs), if it was not closed

    // Releases them all and waits ms for the drones: what is left expires
    // there. It needs no event loop
    void close(int ms);

    // The answers of the routes. port: "<agent id>:<number>"; by: the key that
    // asks
    ApiReply acquire(const QString &port, const QUrlQuery &query,
                     const ApiKey &by);
    ApiReply list();
    ApiReply release(const QString &id, const ApiKey &by);
    // Whether one that is pending or active is of a port of the agent
    bool usesAgent(const QString &agentId);

    // For a job of the key 'by' that is to have these ports (agent id and
    // number; the value is how its scenario writes the agent): what refuses
    // it. Else its own leases of them go to *borrowed, the one that ends
    // first, first, and their ids to *ids
    std::optional<ApiReply> borrow(
        const QHash<std::pair<QString, quint32>, QString> &ports,
        const QString &by, QList<BorrowedLease> *borrowed, QStringList *ids);
    // The job has them: nothing here touches them until they are given back
    void lend(const QStringList &ids, const QString &job);
    // One of them, once the job has ended: with the term it was 'returned'
    // with; as it was if the job never 'asked' drone for it; else lost
    void giveBack(const QString &id,
                  const std::optional<QDeadlineTimer> &returned, bool asked);

private:
    struct Lease;
    class Request;

    // What has expired or was kept long enough
    void sweep();
    // Starts what waits for its turn: releases first
    void pump();
    // The next thing the lease waits for, in a thread of its own
    void send(Lease &lease);
    // What a request left, once its thread has ended
    void take(const QString &id);
    void logEnd(const Lease &lease, const char *reason, const QString &code);
    // Its end, logged: failed or lost stays in sight for a while
    void end(Lease &lease, bool lost, const QString &code,
             const QString &message);
    void erase(const Lease &lease);
    Lease *find(const QString &id) const;
    // In progress: of all, or of one drone
    int requests(const QString &agent = {}) const;
    // Why no other can be sent to the drone now
    std::optional<ApiReply> noTurn(const QString &agent) const;

    AuditLog &log_;
    const AgentRegistry &agents_;
    const LeaseCaps caps_;
    bool closing_ = false;
    std::vector<std::unique_ptr<Lease>> leases_;    // as they were asked
    // When each new one of the last minute stops counting, by key
    QHash<QString, QList<QDeadlineTimer>> asked_;
    QTimer everySecond_;    // while there is something in the table
    QObject context_;       // of what the threads tell; gone before the leases
};

#endif
