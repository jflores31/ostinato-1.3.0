/*
Copyright (C) 2014 Srivats P.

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

#ifndef _SETTINGS_H
#define _SETTINGS_H

#include <QSettings>
#include <QString>

extern QSettings *appSettings;

//
// General Section Keys
//
const QString kRateAccuracyKey("RateAccuracy");
const QString kRateAccuracyDefaultValue("High");

//
// RpcServer Section Keys
//
const QString kRpcServerAddress("RpcServer/Address");
const QString kRpcServerStopTxOnLastDisconnect(
        "RpcServer/StopTransmitOnLastDisconnect");
const QString kRpcServerToken("RpcServer/Token");
// Also accepted while the clients move to a new Token
const QString kRpcServerPreviousToken("RpcServer/PreviousToken");
const QString kRpcServerTls("RpcServer/Tls");       // off, optional, required
const QString kRpcServerTlsCertificate("RpcServer/TlsCertificate");

//
// PortList Section Keys
//
const QString kPortListIncludeKey("PortList/Include");
const QString kPortListExcludeKey("PortList/Exclude");

//
// PacketList Section Keys
//
const QString kPacketListMaxMemoryKey("PacketList/MaxMemory");

//
// Engines Section Keys
//
const QString kTrexPythonKey("Engines/TRex/Python");
const QString kTrexClientPathKey("Engines/TRex/ClientPath");
const QString kTrexServerKey("Engines/TRex/Server");
const QString kTrexPortsKey("Engines/TRex/Ports");
const QString kMoonGenPathKey("Engines/MoonGen/Path");
const QString kMoonGenPortsKey("Engines/MoonGen/Ports");

//
// Safety Section Keys: limits of what drone sends (server/safetypolicy.h)
//
const QString kSafetyMaxRateKey("Safety/MaxRate");             // Mbit/s
const QString kSafetyMaxPacketRateKey("Safety/MaxPacketRate"); // packets/s
const QString kSafetyMaxDurationKey("Safety/MaxDuration");     // seconds
const QString kSafetyAllowedTargetsKey("Safety/AllowedTargets");
const QString kSafetyAllowNonIpKey("Safety/AllowNonIp");

//
// Audit Section Keys: the log of what drone sends (common/auditlog.h)
//
const QString kAuditFolderKey("Audit/Folder");

//
// Internal Section Keys
//
const QString kInternalRxStatsFilterKey("Internal/RxStatsFilter");
#endif
