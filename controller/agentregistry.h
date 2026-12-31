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

#ifndef _CONTROLLER_AGENT_REGISTRY_H
#define _CONTROLLER_AGENT_REGISTRY_H

// The drones the Controller knows ("agents"), each with a thread of its own
// that asks it from time to time how it is. No route waits for a drone

#include "httpapi.h"

#include "droneclient.h"
#include "enginecapabilities.h"

#include <memory>
#include <optional>
#include <vector>

class QSqlQuery;

// Of one answer of drone. Once parsed, a hostile one takes up to 200 times its
// size (measured); the largest of a drone with 256 ports has about 200 KiB
constexpr quint32 kMaxAnswerOfDrone = 1024 * 1024;
// Of each text a drone says
constexpr int kMaxText = 256;

// 'text' with no more than kMaxText characters
QString cutText(const QString &text);
// Writes it in the log, and only then does the query: nothing, or the answer
std::optional<ApiReply> logAndRun(AuditLog &log, const QString &event,
                                  const QJsonObject &fields, QSqlQuery &query);

struct AgentTimes
{
    int beatMs = 10000;         // from the end of a beat to the next one
    int connectMs = 4000;
    int callMs = 5000;
    int portRetryMs = 60000;    // of the ports of a drone that is busy
    bool beats = true;          // false: nothing is connected to (tests)
};

class AgentRegistry
{
public:
    // 'store' and 'log' (open) have to outlive it
    AgentRegistry(const Store &store, AuditLog &log,
                  const AgentTimes &times = {});
    ~AgentRegistry();           // waits for no drone

    // Reads the table and starts the beats. false: why in *error
    bool load(QString *error);

    // The answers of the routes. by: the id of the key that asks
    ApiReply list() const;
    ApiReply add(const QByteArray &body, const QString &by);
    ApiReply change(const QString &id, const QByteArray &body,
                    const QString &by);
    ApiReply remove(const QString &id, const QString &by);
    ApiReply ports(const QString &id) const;
    ApiReply capabilities(const QString &id) const;

    // What a job or a lease takes; no route gives it
    struct Link
    {
        QString id;
        DroneAuth auth;         // with its token
        bool refused = false;   // drone refused the token: not to be sent again
        QString address;
    };
    // The agent at 'address' (normalizedAgent()); nothing if there is none
    std::optional<Link> link(const QString &address) const;
    std::optional<Link> linkOf(const QString &id) const;

    // What the copy says of the port a scenario names
    struct PortCopy
    {
        // Unknown: drone has told nothing yet, or the port may be cut off
        enum Answer { Unknown, Absent, Found };
        Answer answer = Unknown;
        quint32 number = 0;
        double speedMbps = 0;
        std::optional<EngineCapabilities> engine;   // nothing: left out
    };
    PortCopy portCopy(const QString &address, const QString &wanted) const;

private:
    class Agent;

    int indexOf(const QString &id) const;   // -1: there is none

    const Store &store_;
    AuditLog &log_;
    const AgentTimes times_;
    std::vector<std::unique_ptr<Agent>> agents_;   // as they were added
};

#endif
