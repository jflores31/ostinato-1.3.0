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

#include "clicommands.h"

#include "auditlog.h"
#include "enginecapabilities.h"
#include "framecutwarning.h"
#include "ostmfileformat.h"
#include "ostprotolib.h"
#include "packet.h"
#include "pcapfileformat.h"
#include "rpcframe.h"
#include "rpctoken.h"
#include "scenario.h"
#include "scenariorunner.h"
#include "schedulereport.h"
#include "version.h"

#include <QCommandLineParser>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>

#include <cmath>
#include <filesystem>

namespace {

const size_t kMaxAgentBytes = 256 * 1024;   // of agent_json

const char kUsage[] =
    "Usage:\n"
    "  ostinato-cli import <capture> -o <file.ostm> [--legacy-importer] "
    "[--via-pdml]\n"
    "  ostinato-cli export <file.ostm> -o <file.pcap|.pcapng>\n"
    "  ostinato-cli ports --drone host[:port] [connection]\n"
    "  ostinato-cli agents --drone host[:port] [connection]\n"
    "  ostinato-cli run --drone host[:port] --port <id|name> "
    "--streams <file.ostm>\n"
    "               [--replace-streams] [--timeout s] "
    "[--report file.json] [connection]\n"
    "  ostinato-cli run --scenario <file.json> [--replace-streams] "
    "[--timeout s]\n"
    "               [--report file.json] [--allow-agent host[:port]]... "
    "[connection]\n"
    "  ostinato-cli validate <file.json> [--online "
    "[--allow-agent host[:port]]...\n"
    "               [connection]]\n"
    "  ostinato-cli schedule <file.json> [--speed <Mbps>]\n"
    "  ostinato-cli audit verify <folder> [--contains <sha256>]\n"
    "  ostinato-cli --help | --version\n"
    "\n"
    "connection: [--token-file file] [--tls --pin <sha256>]\n"
    "The token may also come in the OSTINATO_DRONE_TOKEN variable. Without "
    "--tls --pin\na scenario sends it only to this machine and to the agents "
    "of --allow-agent.\n"
    "\n"
    "Every command writes one JSON document. Exit codes: 0 done, 1 usage, "
    "2 input,\n3 connection, 4 refused, 5 timeout.\n";

// What goes to stdout, and to --report
QByteArray document(const QJsonObject &doc)
{
    return QJsonDocument(doc).toJson(QJsonDocument::Compact) + '\n';
}

// The document of a command that failed
CliExit fail(QJsonObject &doc, CliExit exit, const QString &code,
             const QString &message)
{
    doc["ok"] = false;
    doc["error"] = QJsonObject{{"code", code}, {"message", message}};
    return exit;
}

CliExit usage(QJsonObject &doc, const QString &message)
{
    return fail(doc, CliExit::Usage, "usage", message + " (see --help)");
}

// The result of the runner in the document of a command: the only place that
// translates one into the other. The warnings go after those it already has
CliExit cliExit(const RunResult &result, QJsonObject &doc)
{
    addWarning(doc, result.report.value("warnings").toString());
    for (auto it = result.report.begin(); it != result.report.end(); ++it)
        if (it.key() != "warnings")
            doc.insert(it.key(), it.value());
    if (!result.issues.isEmpty())
        doc["issues"] = result.issues;

    CliExit exit = CliExit::Ok;
    switch (result.code) {
    case RunCode::Ok:
        return exit;
    case RunCode::Input:
        exit = CliExit::Input;
        break;
    case RunCode::Connection:
        exit = CliExit::Connection;
        break;
    case RunCode::Timeout:
        exit = CliExit::Timeout;
        break;
    case RunCode::Refused:
    case RunCode::Cancelled: // the CLI does not cancel
        exit = CliExit::Refused;
        break;
    }
    fail(doc, exit, result.error.code, result.error.message);
    QJsonObject error = doc["error"].toObject();
    for (auto it = result.error.details.begin();
            it != result.error.details.end(); ++it)
        error.insert(it.key(), it.value());
    doc["error"] = error;
    return exit;
}

// Also when the names differ: case on Windows, links
bool sameFile(const QString &a, const QString &b)
{
    std::error_code error;
    return std::filesystem::equivalent(QFileInfo(a).filesystemFilePath(),
                                       QFileInfo(b).filesystemFilePath(),
                                       error);
}

QString findTool(const QString &name)
{
    QString path = QStandardPaths::findExecutable(name);
#ifdef Q_OS_WIN
    if (path.isEmpty())
        path = QStandardPaths::findExecutable(
            name, {QStringLiteral("C:/Program Files/Wireshark")});
#endif
    return path;
}

CliExit importCommand(const QCommandLineParser &parser, QJsonObject &doc)
{
    const QString input = parser.positionalArguments().at(0);
    const QString output = parser.value("o");
    const bool legacy = parser.isSet("legacy-importer");
    const bool viaPdml = parser.isSet("via-pdml");

    if (legacy && viaPdml)
        return usage(doc, "--legacy-importer and --via-pdml exclude each other");
    if (!output.endsWith(".ostm", Qt::CaseInsensitive))
        return usage(doc, "-o takes a .ostm file");
    if (sameFile(input, output))
        return usage(doc, "-o is the input file");

    OstProtoLib::setExternalApplicationPaths(findTool("tshark"),
                                             findTool("gzip"));
    PcapFileFormat pcap;
    pcap.setImportOptions({{"ViaPdml", viaPdml},
                           {"UseLegacyImporter", legacy},
                           {"DoDiff", false},
                           {"RecalculateCksums", true}});
    OstProto::StreamConfigList streams;
    QString warnings; // of a successful open(), its error otherwise
    if (!pcap.open(input, streams, warnings))
        return fail(doc, CliExit::Input, "open_failed", warnings);

    streams.mutable_port_id()->set_id(0); // required, the importers leave it
    OstmFileFormat ostm;
    QString error;
    if (!ostm.save(streams, output, error))
        return fail(doc, CliExit::Input, "save_failed", error);

    doc["streams"] = streams.stream_size();
    addWarning(doc, warnings);
    return CliExit::Ok;
}

CliExit exportCommand(const QCommandLineParser &parser, QJsonObject &doc)
{
    const QString input = parser.positionalArguments().at(0);
    const QString output = parser.value("o");

    if (!output.endsWith(".pcap", Qt::CaseInsensitive)
            && !output.endsWith(".pcapng", Qt::CaseInsensitive))
        return usage(doc, "-o takes a .pcap or .pcapng file");
    if (sameFile(input, output))
        return usage(doc, "-o is the input file");

    OstProto::StreamConfigList streams;
    OstmFileFormat ostm;
    QString error;
    if (!ostm.open(input, streams, error))
        return fail(doc, CliExit::Input, "open_failed", error);
    addWarning(doc, error); // a file of a newer version
    PcapFileFormat pcap;
    if (!pcap.save(streams, output, error))
        return fail(doc, CliExit::Input, "save_failed", error);

    doc["streams"] = streams.stream_size();
    return CliExit::Ok;
}

// --tls with --pin
CliExit tlsOptions(const QCommandLineParser &parser, QJsonObject &doc,
                   DroneAuth *auth)
{
    auth->tls = parser.isSet("tls");
    if (auth->tls != parser.isSet("pin"))
        return usage(doc, "--tls and --pin go together");
    if (auth->tls) {
        static const QRegularExpression hex(
            QRegularExpression::anchoredPattern("[0-9a-fA-F]{64}"));
        const QString pin = parser.value("pin").remove(':');
        if (!hex.match(pin).hasMatch())
            return usage(doc, "--pin is the SHA-256 of a certificate");
        auth->pinnedSha256 =
            QByteArray::fromHex(pin.toLatin1()).toHex(':').toUpper();
    }
    return CliExit::Ok;
}

// The address of --drone, and --tls with --pin
CliExit connectionOptions(const QCommandLineParser &parser, QJsonObject &doc,
                          DroneAddress *address, DroneAuth *auth)
{
    if (!parseAgentAddress(parser.value("drone"), &address->host,
                           &address->port))
        return usage(doc, "--drone is host[:port]");
    return tlsOptions(parser, doc, auth);
}

// From --token-file, or from the environment
CliExit readToken(const QCommandLineParser &parser, QJsonObject &doc,
                  QByteArray *token)
{
    const qint64 kMaxBytes = 4096;
    // Always taken: it leaves the environment even when the file wins
    QString text = takeRpcTokenEnvironment();
    if (parser.isSet("token-file")) {
        QFile file(parser.value("token-file"));
        if (!file.open(QIODevice::ReadOnly))
            return fail(doc, CliExit::Input, "open_failed",
                        file.fileName() + ": " + file.errorString());
        QByteArray data = file.read(kMaxBytes + 1);
        if (data.size() > kMaxBytes)
            return fail(doc, CliExit::Input, "bad_token",
                        "the token file is over 4 KiB");
        if (data.endsWith('\n'))
            data.chop(1);
        if (data.endsWith('\r'))
            data.chop(1);
        text = QString::fromUtf8(data);
    }
    QString problem;
    if (!rpcTokenFromSetting(text, token, &problem))
        return fail(doc, CliExit::Input, "bad_token", "the token " + problem);
    return CliExit::Ok;
}

// A call to drone of this command that failed
CliExit failedCall(const DroneClient &client, QJsonObject &doc,
                   const QString &message)
{
    RunResult result;
    droneFailure(client, result, message);
    return cliExit(result, doc);
}

// The drone of --drone, connected
CliExit openDrone(const QCommandLineParser &parser, QJsonObject &doc,
                  DroneClient &client)
{
    DroneAddress address;
    DroneAuth auth;
    CliExit exit = connectionOptions(parser, doc, &address, &auth);
    if (exit == CliExit::Ok)
        exit = readToken(parser, doc, &auth.token);
    if (exit != CliExit::Ok)
        return exit;
    RunResult result;
    connectDrone(client, address, auth, result);
    return cliExit(result, doc);
}

CliExit portsCommand(const QCommandLineParser &parser, QJsonObject &doc)
{
    DroneClient client;
    const CliExit exit = openDrone(parser, doc, client);
    if (exit != CliExit::Ok)
        return exit;

    QString error;
    OstProto::PortConfigList ports;
    if (!readPorts(client, &ports, &error))
        return failedCall(client, doc, error);
    OstProto::PortIdList ids;
    for (const OstProto::Port &port : ports.port())
        *ids.add_port_id() = port.port_id();
    OstProto::PortStatsList stats; // for the link state
    if (!client.call(&OstProto::OstService::Stub::getStats, ids, &stats,
                     &error))
        return failedCall(client, doc, error);
    const bool manifests = client.grantedFeature(kRpcFeatureCapabilities);
    OstProto::PortCapabilitiesList capabilities;
    if (manifests
            && !client.call(&OstProto::OstService::Stub::getCapabilities, ids,
                            &capabilities, &error))
        return failedCall(client, doc, error);

    QJsonArray list;
    for (const OstProto::Port &port : ports.port()) {
        QString link = "unknown";
        QJsonValue lease(QJsonValue::Null);
        for (const OstProto::PortStats &s : stats.port_stats()) {
            if (s.port_id().id() != port.port_id().id())
                continue;
            if (s.state().has_lease_owner())
                lease = QJsonObject{
                    {"owner",
                     QString::fromStdString(s.state().lease_owner())},
                    {"ttl_ms", qint64(s.state().lease_ttl_ms())}};
            if (s.state().link_state() == OstProto::LinkStateUp)
                link = "up";
            else if (s.state().link_state() == OstProto::LinkStateDown)
                link = "down";
        }
        QString warning;
        const EngineCapabilities engine = manifests
            ? portCapabilities(capabilities, port.port_id().id(), &warning)
            : legacyCapabilities();
        if (!warning.isEmpty())
            addWarning(doc, QStringLiteral("port %1: %2")
                                .arg(port.port_id().id()).arg(warning));
        QJsonObject entry{
            {"id", qint64(port.port_id().id())},
            {"name", QString::fromStdString(port.name())},
            {"description", QString::fromStdString(port.description())},
            {"speed_mbps", port.speed()},
            {"mtu", qint64(port.mtu())},
            {"transmit_mode", transmitMode(port)},
            {"link", link},
            {"lease", lease},
            {"capabilities", engine.toJson()}};
        if (engine.features.contains(kExactRatesFeature))
            entry["exact_interleaved_rates"] = port.exact_interleaved_rates();
        list.append(entry);
    }
    doc["ports"] = list;
    return CliExit::Ok;
}

// What drone says of itself (agent_json)
CliExit agentsCommand(const QCommandLineParser &parser, QJsonObject &doc)
{
    DroneClient client;
    const CliExit exit = openDrone(parser, doc, client);
    if (exit != CliExit::Ok)
        return exit;

    OstProto::PortCapabilitiesList reply;
    QString error;
    if (client.grantedFeature(kRpcFeatureCapabilities)
            && !client.call(&OstProto::OstService::Stub::getCapabilities,
                            OstProto::PortIdList(), &reply, &error))
        return failedCall(client, doc, error);

    doc["agent"] = QJsonValue::Null;
    if (!reply.has_agent_json()) {
        addWarning(doc, "drone is too old to say what it is");
        return CliExit::Ok;
    }
    // from the network: nothing of it is trusted
    const std::string &text = reply.agent_json();
    if (text.size() > kMaxAgentBytes) {
        addWarning(doc, "what drone says of itself is over 256 KiB");
        return CliExit::Ok;
    }
    const QJsonDocument agent =
        QJsonDocument::fromJson(QByteArray::fromStdString(text));
    if (agent.isObject())
        doc["agent"] = agent.object();
    else
        addWarning(doc, "what drone says of itself is not a JSON object");
    return CliExit::Ok;
}

CliExit timeoutOption(const QCommandLineParser &parser, QJsonObject &doc,
                      int *seconds)
{
    *seconds = 300;
    if (!parser.isSet("timeout"))
        return CliExit::Ok;
    bool ok = false;
    *seconds = parser.value("timeout").toInt(&ok);
    if (!ok || *seconds < 1 || *seconds > 86400)
        return usage(doc, "--timeout is 1 to 86400 seconds");
    return CliExit::Ok;
}

CliExit openReport(const QCommandLineParser &parser, QSaveFile &report,
                   QJsonObject &doc)
{
    if (parser.isSet("report") && !report.open(QIODevice::WriteOnly))
        return fail(doc, CliExit::Input, "report_not_writable",
                    report.fileName() + ": " + report.errorString());
    return CliExit::Ok;
}

// An older report stays unless there are results
CliExit writeReport(QSaveFile &report, CliExit exit, QJsonObject &doc)
{
    if (report.isOpen()
            && (doc.contains("tx_pkts") || doc.contains("ports"))) {
        if (exit == CliExit::Ok)
            doc["ok"] = true;
        report.write(document(doc));
        if (!report.commit())
            return fail(doc, CliExit::Input, "report_not_writable",
                        report.fileName() + ": " + report.errorString());
    }
    return exit;
}

// A scenario that cannot be run, with what is wrong with it
CliExit refuseScenario(const QList<ValidationIssue> &issues, QJsonObject &doc)
{
    RunResult result;
    invalidScenario(result, issues);
    return cliExit(result, doc);
}

CliExit readScenario(const QString &path, Scenario *scenario, QJsonObject &doc)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return fail(doc, CliExit::Input, "open_failed",
                    path + ": " + file.errorString());
    QList<ValidationIssue> issues;
    const auto read =
        scenarioFromJson(file.read(kMaxScenarioBytes + 1), &issues);
    if (!read)
        return refuseScenario(issues, doc);
    *scenario = *read;
    return CliExit::Ok;
}

