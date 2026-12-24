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

#ifndef _SERVER_TREX_STL_H
#define _SERVER_TREX_STL_H

#include "engineport.h"
#include "trafficbackend.h"
#include "trexscript.h"

#include <QByteArray>
#include <QJsonObject>
#include <QList>
#include <QString>

#include <memory>

class QSettings;
class StreamBase;

EngineCapabilities trexStlCapabilities();

// The job file of ost_trex_run.py for the enabled streams; with a problem, an
// empty object, its text in *problem and its ValidationIssue code in *code
QJsonObject trexStlJob(const QList<const StreamBase*> &streams,
                       OstProto::TransmitMode mode, QString *problem,
                       QString *code = nullptr);

// Port 'trexPort' of a TRex server. It does not own the EnginePort, which must
// outlive it. Used under the lock of the port; the const methods can be called
// from several threads at once
class TrexStlBackend final : public TrafficBackend, public EngineRun
{
public:
    TrexStlBackend(EnginePort *port, const TrexSettings &settings,
                   int trexPort);
    ~TrexStlBackend() override;     // cleanup()

    EngineCapabilities capabilities() const override;
    QList<ValidationIssue> validate() const override;
    BackendResult prepare() override;
    BackendResult start() override;
    BackendResult stop() override;
    BackendStats snapshot() const override;
    JobState state() const override;
    void cleanup() override;
    bool isStarting() const override;
    void requestStop() override;
    QString failure() const override;

    bool isTransmitting() const override;
    EngineCounters counters() const override;
    double lastDuration() const override;
    EngineCounters rates() const override;

private:
    QList<const StreamBase*> streams() const;
    void retire();  // keeps what the last transmission counted

    EnginePort *port_;
    const TrexSettings settings_;
    const int trexPort_;
    JobLifecycle job_;          // up to the launch of the script
    QByteArray json_;           // made by prepare()
    EngineCounters total_;      // of the transmissions before run_
    double lastSeconds_ = 0;    // of the transmission before run_
    std::unique_ptr<TrexScript> run_;   // one transmission
};

struct TrexPort { EnginePort *port; TrexStlBackend *backend; };

// The ports of Engines/TRex/* in drone.ini, numbered from firstId; none, with
// why in *problem, if a value is wrong. The caller deletes them, backends first
QList<TrexPort> createTrexPorts(const QSettings &settings,
                                const QString &scriptPath, int firstId,
                                QString *problem);

#endif
