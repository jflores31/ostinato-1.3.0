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

#ifdef Q_OS_WIN
#include <qt_windows.h>

#include <vector>
#else
#include <signal.h>
#include <unistd.h>
#ifdef Q_OS_LINUX
#include <sys/prctl.h>
#endif
#endif

namespace {

constexpr int kPollMs = 50;
constexpr qsizetype kMaxLine = 64 * 1024;
constexpr qsizetype kErrorTail = 16 * 1024;

// The process of a job and all that it starts: a job object on Windows, a
// session of its own elsewhere
#ifdef Q_OS_WIN
class ProcessTree
{
public:
    ProcessTree() = default;
    ~ProcessTree()
    {
        if (attributes_)
            DeleteProcThreadAttributeList(attributes_);
        if (job_)
            CloseHandle(job_);      // the only one: it is not inherited
    }

    // Before the start. false: the process must not be started
    bool prepare(QProcess &process, bool killWithDrone)
    {
        job_ = CreateJobObjectW(nullptr, nullptr);
        if (!job_)
            return false;
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {};
        if (killWithDrone)
            limits.BasicLimitInformation.LimitFlags =
                JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!SetInformationJobObject(job_, JobObjectExtendedLimitInformation,
                                     &limits, sizeof limits))
            return false;

        // the process is born in the job: assigned after its start, what it
        // had started by then would be out of it
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        buffer_.resize(size);
        const auto list =
            reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(buffer_.data());
        if (!InitializeProcThreadAttributeList(list, 1, 0, &size))
            return false;
        attributes_ = list;
        if (!UpdateProcThreadAttribute(list, 0,
                PROC_THREAD_ATTRIBUTE_JOB_LIST, &job_, sizeof job_, nullptr,
                nullptr))
            return false;

        process.setCreateProcessArgumentsModifier(
            [this](QProcess::CreateProcessArguments *arguments) {
                startup_.StartupInfo = *arguments->startupInfo;
                startup_.StartupInfo.cb = sizeof startup_;
                startup_.lpAttributeList = attributes_;
                arguments->startupInfo = &startup_.StartupInfo;
                arguments->flags |= EXTENDED_STARTUPINFO_PRESENT;
            });
        return true;
    }

    void started(const QProcess &) {}
    void kill() { TerminateJobObject(job_, 1); }
    void killRest() { kill(); }     // once the process has ended

private:
    Q_DISABLE_COPY_MOVE(ProcessTree)

    HANDLE job_ = nullptr;
    std::vector<char> buffer_;      // of attributes_
    LPPROC_THREAD_ATTRIBUTE_LIST attributes_ = nullptr;
    STARTUPINFOEXW startup_ = {};
};
#else
class ProcessTree
{
public:
    // Before the start. false: the process must not be started
    bool prepare(QProcess &process, bool killWithDrone)
    {
        // not the raw sockets of drone, and a process group of its own
        process.setUnixProcessParameters(
            QProcess::UnixProcessFlag::CloseFileDescriptors
            | QProcess::UnixProcessFlag::CreateNewSession);
#ifdef Q_OS_LINUX
        if (killWithDrone) {
            const pid_t drone = getpid();
            process.setChildProcessModifier([drone] {
                // after fork(): async-signal-safe calls only
                prctl(PR_SET_PDEATHSIG, SIGKILL);
                if (getppid() != drone)     // it died before prctl()
                    _exit(127);
            });
        }
#else
        Q_UNUSED(killWithDrone);
#endif
        return true;
    }

    void started(const QProcess &process)
    {
        group_ = pid_t(process.processId());
    }

    void kill()
    {
        if (group_ > 0)     // kill(0) would be the group of drone
            ::kill(-group_, SIGKILL);
    }

    // Once the process has ended, and never later: its number can then be that
    // of another one
    void killRest()
    {
        kill();
        group_ = 0;
    }

private:
    pid_t group_ = 0;
};
#endif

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
    ProcessTree tree;           // before process, which refers to it
    QProcess process;

    process.setWorkingDirectory(spec.workDir);
    if (tree.prepare(process, spec.killWithDrone)) {
        process.start(spec.program, spec.arguments);
        end.started = process.waitForStarted(-1);
        tree.started(process);
    }
    std::shared_ptr<void> whileRunning;
    if (end.started && spec.onStarted)
        whileRunning = spec.onStarted(process.processId());

    QByteArray pending;             // stdout after its last end of line
    bool tooLong = false;
    QElapsedTimer silence, grace;   // grace: valid once its stdin is closed
    silence.start();

    const auto kill = [&] {
        end.killed = true;
        tree.kill();
        process.kill();     // should the tree not be there yet
    };

    bool running = end.started;
    while (running) {
        // blocks while the process runs, even if it closed its output
        process.waitForFinished(kPollMs);
        running = process.state() != QProcess::NotRunning;
        if (!running)
            tree.killRest();    // what it left running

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
    whileRunning.reset();       // before waitForEnd() returns

    QMutexLocker lock(&mutex_);
    end_ = end;
    running_ = false;
    ended_.wakeAll();
}