// The document may be of somebody else and name any address: the token goes
// only to this machine, to the drone with the pinned certificate or to an agent
// the user names
CliExit checkTokenAgents(const QCommandLineParser &parser,
                         const Scenario &scenario, const DroneAuth &auth,
                         QJsonObject &doc)
{
    QStringList allowed;
    for (const QString &value : parser.values("allow-agent")) {
        allowed << normalizedAgent(value);
        if (allowed.last().isEmpty())
            return usage(doc, "--allow-agent is host[:port]");
    }
    if (auth.token.isEmpty() || auth.tls) // --tls always has its --pin
        return CliExit::Ok;

    QStringList refused;
    for (const ScenarioPort &port : scenario.ports) {
        DroneAddress address;
        parseAgentAddress(port.agent, &address.host, &address.port);
        if (address.host != "localhost"
                && !QHostAddress(address.host).isLoopback()
                && !allowed.contains(port.agent)
                && !refused.contains(port.agent))
            refused << port.agent;
    }
    if (refused.isEmpty())
        return CliExit::Ok;
    const CliExit exit = fail(
        doc, CliExit::Input, "agent_not_allowed",
        "the scenario would send the token to the drones in 'agents': allow "
        "each one with --allow-agent, or use --tls --pin");
    QJsonObject details = doc["error"].toObject();
    details["agents"] = QJsonArray::fromStringList(refused);
    doc["error"] = details;
    return exit;
}

