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

// Stateful TCP traffic with TRex ASTF: the job of its script and what a run of
// it counted. TrexStlBackend runs it

#include "enginescript.h"
#include "protocol.pb.h"

#include <QJsonObject>

QJsonObject trexAstfJob(const OstProto::AstfProfile &profile);  // of a valid one

QStringList trexAstfCounters();     // of the lines of the script

// notes: the connections that failed, once the run ended. stopped: drone asked
// it to stop
OstProto::AstfStats trexAstfStats(const EngineScript &run, bool stopped);

#endif
