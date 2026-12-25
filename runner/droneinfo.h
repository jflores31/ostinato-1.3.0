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

#ifndef _RUNNER_DRONE_INFO_H
#define _RUNNER_DRONE_INFO_H

// What ostinato-cli and the Controller both ask of a drone, and the rules for
// whom they send its token

#include "droneclient.h"

#include <QByteArray>
#include <QJsonObject>
#include <QString>

#include <optional>

// A token goes only to this machine or to the drone with the pinned certificate
bool tokenMayGoTo(const QString &host, const DroneAuth &auth);

// The SHA-256 of a certificate, 64 hexadecimal digits with or without ':', as
// DroneAuth::pinnedSha256 has it
std::optional<QByteArray> pinFromText(const QString &text);

// The ports of drone, as "ostinato-cli ports" writes them, to "ports" of 'doc'
// and what the user has to know to its "warnings". false: a call failed.
// maxPorts: no more than that many are asked about; 0: all drone names
bool describePorts(DroneClient &client, QJsonObject &doc, QString *error,
                   int timeoutMs = DroneClient::kCallTimeoutMs,
                   int maxPorts = 0);

// What drone says of itself (agent_json), to "agent" of 'doc': null if it does
// not say. false: a call failed
bool describeAgent(DroneClient &client, QJsonObject &doc, QString *error,
                   int timeoutMs = DroneClient::kCallTimeoutMs);

#endif
