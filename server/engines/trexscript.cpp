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

#include "trexscript.h"

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>

namespace {

constexpr qint64 kMaxCounter = qint64(1) << 53;     // exact in JSON
constexpr int kMaxMessage = 500;

} // namespace

std::optional<TrexEvent> parseTrexEvent(const QByteArray &line,
                                        const QStringList &counterNames)
{
    const QJsonObject json = QJsonDocument::fromJson(line).object();
    const QString name = json.value("event").toString();
    TrexEvent event;
    if (name == "running")
        return event;
    if (name == "error") {
        const QJsonValue message = json.value("message");
        if (!message.isString())
            return std::nullopt;
        event.kind = TrexEvent::Error;
        event.message = message.toString().left(kMaxMessage);
        return event;
    }
    if (name != "stats" && name != "end")
        return std::nullopt;
    event.kind = name == "end" ? TrexEvent::End : TrexEvent::Stats;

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
    if (event.kind == TrexEvent::End && json.contains("message")) {
        const QJsonValue message = json.value("message");
        if (!message.isString())
            return std::nullopt;
        event.message = message.toString().left(kMaxMessage);
    }
    return event;
}

TrexScript::TrexScript(const TrexSettings &settings,
                       const QStringList &counterNames)
    : settings_(settings), names_(counterNames),
      counters_(counterNames.size(), 0), previous_(counters_)
{
}

QString TrexScript::start(const QByteArray &job, const QStringList &arguments)
{
    const QString jobPath = dir_.filePath("job.json");
    QFile file(jobPath);
    if (!dir_.isValid() || !file.open(QIODevice::WriteOnly)
            || file.write(job) != job.size() || !file.flush())
        return "TRex: cannot write the job file";
    file.close();

    ExternalJobSpec spec;
    spec.program = settings_.python;
    spec.arguments = QStringList{"-I", "-B", settings_.script,
        "--client-path=" + settings_.clientPath,
        "--server=" + settings_.server}
        + arguments + QStringList{"--job=" + jobPath};
    spec.workDir = dir_.path();
    spec.silenceTimeoutMs = settings_.silenceTimeoutMs;
    spec.stopGraceMs = settings_.stopGraceMs;

    job_.start(spec, [this](const QByteArray &line) { onLine(line); });
    return {};
}

void TrexScript::onLine(const QByteArray &line)
{
    const std::optional<TrexEvent> event = parseTrexEvent(line, names_);

    QMutexLocker lock(&mutex_);
    if (ended_ || !error_.isEmpty())
        return;
    if (!event) {
        error_ = "TRex: the script wrote a line that cannot be read";
        qWarning("%s", qPrintable(error_));
        job_.requestStop();
        return;
    }
    switch (event->kind) {
    case TrexEvent::Running:
        running_ = true;
        QFile::remove(dir_.filePath("job.json"));   // read by now
        break;
    case TrexEvent::End:
        ended_ = true;
        message_ = event->message;
        [[fallthrough]];
    case TrexEvent::Stats:
        previous_ = counters_;
        previousSeconds_ = seconds_;
        // a process outside drone counts: they must not go down
        for (int i = 0; i < counters_.size(); i++)
            counters_[i] = qMax(counters_.at(i), event->counters.at(i));
        seconds_ = event->seconds;
        break;
    case TrexEvent::Error:
        error_ = "TRex: " + event->message;
        if (running_)
            error_ += "; the TRex server may still be transmitting";
        qWarning("%s", qPrintable(error_));
        break;
    }
}

void TrexScript::requestStop()
{
    if (job_.isRunning()) {
        stopRequested_ = true;
        job_.requestStop();
    }
}

void TrexScript::waitForEnd()
{
    job_.waitForEnd(-1);
    stopRequested_ = false;
}

bool TrexScript::isStarting() const
{
    if (!job_.isRunning())
        return false;
    QMutexLocker lock(&mutex_);
    return !running_ && error_.isEmpty();
}

JobState TrexScript::state() const
{
    const bool alive = job_.isRunning();
    QMutexLocker lock(&mutex_);
    if (!error_.isEmpty())
        return JobState::Failed;
    if (alive)
        return running_ ? JobState::Running : JobState::Preparing;
    return ended_ ? JobState::Completed : JobState::Failed;
}

QString TrexScript::failure() const
{
    const bool alive = job_.isRunning();    // false: all lines are in
    QMutexLocker lock(&mutex_);
    if (!error_.isEmpty())
        return error_;
    if (alive || ended_)
        return {};

    const ExternalJobEnd end = job_.end();
    if (!end.started)
        return "TRex: the Python of Engines/TRex/Python could not be run";
    QString why;
    if (end.silent) {
        why = QStringLiteral("the script said nothing for %1 s")
                  .arg(settings_.silenceTimeoutMs / 1000.0);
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
    return "TRex: " + why + "; the TRex server may still be transmitting";
}

QString TrexScript::message() const
{
    QMutexLocker lock(&mutex_);
    return message_;
}

QList<quint64> TrexScript::counters() const
{
    QMutexLocker lock(&mutex_);
    return counters_;
}

QList<quint64> TrexScript::rates() const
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

double TrexScript::seconds() const
{
    QMutexLocker lock(&mutex_);
    return seconds_;
}
