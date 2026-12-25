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

#include <memory>
#include <vector>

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

private:
    class Agent;

    int indexOf(const QString &id) const;   // -1: there is none

    const Store &store_;
    AuditLog &log_;
    const AgentTimes times_;
    std::vector<std::unique_ptr<Agent>> agents_;   // as they were added
};

#endif
