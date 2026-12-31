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

#ifndef _SCENARIO_H
#define _SCENARIO_H

// A versioned JSON document of what each port of each drone transmits
// (docs/next/SCENARIO_FORMAT.md)

#include "enginecapabilities.h"
#include "protocol.pb.h"

#include <QByteArray>
#include <QList>
#include <QString>

#include <optional>

constexpr qsizetype kMaxScenarioBytes = 16 * 1024 * 1024;
constexpr int kMaxScenarioPorts = 64;
constexpr int kMaxScenarioStreams = 100000; // of one port

struct ScenarioRate {
    enum Unit { Pps, BpsL1, BpsL2, LinePercent };
    double value = 0;
    Unit unit = Pps;
};

struct ScenarioStream {
    OstProto::Stream stream;
    std::optional<ScenarioRate> rate;
    std::optional<double> durationSec;
};

struct ScenarioPort {
    QString agent; // "host:port"
    QString port;  // port name or id
    OstProto::TransmitMode mode = OstProto::kSequentialTransmit;
    QList<ScenarioStream> streams;
    // TCP connections in place of the streams: such a port has none, and
    // neither its mode nor its stream statistics are touched
    std::optional<OstProto::AstfProfile> astf;
    bool streamStats = false; // turn them on, and report them
    bool exactRates = false;  // only of an interleaved port

    bool receiveOnly() const
    {
        return streamStats && streams.isEmpty() && !astf;
    }
};

struct Scenario {
    int version = 1;
    // Kept apart from the streams, so that the document is written as read
    std::optional<quint64> seed;
    QList<ScenarioPort> ports;
};

// host, host:port, [ipv6] or [ipv6]:port; *port is left alone without one
bool parseAgentAddress(const QString &text, QString *host, quint16 *port);
// "host:port" in lower case, so that an agent is written one way (but for the
// interface of an IPv6 link-local address: it has case); empty if bad
QString normalizedAgent(const QString &text);

// The average frame length of the stream, FCS included
double averageFrameLen(const OstProto::StreamCore &);
// The packets per second the enabled streams ask of a port, as drone sends
// them; nullopt with a stream at top speed or with no packet
std::optional<double> targetPps(const OstProto::StreamConfigList &,
                                OstProto::TransmitMode);

// All the checks of the document; nullopt with at least one issue
std::optional<Scenario> scenarioFromJson(const QByteArray &json,
                                         QList<ValidationIssue> *issues);
QByteArray scenarioToJson(const Scenario &);
// The checks that need no drone
QList<ValidationIssue> validateScenario(const Scenario &);
// The streams of the port with 'rate' and 'duration_sec' applied; what cannot
// be applied goes to *issues, with 'field' relative to the port. With a seed of
// the port, the streams without one of their own get theirs from it
OstProto::StreamConfigList scenarioStreams(
    const ScenarioPort &, double portSpeedMbps,
    QList<ValidationIssue> *issues,
    std::optional<quint64> portSeed = std::nullopt);

#endif
