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

#include "externaljob.h"

#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QProcess>

namespace {

constexpr int kPollMs = 50;
constexpr qsizetype kMaxLine = 64 * 1024;
constexpr qsizetype kErrorTail = 16 * 1024;

} // namespace

ExternalJob::~ExternalJob()
{
    {
        QMutexLocker lock(&mutex_);
        abort_ = true;
    }
    if (thread_)
        thread_->wait();
}

void ExternalJob::start(const ExternalJobSpec &spec, LineHandler handler)
{
    QMutexLocker lock(&mutex_);
    if (thread_)
        return;
    running_ = true;
    thread_.reset(QThread::create([this, spec, handler] {
        run(spec, handler);
    }));
    thread_->start();
}

void ExternalJob::requestStop()
{
    QMutexLocker lock(&mutex_);
    stop_ = true;
}

bool ExternalJob::waitForEnd(int msecs)
{
    const QDeadlineTimer deadline(msecs);
    QMutexLocker lock(&mutex_);
    while (running_) {
        if (!ended_.wait(&mutex_, deadline))
            break;
    }
    return !running_;
}

bool ExternalJob::isRunning() const
{
    QMutexLocker lock(&mutex_);
    return running_;
}

ExternalJobEnd ExternalJob::end() const
{
    QMutexLocker lock(&mutex_);
    return end_;
}

void ExternalJob::run(const ExternalJobSpec &spec, const LineHandler &handler)
{
    ExternalJobEnd end;
    QProcess process;

    process.setWorkingDirectory(spec.workDir);
#ifdef Q_OS_UNIX
    // not the raw sockets of drone
    process.setUnixProcessParameters(
        QProcess::UnixProcessFlag::CloseFileDescriptors);
#endif
    process.start(spec.program, spec.arguments);
    end.started = process.waitForStarted(-1);

    QByteArray pending;             // stdout after its last end of line
    bool tooLong = false;
    QElapsedTimer silence, grace;   // grace: valid once its stdin is closed
    silence.start();

    const auto kill = [&] {
        end.killed = true;
        process.kill();
    };

    bool running = end.started;
    while (running) {
        // blocks while the process runs, even if it closed its output
        process.waitForFinished(kPollMs);
        running = process.state() != QProcess::NotRunning;

        const QByteArray output = process.readAllStandardOutput();
        end.errorTail = (end.errorTail + process.readAllStandardError())
                                .right(kErrorTail);

        pending += output;
        if (!running && !pending.isEmpty() && !pending.endsWith('\n'))
            pending += '\n';        // the last line needs no end

        qsizetype from = 0, newline;
        while (!tooLong && (newline = pending.indexOf('\n', from)) >= 0) {
            QByteArray line = pending.mid(from, newline - from);
            from = newline + 1;
            if (line.endsWith('\r'))
                line.chop(1);
            if (line.size() > kMaxLine)
                tooLong = true;
            else
                handler(line);
        }
        pending.remove(0, from);
        if (tooLong || pending.size() > kMaxLine) {
            tooLong = true;
            pending.clear();
            kill();
        }

        if (!output.isEmpty())
            silence.start();        // after the handler, however long it took

        if (!running || end.killed)
            continue;

        bool stop, abort;
        {
            QMutexLocker lock(&mutex_);
            stop = stop_;
            abort = abort_;
        }
        if (stop && !grace.isValid()) {
            process.closeWriteChannel();
            grace.start();
        }
        if (abort) {
            kill();
        }
        else if (grace.isValid()) {
            if (grace.hasExpired(spec.stopGraceMs))
                kill();
        }
        else if (silence.hasExpired(spec.silenceTimeoutMs)) {
            end.silent = true;
            kill();
        }
    }

    if (end.started && !end.killed) {
        end.crashed = process.exitStatus() == QProcess::CrashExit;
        if (!end.crashed)
            end.exitCode = process.exitCode();
    }

    QMutexLocker lock(&mutex_);
    end_ = end;
    running_ = false;
    ended_.wakeAll();
}