// The same connection for every agent of the scenario
QHash<QString, DroneAuth> agentAuths(const Scenario &scenario,
                                     const DroneAuth &auth)
{
    // shortcut: one token and one pin for every agent; take them per agent
    // when a scenario spans drones that do not share them
    QHash<QString, DroneAuth> agents;
    for (const ScenarioPort &port : scenario.ports)
        agents.insert(port.agent, auth);
    return agents;
}

CliExit validateCommand(const QCommandLineParser &parser, QJsonObject &doc)
{
    const bool online = parser.isSet("online");
    if (!online && (parser.isSet("token-file") || parser.isSet("tls")
                    || parser.isSet("pin") || parser.isSet("allow-agent")))
        return usage(doc, "the connection options go with --online");
    DroneAuth auth;
    CliExit exit = tlsOptions(parser, doc, &auth);
    if (exit == CliExit::Ok && online)
        exit = readToken(parser, doc, &auth.token);
    Scenario scenario;
    if (exit == CliExit::Ok)
        exit = readScenario(parser.positionalArguments().at(0), &scenario, doc);
    if (exit == CliExit::Ok && online) {
        exit = checkTokenAgents(parser, scenario, auth, doc);
        if (exit == CliExit::Ok)
            exit = cliExit(ScenarioRunner(agentAuths(scenario, auth))
                               .check(scenario), doc);
    }
    if (exit != CliExit::Ok)
        return exit;

    qint64 streams = 0;
    QStringList agents; // where a run connects
    for (const ScenarioPort &port : scenario.ports) {
        streams += port.streams.size();
        if (!agents.contains(port.agent))
            agents << port.agent;
    }
    doc["agents"] = QJsonArray::fromStringList(agents);
    doc["ports"] = qint64(scenario.ports.size());
    doc["streams"] = streams;
    return CliExit::Ok;
}

