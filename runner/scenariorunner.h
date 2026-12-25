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

#ifndef _RUNNER_SCENARIO_RUNNER_H
#define _RUNNER_SCENARIO_RUNNER_H

// Checks and runs scenarios, without the command line. A call runs nested
// event loops in the thread that makes it: the main one or a QThread

#include "droneclient.h"
#include "scenario.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>

#include <functional>

enum class RunCode { Ok, Input, Connection, Refused, Timeout, Cancelled };

struct RunError {
    QString code, message;
    QJsonObject details;    // more members of "error": agent, port...
};

struct RunResult {
    RunCode code = RunCode::Ok;
    RunError error;         // unless Ok
    QJsonArray issues;      // of an invalid document
    QJsonObject report;     // "warnings", and the results if there are any
};

struct RunOptions {
    int timeoutMs = 300000;
    bool replaceStreams = false;
    QString leaseOwner;     // the other users of drone see it
    // Asked before a port is changed, before the start and while it sends. The
    // ports are stopped, and what they sent is reported. A call in flight ends
    // first: up to kBuildTimeoutMs for a long build
    std::function<bool()> isCancelled;
    // {"ports": [{"agent", "port": {"id", "name"}, "transmitting", "tx_pkts",
    // "tx_bytes", "rx_pkts", "rx_bytes"}]} since the start, once a second;
    // no "agent" with runStreams()
    std::function<void(const QJsonObject &)> progress;
};

class ScenarioRunner {
public:
    // By agent as a scenario writes it (normalizedAgent()); one that is not
    // there is not connected to
    explicit ScenarioRunner(QHash<QString, DroneAuth> agents);
    // Connects to the agents and checks every port; nothing is changed
    RunResult check(const Scenario &scenario);
    RunResult run(const Scenario &scenario, const RunOptions &options);

private:
    QHash<QString, DroneAuth> agents_;
};

// The streams of a file on one port of one drone (run --streams)
RunResult runStreams(const DroneAddress &address, const DroneAuth &auth,
                     const QString &port,
                     const OstProto::StreamConfigList &streams,
                     const RunOptions &options);

// What the runner and the command line both use

inline const QString kExactRatesFeature =
    QStringLiteral("exact_interleaved_rates");

// What the user must know of a command that goes on
void addWarning(QJsonObject &doc, const QString &text);
// The failure of the last call of 'client'
RunCode droneFailure(const DroneClient &client, RunResult &result,
                     const QString &message);
RunCode connectDrone(DroneClient &client, const DroneAddress &address,
                     const DroneAuth &auth, RunResult &result);
// The ports of drone, with their configuration. With maxPorts, no more than
// that many are asked about and returned, each once; *cut: drone named more
bool readPorts(DroneClient &client, OstProto::PortConfigList *ports,
               QString *error, int timeoutMs = DroneClient::kCallTimeoutMs,
               int maxPorts = 0, bool *cut = nullptr);
QString transmitMode(const OstProto::Port &port);
RunCode invalidScenario(RunResult &result,
                        const QList<ValidationIssue> &issues);

#endif
