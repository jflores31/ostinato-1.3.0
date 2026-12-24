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

#ifndef _SERVER_MOONGEN_H
#define _SERVER_MOONGEN_H

// Transmission with MoonGen: what it can do and the script drone runs with it

#include "scriptbackend.h"

#include <QByteArray>
#include <QList>
#include <QString>

class QSettings;
class StreamBase;

EngineCapabilities moonGenCapabilities();

// luaTemplate (moongen/ost_moongen.lua.in) filled in to send the enabled
// streams on DPDK port 'device'. Empty without a problem: there is nothing to
// send; with one, its text is in *problem and its ValidationIssue code in *code
QByteArray moonGenScript(const QByteArray &luaTemplate, int device,
                         const QList<const StreamBase*> &streams,
                         OstProto::TransmitMode mode, QString *problem,
                         QString *code);

// Engines/MoonGen/* of drone.ini and the times its script gets
struct MoonGenSettings
{
    QString path, templatePath;     // of MoonGen and of the script of drone
    int silenceTimeoutMs = 10000, stopGraceMs = 5000;
};

// DPDK port 'device' of MoonGen. Only one of these ports transmits at a time:
// a DPDK process takes every card of the computer
class MoonGenBackend final : public ScriptBackend
{
public:
    MoonGenBackend(EnginePort *port, const MoonGenSettings &settings,
                   int device);

    EngineCapabilities capabilities() const override;
    BackendResult start() override;

protected:
    QByteArray makeJob(const QList<const StreamBase*> &streams,
                       OstProto::TransmitMode mode, QString *problem,
                       QString *code) const override;
    EngineScriptSpec scriptSpec() const override;

private:
    const MoonGenSettings settings_;
    const int device_;
};

// The ports of Engines/MoonGen/* in drone.ini, numbered from firstId; none,
// with why in *problem, if a value is wrong. The caller deletes them, backends
// first
QList<ScriptPort> createMoonGenPorts(const QSettings &settings,
                                     const QString &templatePath, int firstId,
                                     QString *problem);

#endif
