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

#ifndef _ASTF_PROFILE_H
#define _ASTF_PROFILE_H

// What drone, and a client before it, accept of an OstProto.AstfProfile

#include "enginecapabilities.h"     // ValidationIssue, protocol.pb.h

#include <optional>
#include <utility>

// First and last address of an IPv4 network that TRex can be given; nullopt for
// anything else
std::optional<std::pair<quint32, quint32>> parseAstfNetwork(
    const QString &text);

// Every problem, one per field
QList<ValidationIssue> validateAstf(const OstProto::AstfProfile &profile);

#endif
