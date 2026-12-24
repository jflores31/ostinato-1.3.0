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

#ifndef _SERVER_TREX_ASTF_H
#define _SERVER_TREX_ASTF_H

// Stateful TCP traffic with TRex ASTF: a client and a server profile. Nothing
// of drone calls it yet

#include "enginescript.h"
#include "trexsettings.h"

#include <QJsonObject>

#include <memory>

struct AstfProfile
{
    QString clientNet, serverNet;       // "16.0.0.0/24"
    double connectionsPerSec = 0, durationSec = 0;
    quint32 requestBytes = 0, responseBytes = 0;
    quint16 serverPort = 80;
};

// Every problem, one per member
QList<ValidationIssue> validateAstf(const AstfProfile &profile);

QJsonObject trexAstfJob(const AstfProfile &profile);    // of a valid profile

struct AstfStats
{
    quint64 attempted = 0, established = 0, closed = 0, errors = 0;
    double seconds = 0;
};

// One run; from one thread
class TrexAstfRun
{
public:
    explicit TrexAstfRun(const TrexSettings &settings);
    ~TrexAstfRun();     // stop()

    BackendResult start(const AstfProfile &profile);
    bool isStarting() const;
    void requestStop();
    BackendResult stop();
    JobState state() const;
    AstfStats stats() const;
    QString failure() const;            // the script or TRex broke
    QString connectionErrors() const;   // of a run that ended; empty: none

private:
    Q_DISABLE_COPY_MOVE(TrexAstfRun)

    const TrexSettings settings_;
    std::unique_ptr<EngineScript> script_;
    JobState refused_ = JobState::Draft;    // while there is no script_
    bool stopped_ = false;                  // by us, not by itself
};

#endif
