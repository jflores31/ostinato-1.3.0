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

#include "scriptbackend.h"
#include "trexsettings.h"

#include <QByteArray>
#include <QJsonObject>
#include <QList>
#include <QString>

EngineCapabilities trexStlCapabilities();

// The job file of ost_trex_run.py for the enabled streams; with a problem, an
// empty object, its text in *problem and its ValidationIssue code in *code
QJsonObject trexStlJob(const QList<const StreamBase*> &streams,
                       OstProto::TransmitMode mode, QString *problem,
                       QString *code = nullptr);

// What the backends of the ports of one TRex server share: TCP connections
// (ASTF) take all of it
struct TrexServer;

// Port 'trexPort' of a TRex server
class TrexStlBackend final : public ScriptBackend
{
public:
    // server: that of the other ports of it; null: there are no others
    TrexStlBackend(EnginePort *port, const TrexSettings &settings,
                   int trexPort, std::shared_ptr<TrexServer> server = {});

    EngineCapabilities capabilities() const override;
    BackendResult start() override;
    // Also while the connections of another port take the server
    bool isTransmitting() const override;
    BackendResult prepareAstf(const OstProto::AstfProfile &profile) override;
    QList<int> astfPorts() const override;
    int astfPort() const override;
    std::optional<OstProto::AstfStats> astfStats() const override;

protected:
    QByteArray makeJob(const QList<const StreamBase*> &streams,
                       OstProto::TransmitMode mode, QString *problem,
                       QString *code) const override;
    EngineScriptSpec scriptSpec() const override;

private:
    const TrexSettings settings_;
    const int trexPort_;
    const std::shared_ptr<TrexServer> server_;
};

// The ports of Engines/TRex/* in drone.ini, numbered from firstId; none, with
// why in *problem, if a value is wrong. The caller deletes them, backends first
QList<ScriptPort> createTrexPorts(const QSettings &settings,
                                  const QString &scriptPath, int firstId,
                                  QString *problem);

#endif
