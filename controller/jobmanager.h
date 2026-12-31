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

#ifndef _CONTROLLER_JOB_MANAGER_H
#define _CONTROLLER_JOB_MANAGER_H

// The jobs of the Controller: a scenario each, checked and kept as a draft until
// it is started, then run by a thread of its own, which touches neither the
// database nor the log. No route waits for a drone

#include "httpapi.h"
#include "jobevents.h"

#include <QObject>

#include <map>
#include <memory>
#include <optional>
#include <utility>

class AgentRegistry;
class LeaseManager;
class QSqlRecord;

struct JobCaps
{
    int running = 16;
    int stored = 10000;
    int closeMs = 10000;    // for all the jobs together, when it closes
    qint64 reportBytes = 16 * 1024 * 1024;  // a larger one is left out
    EventLimits events;     // of those who watch
};

// What the address of a request asks of a job
struct JobOptions
{
    int timeoutSec = 0;     // 0: not said
    bool replaceStreams = false;
    bool overrideLimits = false;
};

class JobManager
{
public:
    // 'store', 'log' (open), 'agents' and 'leases' have to outlive it
    JobManager(const Store &store, AuditLog &log, const AgentRegistry &agents,
               LeaseManager &leases, const JobLimits &limits = {},
               const JobCaps &caps = {});
    ~JobManager();          // close()

    // Marks as lost what was running, each with its job_ended. false: why in
    // *error
    bool load(QString *error);
    // Asks every job to stop and waits caps.closeMs for them all; those left are
    // cut, and end as lost
    void close();

    // The answers of the routes. by: the key that asks
    ApiReply validate(const ApiRequest &request) const;
    ApiReply create(const ApiRequest &request);
    ApiReply list(const QUrlQuery &query) const;
    ApiReply show(const QString &id) const;
    ApiReply start(const QString &id, const ApiKey &by);
    ApiReply stop(const QString &id, const ApiKey &by);
    ApiReply stats(const QString &id) const;
    ApiReply artifacts(const QString &id) const;
    ApiReply report(const QString &id) const;
    ApiReply remove(const QString &id, const ApiKey &by);
    // Whether a job that runs has a port of the agent
    bool usesAgent(const QString &agentId) const;

    // 200, or why nobody more can watch the job
    ApiReply canListen(const QString &id) const;
    // Tells 'socket' how the job is, and then each change until its end. 'tcp'
    // is the socket inside it; 'key': the id of the one it came with
    void listen(std::unique_ptr<QWebSocket> socket, QTcpSocket *tcp,
                const QString &id, const QString &key);

private:
    class Job;
    struct Checked;

    // The checks that ask no drone, with the copy of the registry
    Checked check(const QByteArray &body, const JobOptions &options) const;
    std::optional<QSqlRecord> rowOf(const QString &id) const;
    QJsonObject jobJson(const QSqlRecord &row, bool whole) const;
    QString folderOf(const QString &id) const;
    void removeFiles(const QString &id) const;
    // How many jobs there are, and the bytes of their files
    std::pair<int, qint64> stored() const;
    // Writes what a job left, once its thread has ended
    void ended(const QString &id);
    // To those who watch the job; nothing is read without them
    void tellState(const QString &id);
    void tellCounters(const QString &id);

    const Store &store_;
    AuditLog &log_;
    const AgentRegistry &agents_;
    LeaseManager &leases_;  // those of who starts a job are lent to it
    const JobLimits limits_;
    const JobCaps caps_;
    bool closing_ = false;
    JobEvents events_;
    std::map<QString, std::unique_ptr<Job>> running_;   // by id
    QObject context_;       // of what the threads tell; gone before the jobs
};

#endif