// What the schedule of each interleaved port of a scenario gives its streams;
// no drone is connected to
CliExit scheduleCommand(const QCommandLineParser &parser, QJsonObject &doc)
{
    std::optional<double> speed; // Mbps
    if (parser.isSet("speed")) {
        bool ok = false;
        speed = parser.value("speed").toDouble(&ok);
        if (!ok || !(*speed > 0) || !std::isfinite(*speed))
            return usage(doc, "--speed is a number of Mbps over 0");
    }
    Scenario scenario;
    const CliExit exit =
        readScenario(parser.positionalArguments().at(0), &scenario, doc);
    if (exit != CliExit::Ok)
        return exit;

    // The problems of every port before the first report
    QList<ValidationIssue> issues;
    QList<std::pair<qsizetype, OstProto::StreamConfigList>> interleaved;
    for (qsizetype p = 0; p < scenario.ports.size(); p++) {
        const ScenarioPort &port = scenario.ports.at(p);
        if (port.mode != OstProto::kInterleavedTransmit)
            continue;
        QList<ValidationIssue> found;
        // 0: the speed is not known
        interleaved.append(
            {p, scenarioStreams(port, speed.value_or(0), &found)});
        for (ValidationIssue &issue : found) {
            issue.field.prepend(QStringLiteral("ports[%1].").arg(p));
            if (!speed && issue.reason == "the speed of the port is not known")
                issue.recommendation =
                    "give --speed, or use pps, bps_l1 or bps_l2";
        }
        issues.append(found.mid(0, kMaxValidationIssues - issues.size()));
    }
    if (!issues.isEmpty())
        return refuseScenario(issues, doc);
    if (interleaved.isEmpty())
        return fail(doc, CliExit::Input, "no_interleaved_port",
                    "no port of the scenario is interleaved");

    QJsonArray ports;
    for (const auto &[p, streams] : interleaved) {
        const ScenarioPort &port = scenario.ports.at(p);
        QList<InterleavedRate> rates;
        QList<double> wireNs;
        QList<quint32> ids;
        for (const OstProto::Stream &stream : streams.stream()) {
            if (!stream.core().is_enabled())
                continue;
            const OstProto::StreamControl &control = stream.control();
            if (control.unit() == OstProto::StreamControl::e_su_bursts)
                rates.append({true, control.bursts_per_sec(),
                              control.packets_per_burst()});
            else
                rates.append({false, control.packets_per_sec()});
            // drone does not send frames with no data besides the FCS
            if (stream.core().len_mode() == OstProto::StreamCore::e_fl_fixed
                    && stream.core().frame_len() <= kFcsSize)
                rates.last().burstSize = 0;
            if (speed)
                wireNs.append((averageFrameLen(stream.core())
                               + Packet::kEthOverhead) * 8000 / *speed);
            ids.append(stream.stream_id().id());
        }

        const auto report =
            interleavedScheduleReport(rates, wireNs, port.exactRates);
        if (!report)
            return fail(
                doc, CliExit::Input, "schedule_too_long",
                QStringLiteral("ports[%1] (port %2 of %3): a turn of the "
                               "schedule has more than %4 packets, or more "
                               "than %5 steps by streams")
                    .arg(QString::number(p), port.port.left(200),
                         port.agent.left(200),
                         QString::number(kMaxReportPackets),
                         QString::number(kMaxReportVisits)));

        QJsonArray shares;
        bool starvation = false;
        for (qsizetype i = 0; i < ids.size(); i++) {
            const StreamShare &share = report->streams.at(i);
            starvation = starvation || share.starved;
            shares.append(QJsonObject{
                {"stream_id", qint64(ids.at(i))},
                {"packets", qint64(share.packets)},
                {"target_pps", share.targetPps},
                {"scheduled_pps", share.scheduledPps},
                {"deviation_pct", share.deviationPct
                     ? QJsonValue(*share.deviationPct) : QJsonValue()},
                {"max_gap_ns", double(share.maxGapNs)},
                {"starved", share.starved}});
        }
        ports.append(QJsonObject{
            {"agent", port.agent},
            {"port", port.port},
            {"exact_rates", port.exactRates},
            {"turn_ns", double(report->turnNs)},
            {"fairness", report->fairness},
            {"line_load_pct",
             speed ? QJsonValue(report->lineLoadPct) : QJsonValue()},
            {"order_hash", QStringLiteral("%1").arg(report->orderHash, 16, 16,
                                                    QLatin1Char('0'))},
            {"starvation", starvation},
            {"streams", shares}});
    }
    doc["ports"] = ports;
    return CliExit::Ok;
}

