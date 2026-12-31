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
#include "rpcframe.h"
#include "scenario.h"

#include <QDeadlineTimer>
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

// A lease of one port that drone granted before the run, for the run to go on
// with: it renews it and gives it back
struct BorrowedLease {
    QString agent;          // as the scenario writes it
    quint32 portId = 0;
    QByteArray id;          // drone's lease_id: never in a message or report
    int ttlSec = 0;         // what it is given back with
};

// One drone has again with its term; the others ended or were left to expire
struct ReturnedLease {
    QString agent;
    quint32 portId = 0;
    QDeadlineTimer expires; // counted from before drone was asked
};

struct RunResult {
    RunCode code = RunCode::Ok;
    RunError error;         // unless Ok
    QJsonArray issues;      // of an invalid document
    QJsonObject report;     // "warnings", and the results if there are any
    QList<ReturnedLease> returned;  // of RunOptions::borrowed
    // How many of 'borrowed', in order, drone was asked for. The others are as
    // they were: the run ended before
    qsizetype borrowedAsked = 0;
};

// Where a run is, in this order; Stopping only when something has to be stopped
enum class RunPhase { Validating, Reserving, Preparing, Running, Stopping };

struct RunOptions {
    int timeoutMs = 300000;
    bool replaceStreams = false;
    QString leaseOwner;     // the other users of drone see it
    // Asked before a port is changed, between one start and the next, and while
    // it sends. The ports are stopped, and what they sent is reported. A call in
    // flight ends first: up to kBuildTimeoutMs for a long build
    std::function<bool()> isCancelled;
    // {"ports": [{"agent", "port": {"id", "name"}, "transmitting", "tx_pkts",
    // "tx_bytes", "rx_pkts", "rx_bytes"}]} since the start, once a second;
    // no "agent" with runStreams(). A port with ASTF has "astf" too
    std::function<void(const QJsonObject &)> progress;
    std::function<void(RunPhase)> phase; // only told
    // A drone without port leases ends the run before anything is changed:
    // nothing would stop its traffic if this side died
    bool requireLease = false;
    // The wait for getStats, startTransmit (or startAstf), renewLease and
    // stopTransmit from the start of the transmission until all is stopped, and
    // for the renewals of 'borrowed' before and after. The stop of an external
    // engine gets kCallTimeoutMs whatever this says: it waits for the process
    int callTimeoutMs = DroneClient::kCallTimeoutMs;
    // Asked of each port by a scenario, on the wire; 0: no limit
    double maxBitsPerSec = 0;
    // Ask the stream stats of the scenario's own signatures, kGuidsPerCall a
    // call, so that no reply grows with the traffic of others
    bool ownStreamsOnly = false;
    // Renewed in this order before any port is checked. run() only
    QList<BorrowedLease> borrowed;
};

constexpr int kGuidsPerCall = 1000;

// What a port of a scenario takes, checked against what the port is
struct PortFit {
    OstProto::StreamConfigList streams; // to send
    std::optional<bool> exactRates;     // to set; unset: as the port has it
    QList<ValidationIssue> issues;      // 'field' names it in the document
};

// No drone is asked. 'index' is that of the port in the scenario; speedMbps is 0
// if the port does not know it
PortFit checkFit(const ScenarioPort &wanted, qsizetype index,
                 std::optional<quint64> seed, double speedMbps,
                 const EngineCapabilities &engine, double maxBitsPerSec = 0);
// Whether the port is the one a scenario names: a number is an id, anything
// else the exact name
bool isWantedPort(quint32 id, const QString &name, const QString &wanted);

class ScenarioRunner {
public:
    // By agent as a scenario writes it (normalizedAgent()); one that is not
    // there is not connected to. A longer message of a drone loses it
    explicit ScenarioRunner(QHash<QString, DroneAuth> agents,
                            quint32 maxMessageBytes = kMaxRpcMsgLen);
    // Connects to the agents and checks every port; nothing is changed
    RunResult check(const Scenario &scenario);
    RunResult run(const Scenario &scenario, const RunOptions &options);

private:
    QHash<QString, DroneAuth> agents_;
    quint32 maxMessageBytes_;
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
                     const DroneAuth &auth, RunResult &result,
                     quint32 maxMessageBytes = kMaxRpcMsgLen);
// The ports of drone, with their configuration. With maxPorts, no more than
// that many are asked about and returned, each once; *cut: drone named more
bool readPorts(DroneClient &client, OstProto::PortConfigList *ports,
               QString *error, int timeoutMs = DroneClient::kCallTimeoutMs,
               int maxPorts = 0, bool *cut = nullptr);
QString transmitMode(const OstProto::Port &port);
RunCode invalidScenario(RunResult &result,
                        const QList<ValidationIssue> &issues);

#endif
