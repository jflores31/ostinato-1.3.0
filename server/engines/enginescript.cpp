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

#include "enginescript.h"

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>

namespace {

constexpr qint64 kMaxCounter = qint64(1) << 53;     // exact in JSON
constexpr int kMaxMessage = 500;

} // namespace

std::optional<EngineEvent> parseEngineEvent(const QByteArray &line,
                                            const QStringList &counterNames)
{
    const QJsonObject json = QJsonDocument::fromJson(line).object();
    const QString name = json.value("event").toString();
    EngineEvent event;
    if (name == "running")
        return event;
    if (name == "error") {
        const QJsonValue message = json.value("message");
        if (!message.isString())
            return std::nullopt;
        event.kind = EngineEvent::Error;
        event.message = message.toString().left(kMaxMessage);
        return event;
    }
    if (name != "stats" && name != "end")
        return std::nullopt;
    event.kind = name == "end" ? EngineEvent::End : EngineEvent::Stats;

    for (const QString &counter : counterNames) {
        // -1: missing, of another type or not a whole number of 64 bits
        const qint64 value = json.value(counter).toInteger(-1);
        if (value < 0 || value > kMaxCounter)
            return std::nullopt;
        event.counters.append(quint64(value));
    }
    event.seconds = json.value("seconds").toDouble(-1);
    if (!(event.seconds >= 0 && event.seconds <= 1e9))
        return std::nullopt;
    if (event.kind == EngineEvent::End && json.contains("message")) {
        const QJsonValue message = json.value("message");
        if (!message.isString())
            return std::nullopt;
        event.message = message.toString().left(kMaxMessage);
    }
    return event;
}

EngineScript::EngineScript(const EngineScriptSpec &spec,
                           const QStringList &counterNames)
    : spec_(spec), names_(counterNames),
      counters_(counterNames.size(), 0), previous_(counters_)
{
}

QString EngineScript::start(const QByteArray &job)
{
    const QString jobPath = dir_.filePath(spec_.jobName);
    QFile file(jobPath);
    if (!dir_.isValid() || !file.open(QIODevice::WriteOnly)
            || file.write(job) != job.size() || !file.flush())
        return spec_.engine + ": cannot write the job file";
    file.close();

    ExternalJobSpec spec;
    spec.program = spec_.program;
    spec.arguments = spec_.arguments
        + QStringList{spec_.jobPrefix + jobPath};
    spec.workDir = dir_.path();
    spec.silenceTimeoutMs = spec_.silenceTimeoutMs;
    spec.stopGraceMs = spec_.stopGraceMs;
    spec.killWithDrone = spec_.killWithDrone;
    spec.onStarted = spec_.onStarted;

    job_.start(spec, [this](const QByteArray &line) { onLine(line); });
    return {};
}

void EngineScript::onLine(const QByteArray &line)
{
    if (!line.startsWith(spec_.linePrefix))     // not for drone
        return;
    const std::optional<EngineEvent> event =
        parseEngineEvent(line.mid(spec_.linePrefix.size()), names_);

    QMutexLocker lock(&mutex_);
    if (ended_ || !error_.isEmpty())
        return;
    if (!event) {
        error_ = spec_.engine + ": the script wrote a line that cannot be read";
        qWarning("%s", qPrintable(error_));
        job_.requestStop();
        return;
    }
    switch (event->kind) {
    case EngineEvent::Running:
        running_ = true;
        break;
    case EngineEvent::End:
        ended_ = true;
        message_ = event->message;
        // not at "running": an engine may read it again while it runs
        QFile::remove(dir_.filePath(spec_.jobName));
        [[fallthrough]];
    case EngineEvent::Stats:
        previous_ = counters_;
        previousSeconds_ = seconds_;
        // a process outside drone counts: they must not go down
        for (int i = 0; i < counters_.size(); i++)
            counters_[i] = qMax(counters_.at(i), event->counters.at(i));
        seconds_ = event->seconds;
        break;
    case EngineEvent::Error:
        error_ = spec_.engine + ": " + event->message;
        if (running_ && !spec_.afterBreak.isEmpty())
            error_ += "; " + spec_.afterBreak;
        qWarning("%s", qPrintable(error_));
        QFile::remove(dir_.filePath(spec_.jobName));
        break;
    }
}

bool EngineScript::requestStop()
{
    // Not between the check and the reset of waitForEnd(): the flag would stay
    // set, and the failure be told twice
    QMutexLocker lock(&mutex_);
    if (!job_.isRunning())
        return false;
    stopRequested_ = true;
    job_.requestStop();
    // the process of a broken run is stopped too, but it was not transmitting
    return error_.isEmpty();
}

void EngineScript::waitForEnd()
{
    job_.waitForEnd(-1);
    QMutexLocker lock(&mutex_);
    stopRequested_ = false;
}

bool EngineScript::isStarting() const
{
    if (!job_.isRunning())
        return false;
    QMutexLocker lock(&mutex_);
    return !running_ && error_.isEmpty();
}

JobState EngineScript::state() const
{
    const bool alive = job_.isRunning();
    QMutexLocker lock(&mutex_);
    if (!error_.isEmpty())
        return JobState::Failed;
    if (alive)
        return running_ ? JobState::Running : JobState::Preparing;
    return ended_ ? JobState::Completed : JobState::Failed;
}

QString EngineScript::failure() const
{
    const bool alive = job_.isRunning();    // false: all lines are in
    QMutexLocker lock(&mutex_);
    if (!error_.isEmpty())
        return error_;
    if (alive || ended_)
        return {};

    const ExternalJobEnd end = job_.end();
    if (!end.started)
        return QStringLiteral("%1: the %2 of %3 could not be run")
            .arg(spec_.engine, spec_.programKey.section('/', -1),
                 spec_.programKey);
    QString why;
    if (end.silent) {
        why = QStringLiteral("the script said nothing for %1 s")
                  .arg(spec_.silenceTimeoutMs / 1000.0);
    } else if (end.killed) {
        why = "the script had to be killed";
    } else {
        why = end.crashed ? QStringLiteral("the script crashed")
            : QStringLiteral("the script ended with code %1")
                  .arg(end.exitCode);
        const QByteArray last = end.errorTail.trimmed();
        if (!last.isEmpty())
            why += ": " + QString::fromUtf8(
                last.mid(last.lastIndexOf('\n') + 1).right(kMaxMessage));
    }
    why = spec_.engine + ": " + why;
    if (!spec_.afterBreak.isEmpty())
        why += "; " + spec_.afterBreak;
    return why;
}

QString EngineScript::message() const
{
    QMutexLocker lock(&mutex_);
    return message_;
}

QList<quint64> EngineScript::counters() const
{
    QMutexLocker lock(&mutex_);
    return counters_;
}

QList<quint64> EngineScript::rates() const
{
    const bool alive = job_.isRunning();
    QList<quint64> rates(names_.size(), 0);
    QMutexLocker lock(&mutex_);
    const double span = seconds_ - previousSeconds_;
    if (!alive || ended_ || !error_.isEmpty() || !(span > 0))
        return rates;
    // the counters never go down; an absurd span must not overflow
    for (int i = 0; i < rates.size(); i++)
        rates[i] = quint64(qMin(
            double(counters_.at(i) - previous_.at(i)) / span,
            double(kMaxCounter)));
    return rates;
}

double EngineScript::seconds() const
{
    QMutexLocker lock(&mutex_);
    return seconds_;
}