// Of run; 'input' is the file of --scenario or --streams
RunOptions runOptions(const QCommandLineParser &parser, const QString &input,
                      int timeoutSeconds)
{
    RunOptions options;
    options.timeoutMs = timeoutSeconds * 1000; // at most 86400 s
    options.replaceStreams = parser.isSet("replace-streams");
    // The other users of the drone see it: the file without its path
    options.leaseOwner =
        QStringLiteral("ostinato-cli: ") + QFileInfo(input).fileName();
    return options;
}

// run --scenario
CliExit scenarioCommand(const QCommandLineParser &parser, QJsonObject &doc)
{
    if (parser.isSet("drone") || parser.isSet("port")
            || parser.isSet("streams"))
        return usage(doc,
                     "--scenario excludes --drone, --port and --streams");
    DroneAuth auth;
    int timeoutSeconds = 0;
    CliExit exit = tlsOptions(parser, doc, &auth);
    if (exit == CliExit::Ok)
        exit = timeoutOption(parser, doc, &timeoutSeconds);
    if (exit != CliExit::Ok)
        return exit;
    const QString input = parser.value("scenario");
    const QString reportPath = parser.value("report");
    if (parser.isSet("report")
            && (sameFile(reportPath, input)
                || sameFile(reportPath, parser.value("token-file"))))
        return usage(doc, "--report is an input file");

    // Whatever can fail on this side does it before any drone is touched
    Scenario scenario;
    exit = readScenario(input, &scenario, doc);
    if (exit == CliExit::Ok)
        exit = readToken(parser, doc, &auth.token);
    QSaveFile report(reportPath);
    if (exit == CliExit::Ok)
        exit = openReport(parser, report, doc);
    if (exit != CliExit::Ok)
        return exit;

    exit = checkTokenAgents(parser, scenario, auth, doc);
    if (exit == CliExit::Ok)
        exit = cliExit(ScenarioRunner(agentAuths(scenario, auth))
                           .run(scenario,
                                runOptions(parser, input, timeoutSeconds)),
                       doc);
    return writeReport(report, exit, doc);
}

