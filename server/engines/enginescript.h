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

#ifndef _SERVER_ENGINE_SCRIPT_H
#define _SERVER_ENGINE_SCRIPT_H

// What the external engines share: the lines of their script and the life of
// one run of it

#include "externaljob.h"
#include "trafficbackend.h"

#include <QByteArray>
#include <QList>
#include <QMutex>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>

#include <atomic>
#include <optional>

// What an engine gives of its script
struct EngineScriptSpec
{
    QString engine;             // "TRex": how the texts begin
    QString program;
    QString programKey;         // of drone.ini, when the program does not run
    QStringList arguments;      // the job file goes last, behind jobPrefix
    QString jobPrefix;          // "--job="
    QString jobName;            // "job.json"
    QByteArray linePrefix;      // the other lines are not for drone
    QString afterBreak;         // of a run that broke; may be empty
    int silenceTimeoutMs = 10000, stopGraceMs = 5000;
    bool killWithDrone = false; // as in ExternalJobSpec
    std::function<std::shared_ptr<void>(qint64 pid)> onStarted;     // as there
};

// One line of the script
struct EngineEvent
{
    enum Kind { Running, Stats, End, Error };
    Kind kind = Running;
    QList<quint64> counters;    // Stats and End, in the order of the names
    double seconds = 0;         // Stats and End
    QString message;    // Error; of End, what went wrong inside, or empty
};

// nullopt for a line that cannot be trusted
std::optional<EngineEvent> parseEngineEvent(const QByteArray &line,
                                            const QStringList &counterNames);

// One transmission: one object each. The const methods can be called from
// several threads at once
class EngineScript
{
public:
    EngineScript(const EngineScriptSpec &spec,
                 const QStringList &counterNames);

    // Once. Empty, or why it was not started
    QString start(const QByteArray &job);
    // Does not wait; false if there was no transmit to stop. Any thread
    bool requestStop();
    void waitForEnd();
    bool stopRequested() const { return stopRequested_; }
    bool isStarting() const;
    bool isAlive() const { return job_.isRunning(); }   // the process
    JobState state() const;     // Preparing, Running, Completed or Failed
    QString failure() const;
    QString message() const;    // of the End line
    QList<quint64> counters() const;    // never go down
    double seconds() const;
    // of each counter, per second between the last two readings; zeros
    // unless it runs
    QList<quint64> rates() const;

private:
    void onLine(const QByteArray &line);    // in the thread of the job

    const EngineScriptSpec spec_;
    const QStringList names_;
    QTemporaryDir dir_;         // the job file
    bool running_ = false, ended_ = false;
    std::atomic<bool> stopRequested_{false};    // written under mutex_
    QString error_;             // why it failed, as a line said it
    QString message_;
    QList<quint64> counters_;
    double seconds_ = 0;
    QList<quint64> previous_;    // the counters of the line before
    double previousSeconds_ = 0;
    mutable QMutex mutex_;      // what onLine() writes
    ExternalJob job_;           // last: ends before what onLine() writes
};

#endif
