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

#ifndef _ENGINE_CAPABILITIES_H
#define _ENGINE_CAPABILITIES_H

// What a traffic engine can do (ADR-0005): drone writes the manifest of each
// port, the GUI and the CLI read it, and streams are checked against it

#include "protocol.pb.h"

#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

#include <optional>

// A manifest comes from the network: a longer one is not parsed
constexpr qsizetype kMaxManifestBytes = 64 * 1024;
// A capture gives one stream per packet
constexpr int kMaxValidationIssues = 100;

struct EngineCapabilities {
    QString engineId, engineVersion;
    QStringList platforms;                // empty: unknown (a 1.3.0 drone)
    bool tx = false, rx = false, statelessStreams = false, statefulTcp = false,
         programmable = false;
    QString hardwareTimestamps;           // "none" | "per-nic-capability"
    QStringList features;                 // other members of "features" that are true
    QStringList rateUnits, transmitModes, lengthModes, fieldModifiers, signatures;
    QList<int> protocols;                 // OstProto::Protocol::k
    int minFrameBytes = 0, maxFrameBytes = 0, maxPorts = 0;  // 0: unknown (null)
    QString timestampSource;              // "software" | "nic-hardware" | "none"
    std::optional<qint64> timestampResolutionNs;
    bool timestampAccuracyKnown = false;

    bool operator==(const EngineCapabilities &) const = default;
    QJsonObject toJson() const;
    // nullopt if a key is missing or of another type, named in *error; the keys
    // it does not know are ignored
    static std::optional<EngineCapabilities> fromJson(const QJsonObject &,
                                                      QString *error);
};

EngineCapabilities legacyCapabilities();  // a 1.3.0 drone

// The manifest of a port in the reply of getCapabilities. Without the port, or
// with a manifest that cannot be read: legacyCapabilities(), and the reason in
// *warning
EngineCapabilities portCapabilities(const OstProto::PortCapabilitiesList &,
                                    quint32 portId, QString *warning);

struct ValidationIssue { QString code, field, reason, recommendation; };

// The manifest of 1.3.0 with what this PCAP engine adds to it
EngineCapabilities pcapCapabilities();

// Why the length list of a stream cannot be used; empty if it can
QString lengthListProblem(const OstProto::StreamCore &);

// What the engine cannot do with these streams, at most kMaxValidationIssues.
// code: "unsupported_feature" or "invalid_value" (any stream) | "out_of_range"
// (enabled streams)
QList<ValidationIssue> validateStreams(const EngineCapabilities &,
                                       const OstProto::StreamConfigList &);

// validateStreams() without the out_of_range issues: what must not be sent.
// Lengths out of range are sent cut, with a warning, as in 1.3.0
QList<ValidationIssue> refusedStreams(const EngineCapabilities &,
                                      const OstProto::StreamConfigList &);

#endif