CliExit transmitCommand(const QCommandLineParser &parser, QJsonObject &doc)
{
    if (parser.isSet("scenario"))
        return scenarioCommand(parser, doc);
    if (parser.isSet("allow-agent"))
        return usage(doc, "--allow-agent goes with --scenario");
    for (const char *option : {"drone", "port", "streams"})
        if (!parser.isSet(option))
            return usage(doc, QStringLiteral("an option is missing: ")
                                  + option);

    DroneAddress address;
    DroneAuth auth;
    int timeoutSeconds = 0;
    CliExit exit = connectionOptions(parser, doc, &address, &auth);
    if (exit == CliExit::Ok)
        exit = timeoutOption(parser, doc, &timeoutSeconds);
    if (exit != CliExit::Ok)
        return exit;
    const QString input = parser.value("streams");
    const QString reportPath = parser.value("report");
    if (parser.isSet("report")
            && (sameFile(reportPath, input)
                || sameFile(reportPath, parser.value("token-file"))))
        return usage(doc, "--report is an input file");

    // Whatever can fail on this side does it before drone is touched
    exit = readToken(parser, doc, &auth.token);
    if (exit != CliExit::Ok)
        return exit;
    OstProto::StreamConfigList streams;
    OstmFileFormat ostm;
    QString error;
    if (!ostm.open(input, streams, error))
        return fail(doc, CliExit::Input, "open_failed", error);
    if (!streams.stream_size())
        return fail(doc, CliExit::Input, "no_streams",
                    input + " has no streams");
    addWarning(doc, error); // a file of a newer version
    addWarning(doc, frameCutWarning(streams.stream()));
    QSaveFile report(reportPath);
    exit = openReport(parser, report, doc);
    if (exit != CliExit::Ok)
        return exit;

    exit = cliExit(runStreams(address, auth, parser.value("port"), streams,
                              runOptions(parser, input, timeoutSeconds)),
                   doc);
    return writeReport(report, exit, doc);
}

