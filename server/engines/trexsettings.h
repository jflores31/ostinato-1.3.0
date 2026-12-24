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

#ifndef _SERVER_TREX_SETTINGS_H
#define _SERVER_TREX_SETTINGS_H

#include "enginescript.h"

// The TRex server that both modes (STL and ASTF) use
struct TrexSettings
{
    QString python, script, clientPath, server = QStringLiteral("127.0.0.1");
    int silenceTimeoutMs = 10000, stopGraceMs = 5000;

    // 'arguments' go between those of the server and the job file
    EngineScriptSpec scriptSpec(const QStringList &arguments = {}) const
    {
        return {"TRex", python, "Engines/TRex/Python",
                QStringList{"-I", "-B", script, "--client-path=" + clientPath,
                            "--server=" + server} + arguments,
                "--job=", "job.json", {},
                "the TRex server may still be transmitting",
                silenceTimeoutMs, stopGraceMs,
                false};     // the server sends: the script must live to stop it
    }
};

#endif
