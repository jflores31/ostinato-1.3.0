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

#ifndef _SERVER_TREX_SCRIPT_H
#define _SERVER_TREX_SCRIPT_H

// What the TRex adapters share: the settings, the lines of ost_trex_run.py and
// the life of one run of that script

#include "externaljob.h"
#include "trafficbackend.h"

#include <QByteArray>
#include <QList>
#include <QMutex>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>

#include <optional>

struct TrexSettings
{
    QString python, script, clientPath, server = QStringLiteral("127.0.0.1");
    int silenceTimeoutMs = 10000, stopGraceMs = 5000;
};

// One line of ost_trex_run.py
struct TrexEvent
{
    enum Kind { Running, Stats, End, Error };
    Kind kind = Running;
    QList<quint64> counters;    // Stats and End, in the order of the names
    double seconds = 0;         // Stats and End
    QString message;    // Error; of End, what went wrong inside, or empty
};

// nullopt for a line that cannot be trusted
std::optional<TrexEvent> parseTrexEvent(const QByteArray &line,
                                        const QStringList &counterNames);

// One transmission: one object each. The const methods can be called from
// several threads at once
class TrexScript
{
public:
    TrexScript(const TrexSettings &settings, const QStringList &counterNames);

    // Once. Empty, or why it was not started
    QString start(const QByteArray &job, const QStringList &arguments);
    void requestStop();
    void waitForEnd();
    bool stopRequested() const { return stopRequested_; }
    bool isStarting() const;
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

    const TrexSettings settings_;
    const QStringList names_;
    QTemporaryDir dir_;         // the job file
    bool running_ = false, ended_ = false, stopRequested_ = false;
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