// The log of drone, checked where its files are: no drone is connected to
CliExit auditCommand(const QCommandLineParser &parser, QJsonObject &doc)
{
    const QStringList files = parser.positionalArguments();
    if (files.at(0) != "verify")
        return usage(doc, "audit takes verify and a folder");
    QByteArray wanted;
    if (parser.isSet("contains")) {
        static const QRegularExpression hex(
            QRegularExpression::anchoredPattern("[0-9a-fA-F]{64}"));
        const QString text = parser.value("contains");
        if (!hex.match(text).hasMatch())
            return usage(doc, "--contains is the SHA-256 of a line");
        wanted = text.toLatin1().toLower();
    }

    const AuditLog::Check check = AuditLog::verify(files.at(1), wanted);
    if (!check.ok && check.badFile.isEmpty())
        return fail(doc, CliExit::Input, "open_failed",
                    QStringLiteral("%1: %2").arg(files.at(1), check.problem));
    if (!check.ok) {
        const CliExit exit = fail(
            doc, CliExit::Input, "audit_broken",
            QStringLiteral("%1, line %2: %3").arg(
                check.badFile, QString::number(check.badLine), check.problem));
        QJsonObject details = doc["error"].toObject();
        details["file"] = check.badFile;
        details["line"] = check.badLine;
        doc["error"] = details;
        return exit;
    }
    if (check.cutBytes)
        addWarning(doc, QStringLiteral("the log ends with %1 bytes that are "
                                       "not a whole line: drone may be "
                                       "writing them").arg(check.cutBytes));
    if (!wanted.isEmpty() && !check.contains)
        return fail(doc, CliExit::Input, "hash_not_found",
                    "no line of the log has that SHA-256");
    doc["files"] = check.files;
    doc["entries"] = check.entries;
    doc["last_hash"] = QString::fromLatin1(check.lastHash);
    return CliExit::Ok;
}

