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

#ifndef _SERVER_SCRIPT_BACKEND_H
#define _SERVER_SCRIPT_BACKEND_H

// The backend of a port whose engine is a script: everything but the job that
// it gets and how it is launched

#include "engineport.h"
#include "enginescript.h"
#include "trafficbackend.h"

#include <QByteArray>
#include <QList>
#include <QMutex>
#include <QString>
#include <QStringList>

#include <atomic>
#include <memory>

class JobStore;
class QSettings;
class StreamBase;

// It does not own the EnginePort, which must outlive it. Used under the lock of
// the port, but for requestStop() and isStarting(); the const methods can be
// called from several threads at once
class ScriptBackend : public TrafficBackend, public EngineRun
{
public:
    explicit ScriptBackend(EnginePort *port);
    ~ScriptBackend() override;      // cleanup()

    // where each run is recorded while its process runs; it must outlive this
    void setJobStore(JobStore *store) { jobStore_ = store; }

    QList<ValidationIssue> validate() const override;
    BackendResult prepare() override;
    BackendResult start() override;
    BackendResult stop() override;
    BackendStats snapshot() const override;
    JobState state() const override;
    void cleanup() override;
    bool isStarting() const override;
    bool requestStop() override;
    QString failure() const override;

    bool isTransmitting() const override;
    EngineCounters counters() const override;
    double lastDuration() const override;
    EngineCounters rates() const override;

protected:
    // Empty without a problem: there is nothing to send. With one, its text in
    // *problem and its ValidationIssue code in *code
    virtual QByteArray makeJob(const QList<const StreamBase*> &streams,
                               OstProto::TransmitMode mode, QString *problem,
                               QString *code) const = 0;
    virtual EngineScriptSpec scriptSpec() const = 0;

    // In place of prepare(), for a job that is not of streams. 'counters' names
    // those of its script, which are not of packets of the port
    void prepareOther(const QByteArray &job, const QStringList &counters);
    // Such a job is not accepted; nothing of what was sent before is lost
    BackendResult refuseOther(const QString &why);
    // Empty: the job is of streams
    const QStringList &otherCounters() const { return otherCounters_; }
    // drone asked the last run to stop: it did not end by itself
    bool stopAskedOfRun() const { return stopAskedOfRun_; }
    AbstractPort &port() const { return *port_; }

    // prepare() left something to send
    bool hasJob() const { return !script_.isEmpty(); }
    // of the last start(), until the next prepare(); null without one
    const std::shared_ptr<EngineScript> &lastRun() const { return run_; }

private:
    QList<const StreamBase*> streams() const;
    void retire();  // keeps what the last transmission counted
    // run_, for whoever has no lock of the port
    std::shared_ptr<EngineScript> sharedRun() const;

    EnginePort *port_;
    JobStore *jobStore_ = nullptr;
    JobLifecycle job_;          // up to the launch of the script
    QByteArray script_;         // the job, made by prepare()
    QStringList otherCounters_;
    std::atomic<bool> stopAskedOfRun_{false};
    EngineCounters total_;      // of the transmissions before run_
    double lastSeconds_ = 0;    // of the transmission before run_
    std::shared_ptr<EngineScript> run_;     // one transmission
    // Held to change run_, and by sharedRun()
    mutable QMutex runMutex_;
};

// The enabled streams that are sent, in order; in sequential mode *loop says
// that the last one goes back to the first
QList<const StreamBase*> streamsToSend(const QList<const StreamBase*> &streams,
                                       OstProto::TransmitMode mode,
                                       bool *loop);

// The protocols of a stream that drone can build
QList<int> registeredProtocols();

// The port numbers of 'key', different ones from 0 to 255; empty if its value
// is not such a list
QList<int> enginePorts(const QSettings &settings, const QString &key);

struct ScriptPort { EnginePort *port; ScriptBackend *backend; };

#endif
