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

#ifndef _EXTERNAL_JOB_H
#define _EXTERNAL_JOB_H

#include <QByteArray>
#include <QMutex>
#include <QString>
#include <QStringList>
#include <QThread>
#include <QWaitCondition>

#include <functional>
#include <memory>

struct ExternalJobSpec
{
    QString program;
    QStringList arguments;      // passed as they are, no shell
    QString workDir;
    int silenceTimeoutMs = 10000, stopGraceMs = 5000;
    bool killWithDrone = false; // the system kills it if drone dies
    // in the thread of the job, once the process runs; what it returns is let
    // go when the process has ended
    std::function<std::shared_ptr<void>(qint64 pid)> onStarted;
};

struct ExternalJobEnd
{
    bool started = false, crashed = false, killed = false, silent = false;
    int exitCode = -1;          // only when it exited by itself
    QByteArray errorTail;       // the last 16 KiB of its stderr
};

// A process supervised by its own thread. One process per object, and what it
// starts ends with it. start() once; the rest can be called from any thread.
class ExternalJob
{
public:
    // one line of its stdout, without the end of line, in the thread of the job
    using LineHandler = std::function<void(const QByteArray &line)>;

    ExternalJob() = default;
    ~ExternalJob();             // kills the process if it still runs

    void start(const ExternalJobSpec &spec, LineHandler handler);
    void requestStop();         // closes its stdin; kills it after stopGraceMs
    bool waitForEnd(int msecs); // false: still running
    bool isRunning() const;
    ExternalJobEnd end() const;

private:
    Q_DISABLE_COPY_MOVE(ExternalJob)

    void run(const ExternalJobSpec &spec, const LineHandler &handler);

    mutable QMutex mutex_;
    QWaitCondition ended_;
    std::unique_ptr<QThread> thread_;
    bool running_ = false;
    bool stop_ = false;
    bool abort_ = false;
    ExternalJobEnd end_;
};

#endif