struct Command
{
    const char *name;
    int files;              // positional arguments
    QStringList options;    // the ones it takes
    CliExit (*run)(const QCommandLineParser &, QJsonObject &);
};

CliExit runCommand(const QStringList &arguments, QJsonObject &doc)
{
    const Command commands[] = {
        {"import", 1, {"o", "legacy-importer", "via-pdml"}, importCommand},
        {"export", 1, {"o"}, exportCommand},
        {"ports", 0, {"drone", "token-file", "tls", "pin"}, portsCommand},
        {"agents", 0, {"drone", "token-file", "tls", "pin"}, agentsCommand},
        {"run", 0, {"drone", "port", "streams", "scenario", "replace-streams",
                    "timeout", "report", "allow-agent", "token-file", "tls",
                    "pin"},
         transmitCommand},
        {"validate", 1, {"online", "allow-agent", "token-file", "tls", "pin"},
         validateCommand},
        {"schedule", 1, {"speed"}, scheduleCommand},
        {"audit", 2, {"contains"}, auditCommand},
    };

    const QString name = arguments.value(1);
    const Command *command = nullptr;
    for (const Command &c : commands)
        if (name == QLatin1String(c.name))
            command = &c;
    // Only a known command goes back: anything else may be a secret
    doc["command"] = command ? name : QString();
    if (!command)
        return usage(doc, "unknown command");

    QCommandLineParser parser;
    for (const QString &option : command->options) {
        const bool flag = option == "legacy-importer" || option == "via-pdml"
            || option == "replace-streams" || option == "tls"
            || option == "online";
        parser.addOption(flag ? QCommandLineOption(option)
                              : QCommandLineOption(option, QString(), "value"));
    }

    QStringList rest = arguments;
    rest.removeAt(1); // the command
    if (!parser.parse(rest))
        return usage(doc, parser.errorText());
    if (parser.positionalArguments().size() != command->files)
        return usage(doc, "wrong number of files");
    for (const QString &required : {"o", "drone", "port", "streams"})
        if (command->options.contains(required) && !parser.isSet(required)
                && !command->options.contains("scenario")) // run checks
            return usage(doc, "an option is missing: " + required);

    return command->run(parser, doc);
}

} // namespace

CliExit cliMain(const QStringList &arguments, QTextStream &out,
                QTextStream &err)
{
    Q_UNUSED(err); // logs go to stderr through the message handler

    if (arguments.contains("--help") || arguments.contains("-h")) {
        out << kUsage;
        return CliExit::Ok;
    }
    if (arguments.contains("--version")) {
        out << "ostinato-cli " << version << " " << revision << "\n";
        return CliExit::Ok;
    }

    QJsonObject doc;
    const CliExit exit = runCommand(arguments, doc);
    if (!doc.contains("ok"))
        doc["ok"] = true;
    out << QString::fromUtf8(document(doc));
    out.flush();
    return exit;
}
