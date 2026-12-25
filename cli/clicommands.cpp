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
#include "droneclient.h"
#include "enginecapabilities.h"
#include "framecutwarning.h"
#include "ostmfileformat.h"
#include "ostprotolib.h"
#include "packet.h"
#include "pcapfileformat.h"
#include "ratelayers.h"
#include "rpcframe.h"
#include "rpctoken.h"
#include "scenario.h"
#include "schedulereport.h"
#include "streamrandom.h"
#include "version.h"

#include <QCommandLineParser>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <map>

namespace {

const int kConnectTimeoutMs = 4000;
const int kPollMs = 100;
const int kMaxStopMs = 5000;
// drone copies the counters of the TX thread to the port once a second
// (server/pcaptxstats.cpp): a reading is settled when the next one, 1.2 s
// later, is the same
const int kSettleMs = 1200;
const int kSettleTries = 10;
const size_t kMaxAgentBytes = 256 * 1024;   // of agent_json
const QString kExactRatesFeature = QStringLiteral("exact_interleaved_rates");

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

// What the user must know of a command that goes on
void addWarning(QJsonObject &doc, const QString &text)
{
    if (text.isEmpty())
        return;
    const QString before = doc.value("warnings").toString();
    doc["warnings"] = before.isEmpty() ? text.trimmed()
                                       : before + '\n' + text.trimmed();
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

CliExit droneFailure(const DroneClient &client, QJsonObject &doc,
                     const QString &message)
{
    const bool refused = client.errorCode() == "drone_refused"
        || !DroneClient::leaseCode(client.errorCode().toStdString()).isEmpty();
    return fail(doc, refused ? CliExit::Refused : CliExit::Connection,
                client.errorCode(), message);
}

CliExit connectDrone(DroneClient &client, const DroneAddress &address,
                     const DroneAuth &auth, QJsonObject &doc)
{
    QString error;
    if (client.connectTo(address, auth, kConnectTimeoutMs, &error))
        return CliExit::Ok;
    const CliExit exit = droneFailure(client, doc, error);
    if (client.errorCode() == "tls_pin_mismatch") {
        QJsonObject details = doc["error"].toObject();
        details["pinned"] = QString::fromLatin1(auth.pinnedSha256);
        details["presented"] = QString::fromLatin1(client.presentedSha256());
        doc["error"] = details;
    }
    return exit;
}

// The ports of drone, with their configuration
bool readPorts(DroneClient &client, OstProto::PortConfigList *ports,
               QString *error)
{
    OstProto::PortIdList ids;
    return client.call(&OstProto::OstService::Stub::getPortIdList,
                       OstProto::Void(), &ids, error)
        && client.call(&OstProto::OstService::Stub::getPortConfig, ids, ports,
                       error);
}

QString transmitMode(const OstProto::Port &port)
{
    return port.transmit_mode() == OstProto::kInterleavedTransmit
        ? "interleaved" : "sequential";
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
    return connectDrone(client, address, auth, doc);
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
        return droneFailure(client, doc, error);
    OstProto::PortIdList ids;
    for (const OstProto::Port &port : ports.port())
        *ids.add_port_id() = port.port_id();
    OstProto::PortStatsList stats; // for the link state
    if (!client.call(&OstProto::OstService::Stub::getStats, ids, &stats,
                     &error))
        return droneFailure(client, doc, error);
    const bool manifests = client.grantedFeature(kRpcFeatureCapabilities);
    OstProto::PortCapabilitiesList capabilities;
    if (manifests
            && !client.call(&OstProto::OstService::Stub::getCapabilities, ids,
                            &capabilities, &error))
        return droneFailure(client, doc, error);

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
        return droneFailure(client, doc, error);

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

void waitMs(int ms)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

// A call that answers an Ack; 'refusal' is the error.code of a kRpcError
template <typename Request>
CliExit ackCall(DroneClient &client,
                void (OstProto::OstService::Stub::*method)(
                    google::protobuf::RpcController *, const Request *,
                    OstProto::Ack *, google::protobuf::Closure *),
                const Request &request, QJsonObject &doc,
                int timeoutMs = DroneClient::kCallTimeoutMs,
                const char *refusal = "drone_refused")
{
    OstProto::Ack ack;
    QString error;
    if (!client.call(method, request, &ack, &error, timeoutMs))
        return droneFailure(client, doc, error);
    if (ack.status() != OstProto::Ack::kRpcSuccess) {
        const QString lease = DroneClient::leaseCode(ack.error_code());
        if (lease == "lease_expired")
            client.setLeaseLost();
        return fail(doc, CliExit::Refused,
                    lease.isEmpty() ? QString(refusal) : lease,
                    QString::fromStdString(ack.notes()));
    }
    return CliExit::Ok;
}

CliExit readPortStats(DroneClient &client, quint32 portId,
                      OstProto::PortStats *stats, QJsonObject &doc)
{
    OstProto::PortIdList ids;
    ids.add_port_id()->set_id(portId);
    OstProto::PortStatsList list;
    QString error;
    if (!client.call(&OstProto::OstService::Stub::getStats, ids, &list,
                     &error))
        return droneFailure(client, doc, error);
    if (list.port_stats_size() != 1) // drone leaves out unknown ports
        return fail(doc, CliExit::Refused, "drone_refused",
                    "drone has no stats for the port");
    *stats = list.port_stats(0);
    return CliExit::Ok;
}

// One port of a run
struct Target
{
    DroneClient *client = nullptr;
    QString agent;              // of a scenario; empty for --streams
    QString wanted;             // the id or the name of the port
    OstProto::Port port;        // as drone has it
    OstProto::TransmitMode mode = OstProto::kSequentialTransmit; // to set
    bool exactRates = false;    // to set, as the mode
    OstProto::StreamConfigList streams;
    OstProto::StreamIdList old; // the streams it has
    OstProto::PortStats before, stats;
    double seconds = 0;
    bool started = false;
    bool streamStats = false;   // of the scenario: turned on and reported
    bool receive = false;       // and nothing else: it is not started
    bool externalEngine = false; // as the manifest of the port says
};

// The port a failure of a scenario is about; --streams has only one
CliExit named(const Target &t, CliExit exit, QJsonObject &doc)
{
    if (exit != CliExit::Ok && !t.agent.isEmpty()) {
        QJsonObject error = doc["error"].toObject();
        error["agent"] = t.agent.left(200);
        if (!t.wanted.isEmpty())
            error["port"] = t.wanted.left(200);
        doc["error"] = error;
    }
    return exit;
}

OstProto::PortIdList portIdList(const Target &t)
{
    OstProto::PortIdList list;
    *list.add_port_id() = t.port.port_id();
    return list;
}

CliExit findPort(Target &t, QJsonObject &doc)
{
    QString error;
    OstProto::PortConfigList ports;
    if (!readPorts(*t.client, &ports, &error))
        return droneFailure(*t.client, doc, error);

    // A number is an id, anything else the exact name
    bool isId = false;
    const uint wantedId = t.wanted.toUInt(&isId);
    for (const OstProto::Port &port : ports.port()) {
        if (isId ? port.port_id().id() == wantedId
                 : QString::fromStdString(port.name()) == t.wanted) {
            t.port = port;
            t.mode = port.transmit_mode();
            t.exactRates = port.exact_interleaved_rates();
            return CliExit::Ok;
        }
    }
    return fail(doc, CliExit::Input, "port_not_found",
                "drone has no port " + t.wanted.left(200));
}

// The port is free to take the streams
CliExit checkIdle(Target &t, bool replaceStreams, QJsonObject &doc)
{
    const CliExit exit =
        readPortStats(*t.client, t.port.port_id().id(), &t.before, doc);
    if (exit != CliExit::Ok)
        return exit;
    // Before the transmit, and also for a port that only receives: drone
    // does not let us clear its stream statistics
    if (t.before.state().has_lease_owner())
        return fail(doc, CliExit::Refused, "port_leased",
                    QStringLiteral("the port is leased by \"%1\"").arg(
                        QString::fromStdString(t.before.state().lease_owner())
                            .left(200)));
    if (t.before.state().is_transmit_on())
        return fail(doc, CliExit::Refused, "port_busy",
                    "the port is transmitting");
    if (t.receive) // its streams stay
        return CliExit::Ok;
    QString error;
    if (!t.client->call(&OstProto::OstService::Stub::getStreamIdList,
                        t.port.port_id(), &t.old, &error))
        return droneFailure(*t.client, doc, error);
    if (t.old.stream_id_size() && !replaceStreams)
        return fail(doc, CliExit::Refused, "port_has_streams",
                    "the port has streams: --replace-streams deletes them");
    return CliExit::Ok;
}

// Replaces the streams of the port and builds them
CliExit setUp(Target &t, QJsonObject &doc)
{
    using Stub = OstProto::OstService::Stub;
    DroneClient &client = *t.client;
    CliExit exit = CliExit::Ok;
    const bool newMode = t.mode != t.port.transmit_mode();
    const bool turnOn = t.streamStats && !t.port.is_tracking_stream_stats();
    const bool newExact = t.exactRates != t.port.exact_interleaved_rates();
    if (newMode || newExact || turnOn) {
        OstProto::PortConfigList config;
        OstProto::Port *port = config.add_port();
        *port->mutable_port_id() = t.port.port_id();
        if (newMode)
            port->set_transmit_mode(t.mode);
        if (newExact)
            port->set_exact_interleaved_rates(t.exactRates);
        if (turnOn)
            port->set_is_tracking_stream_stats(true);
        exit = ackCall(client, &Stub::modifyPort, config, doc);
        if (exit != CliExit::Ok)
            return exit;
    }
    if (turnOn) { // drone answers the same if they did not start
        OstProto::PortConfigList now;
        QString error;
        if (!client.call(&Stub::getPortConfig, portIdList(t), &now, &error))
            return droneFailure(client, doc, error);
        if (now.port_size() != 1 || !now.port(0).is_tracking_stream_stats())
            return fail(doc, CliExit::Refused, "no_stream_stats",
                        "drone could not turn on the stream statistics of "
                        "the port");
    }
    if (t.receive)
        return exit;

    OstProto::StreamIdList added;
    *added.mutable_port_id() = t.port.port_id();
    *t.streams.mutable_port_id() = t.port.port_id();
    for (int i = 0; i < t.streams.stream_size(); i++) {
        OstProto::Stream *stream = t.streams.mutable_stream(i);
        stream->mutable_stream_id()->set_id(quint32(i + 1));
        stream->mutable_core()->set_ordinal(quint32(i));
        *added.add_stream_id() = stream->stream_id();
    }
    OstProto::BuildConfig build;
    *build.mutable_port_id() = t.port.port_id();

    if (t.old.stream_id_size())
        exit = ackCall(client, &Stub::deleteStream, t.old, doc);
    if (exit == CliExit::Ok)
        exit = ackCall(client, &Stub::addStream, added, doc);
    if (exit == CliExit::Ok)
        exit = ackCall(client, &Stub::modifyStream, t.streams, doc,
                       DroneClient::kBuildTimeoutMs);
    if (exit == CliExit::Ok)
        exit = ackCall(client, &Stub::resolveDeviceNeighbors, portIdList(t),
                       doc);
    if (exit == CliExit::Ok)
        exit = ackCall(client, &Stub::build, build, doc,
                       DroneClient::kBuildTimeoutMs, "build_failed");
    return exit;
}

// Reads the counters of the ports again until they stop, from the reading in
// 'reading'; one wait serves them all
CliExit settlePortStats(QList<Target> &targets,
                        OstProto::PortStats Target::*reading, QJsonObject &doc)
{
    QList<bool> settled; // a port that only receives has nothing to wait for
    for (const Target &t : targets)
        settled << t.receive;
    for (int i = 0; i < kSettleTries && settled.contains(false); i++) {
        waitMs(kSettleMs);
        for (qsizetype j = 0; j < targets.size(); j++) {
            if (settled.at(j))
                continue;
            Target &t = targets[j];
            OstProto::PortStats &stats = t.*reading;
            const OstProto::PortStats last = stats;
            const CliExit exit = readPortStats(
                *t.client, t.port.port_id().id(), &stats, doc);
            if (exit != CliExit::Ok)
                return named(t, exit, doc);
            settled[j] = stats.tx_pkts() == last.tx_pkts()
                && stats.tx_bytes() == last.tx_bytes()
                && stats.tx_attempts() == last.tx_attempts()
                && stats.tx_failures() == last.tx_failures();
        }
    }
    return CliExit::Ok;
}

// What drone counted of the sequence numbers of a stream; null if it has none
QJsonValue sequenceCounts(const OstProto::StreamStats &s)
{
    if (!s.has_rx_unique())
        return QJsonValue::Null;

    static const char *const kGapSizes[] = {"1", "2-3", "4-7", "8-15", "16+"};
    QJsonObject gaps;
    for (int i = 0; i < int(std::size(kGapSizes)); i++)
        gaps[kGapSizes[i]] = qint64(
            i < s.rx_gap_histogram_size() ? s.rx_gap_histogram(i) : 0);
    return QJsonObject{
        {"unique", qint64(s.rx_unique())},
        {"duplicates", qint64(s.rx_duplicates())},
        {"reordered", qint64(s.rx_reordered())},
        {"max_reorder_depth", qint64(s.rx_max_reorder_depth())},
        {"late", qint64(s.rx_late())},
        {"stale", qint64(s.rx_stale())},
        {"gaps", gaps}};
}

// The latency of the samples of a stream; null if there is none
QJsonValue latencyStats(const OstProto::StreamStats &s)
{
    if (!s.latency_samples())
        return QJsonValue::Null;

    // null: too few samples for it
    const auto orNull = [](bool has, quint64 ns) {
        return has ? QJsonValue(qint64(ns)) : QJsonValue(QJsonValue::Null);
    };
    QJsonValue ipdv(QJsonValue::Null);
    if (s.has_ipdv_min())
        ipdv = QJsonObject{
            {"min_ns", qint64(s.ipdv_min())},
            {"max_ns", qint64(s.ipdv_max())},
            {"p99_abs_ns", orNull(s.has_ipdv_p99_abs(), s.ipdv_p99_abs())}};
    return QJsonObject{
        {"samples", qint64(s.latency_samples())},
        {"min_ns", qint64(s.latency_min())},
        {"max_ns", qint64(s.latency_max())},
        {"stddev_ns", s.latency_stddev()},
        {"p50_ns", orNull(s.has_latency_p50(), s.latency_p50())},
        {"p95_ns", orNull(s.has_latency_p95(), s.latency_p95())},
        {"p99_ns", orNull(s.has_latency_p99(), s.latency_p99())},
        {"p999_ns", orNull(s.has_latency_p999(), s.latency_p999())},
        {"ipdv", ipdv},
        {"timestamp_source", QString::fromStdString(s.timestamp_source())}};
}

OstProto::StreamGuidList allStreams(const Target &t)
{
    OstProto::StreamGuidList guids; // no guid: all those of the port
    *guids.mutable_port_id_list() = portIdList(t);
    return guids;
}

// The stream stats of the port; of one that reports them, once what it has
// received of its streams stops growing (not the counters of the port: any
// traffic changes them)
CliExit readStreamStats(Target &t, OstProto::StreamStatsList *stats,
                        QJsonObject &doc)
{
    std::optional<std::pair<quint64, quint64>> last;
    for (int i = 0; i < kSettleTries; i++) {
        if (i)
            waitMs(kSettleMs);
        QString error;
        if (!t.client->call(&OstProto::OstService::Stub::getStreamStats,
                            allStreams(t), stats, &error))
            return droneFailure(*t.client, doc, error);
        if (!t.streamStats)
            break;
        std::pair<quint64, quint64> received{0, 0};
        for (const OstProto::StreamStats &s : stats->stream_stats()) {
            received.first += s.rx_pkts();
            received.second += s.rx_bytes();
        }
        if (last == received)
            break;
        last = received;
    }
    return CliExit::Ok;
}

// What was asked of the port and what it did; null without the duration of
// drone (1.3.0, or a port that did not stop)
QJsonValue rateReport(const Target &t)
{
    const OstProto::PortStats &stats = t.stats;
    const OstProto::PortStats &before = t.before;
    const double seconds = stats.tx_duration();
    if (!(seconds > 0))
        return QJsonValue::Null;

    const quint64 sent = (stats.tx_attempts() - before.tx_attempts())
        - (stats.tx_failures() - before.tx_failures());
    const double achieved = double(sent) / seconds;
    const std::optional<double> target = targetPps(t.streams, t.mode);
    QJsonValue deviation(QJsonValue::Null);
    if (target && sent >= 100) // under that, one packet is over 1 %
        deviation = 100 * (achieved - *target) / *target;

    const RateLayers layers = rateLayers(stats.tx_pkts() - before.tx_pkts(),
                                         stats.tx_bytes() - before.tx_bytes(),
                                         l2HeaderBytes(t.streams));
    const auto bps = [seconds](quint64 bytes) {
        return 8 * double(bytes) / seconds;
    };

    QJsonValue windows(QJsonValue::Null);
    if (stats.tx_windows())
        windows = QJsonObject{
            {"count", qint64(stats.tx_windows())},
            {"min_pps", stats.tx_window_pps_min()},
            {"max_pps", stats.tx_window_pps_max()}};

    return QJsonObject{
        {"target_pps", target ? QJsonValue(*target) : QJsonValue::Null},
        {"achieved_pps", achieved},
        {"deviation_percent", deviation},
        {"achieved_bps", QJsonObject{
            {"l1", bps(layers.l1)},
            {"l2", bps(layers.l2)},
            {"l3", layers.l3 ? QJsonValue(bps(*layers.l3))
                             : QJsonValue::Null}}},
        {"windows", windows}};
}

// What a port that has stopped sent, or what one that only receives got
CliExit portResult(Target &t, QJsonObject *result, QJsonObject &doc)
{
    OstProto::StreamStatsList streamStats;
    CliExit exit = readStreamStats(t, &streamStats, doc);
    if (exit == CliExit::Ok && t.receive)
        exit = readPortStats(*t.client, t.port.port_id().id(), &t.stats, doc);
    if (exit != CliExit::Ok)
        return named(t, exit, doc);

    QJsonArray perStream;
    double measured = 0; // by drone, when it keeps stream stats
    for (const OstProto::StreamStats &s : streamStats.stream_stats()) {
        measured = qMax(measured, s.tx_duration());
        perStream.append(QJsonObject{
            {"guid", qint64(s.stream_guid().id())},
            {"tx_pkts", qint64(s.tx_pkts())},
            {"tx_bytes", qint64(s.tx_bytes())},
            {"rx_pkts", qint64(s.rx_pkts())},
            {"rx_bytes", qint64(s.rx_bytes())},
            {"tx_duration", s.tx_duration()},
            {"latency", qint64(s.latency())},
            {"jitter", qint64(s.jitter())},
            {"sequence", sequenceCounts(s)},
            {"latency_stats", latencyStats(s)}});
    }

    const OstProto::PortStats &stats = t.stats;
    const OstProto::PortStats &before = t.before;
    QJsonObject &r = *result;
    if (!t.agent.isEmpty())
        r["agent"] = t.agent;
    r["port"] = QJsonObject{
        {"id", qint64(t.port.port_id().id())},
        {"name", QString::fromStdString(t.port.name())}};
    r["stream_stats"] = perStream;
    if (!t.agent.isEmpty())
        r["role"] = t.receive ? "receive" : "transmit";
    if (t.receive) {
        r["rx_pkts"] = qint64(stats.rx_pkts() - before.rx_pkts());
        r["rx_bytes"] = qint64(stats.rx_bytes() - before.rx_bytes());
        return CliExit::Ok;
    }
    OstProto::Port sent = t.port;
    sent.set_transmit_mode(t.mode);
    r["transmit_mode"] = transmitMode(sent);
    r["streams"] = t.streams.stream_size();
    r["tx_pkts"] = qint64(stats.tx_pkts() - before.tx_pkts());
    r["tx_bytes"] = qint64(stats.tx_bytes() - before.tx_bytes());
    // null: a 1.3.0 drone does not count them, which is not zero failures
    r["tx_attempts"] = stats.has_tx_attempts()
        ? QJsonValue(qint64(stats.tx_attempts() - before.tx_attempts()))
        : QJsonValue(QJsonValue::Null);
    r["tx_failures"] = stats.has_tx_failures()
        ? QJsonValue(qint64(stats.tx_failures() - before.tx_failures()))
        : QJsonValue(QJsonValue::Null);
    r["tx_seconds"] = stats.tx_duration() > 0 ? stats.tx_duration()
        : measured > 0 ? measured : t.seconds;
    r["rate"] = rateReport(t);
    return CliExit::Ok;
}

// A failure of the drone of 't', not of one of its ports
CliExit droneNamed(const Target &t, CliExit exit, QJsonObject &doc)
{
    Target drone;
    drone.agent = t.agent;
    return named(drone, exit, doc);
}

// One lease per drone, of the ports that send through it
CliExit acquireLeases(const QList<Target> &targets, const QString &input,
                      QJsonObject &doc)
{
    // The other users of the drone see it: the file without its path
    const QString owner =
        QStringLiteral("ostinato-cli: ") + QFileInfo(input).fileName();
    for (const Target &t : targets) {
        DroneClient &client = *t.client;
        if (t.receive || client.holdsLease()
                || !client.grantedFeature(kRpcFeatureLeases))
            continue;
        OstProto::PortIdList ports;
        for (const Target &other : targets)
            if (other.client == t.client && !other.receive)
                *ports.add_port_id() = other.port.port_id();
        QString error;
        if (!client.acquireLease(ports, owner, &error))
            return droneNamed(t, droneFailure(client, doc, error), doc);
    }
    return CliExit::Ok;
}

// The last check of a run: a lease that ended before it is released means
// drone stopped the ports, so there are no results
CliExit releaseLeases(const QList<Target> &targets, CliExit exit,
                      QList<QJsonObject> *results, QJsonObject &doc)
{
    for (const Target &t : targets) {
        if (!t.client->holdsLease())
            continue;
        QString error;
        const bool released = t.client->releaseLease(&error);
        if (released || (exit != CliExit::Ok && exit != CliExit::Timeout))
            continue;
        if (t.client->errorCode() == "lease_expired") {
            results->clear();
            exit = droneNamed(t, droneFailure(*t.client, doc, error), doc);
        } else {
            addWarning(doc, "the lease was not released: " + error);
        }
    }
    return exit;
}

// A leased port is stopped only once drone confirms the lease: it may be
// somebody else's by now
CliExit stopPort(const Target &t, QJsonObject &doc,
                 int timeoutMs = DroneClient::kCallTimeoutMs)
{
    QString error;
    const CliExit exit =
        t.client->holdsLease() && !t.client->renewLease(timeoutMs, &error)
            ? droneFailure(*t.client, doc, error)
            : ackCall(*t.client, &OstProto::OstService::Stub::stopTransmit,
                      portIdList(t), doc, timeoutMs);
    if (exit != CliExit::Ok)
        t.client->keepLease();
    return exit;
}

// Starts the ports, which are set up, and waits until they stop or the timeout
// passes; *results gets one object per port
CliExit transmit(QList<Target> &targets, int timeoutSeconds,
                 QList<QJsonObject> *results, QJsonObject &doc)
{
    using Stub = OstProto::OstService::Stub;
    // The transmission before may have just ended
    CliExit exit = settlePortStats(targets, &Target::before, doc);
    if (exit != CliExit::Ok)
        return exit;
    // What only receives counts from here
    for (Target &t : targets) {
        if (!t.receive)
            continue;
        exit = readPortStats(*t.client, t.port.port_id().id(), &t.before, doc);
        if (exit == CliExit::Ok)
            exit = ackCall(*t.client, &Stub::clearStreamStats, allStreams(t),
                           doc);
        if (exit != CliExit::Ok)
            return named(t, exit, doc);
    }
    for (Target &t : targets) {
        if (t.receive)
            continue;
        t.started = true; // a refusal may come with the port already sending
        exit = ackCall(*t.client, &Stub::startTransmit, portIdList(t), doc);
        if (exit != CliExit::Ok)
            return named(t, exit, doc);
        t.stats.mutable_state()->set_is_transmit_on(true); // until read
    }

    const auto isOn = [](const Target &t) {
        return t.stats.state().is_transmit_on();
    };
    const auto anyOn = [&] {
        return std::any_of(targets.cbegin(), targets.cend(), isOn);
    };
    QElapsedTimer clock;
    clock.start();
    const auto poll = [&] {
        waitMs(kPollMs);
        // Of every drone: a lease lasts until the results are read
        for (const Target &t : targets)
            if (t.client->leaseLost())
                return droneNamed(t, fail(doc, CliExit::Refused,
                    "lease_expired",
                    "the lease expired or was taken away"), doc);
        for (Target &t : targets) {
            if (!isOn(t))
                continue;
            const CliExit read = readPortStats(
                *t.client, t.port.port_id().id(), &t.stats, doc);
            if (read != CliExit::Ok)
                return named(t, read, doc);
            // an external engine that broke, or drone's limit of time
            if (!isOn(t) && t.stats.has_tx_error())
                return named(t, fail(doc, CliExit::Refused,
                    t.externalEngine ? "engine_failed" : "transmit_stopped",
                    QString::fromStdString(t.stats.tx_error())), doc);
            if (!isOn(t) && t.seconds == 0)
                t.seconds = clock.elapsed() / 1000.0;
        }
        return CliExit::Ok;
    };
    do {
        exit = poll();
        if (exit != CliExit::Ok)
            return exit;
    } while (anyOn() && clock.elapsed() < timeoutSeconds * 1000LL);

    const bool timedOut = anyOn();
    for (Target &t : targets) {
        if (!isOn(t))
            continue;
        exit = stopPort(t, doc);
        if (exit != CliExit::Ok)
            return named(t, exit, doc);
        t.seconds = clock.elapsed() / 1000.0;
    }
    clock.restart();
    while (anyOn() && clock.elapsed() < kMaxStopMs) {
        exit = poll();
        if (exit != CliExit::Ok)
            return exit;
    }

    exit = settlePortStats(targets, &Target::stats, doc);
    if (exit != CliExit::Ok)
        return exit;
    for (Target &t : targets) {
        QJsonObject result;
        exit = portResult(t, &result, doc);
        if (exit != CliExit::Ok)
            return exit;
        results->append(result);
    }
    if (timedOut) {
        QString message = QStringLiteral("the transmission did not end in %1 s")
            .arg(timeoutSeconds);
        if (anyOn())
            message += " and drone has not stopped it";
        // Released, those ports would go on sending with no owner
        for (const Target &t : targets)
            if (isOn(t))
                t.client->keepLease();
        return fail(doc, CliExit::Timeout, "timeout", message);
    }
    return CliExit::Ok;
}

// A failed run of several ports does not leave the others sending
void stopStarted(const QList<Target> &targets)
{
    for (const Target &t : targets) {
        if (!t.started)
            continue;
        QJsonObject ignored; // the failure that counts is in the document
        // Not the time of a call: a drone that hangs delays the other stops
        stopPort(t, ignored, kMaxStopMs);
    }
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

// A document the ports cannot send, with what is wrong with it
CliExit invalidDocument(QJsonObject &doc, const QList<ValidationIssue> &issues,
                        const char *code, const QString &message)
{
    QJsonArray list;
    for (const ValidationIssue &issue : issues)
        list.append(QJsonObject{{"code", issue.code},
                                {"field", issue.field},
                                {"reason", issue.reason},
                                {"recommendation", issue.recommendation}});
    doc["issues"] = list;
    return fail(doc, CliExit::Input, code, message);
}

CliExit invalidScenario(QJsonObject &doc, const QList<ValidationIssue> &issues)
{
    return invalidDocument(doc, issues, "invalid_scenario",
                           "the scenario cannot be run: see issues");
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
        return invalidScenario(doc, issues);
    *scenario = *read;
    return CliExit::Ok;
}

// The agents of a scenario, one connection each
using Agents = std::map<QString, DroneClient>;

// What the engine of the port can do: that of 1.3.0 if drone does not say
CliExit portEngine(Target &t, EngineCapabilities *engine, QJsonObject &doc)
{
    *engine = legacyCapabilities();
    if (!t.client->grantedFeature(kRpcFeatureCapabilities))
        return CliExit::Ok;
    OstProto::PortCapabilitiesList capabilities;
    QString error;
    if (!t.client->call(&OstProto::OstService::Stub::getCapabilities,
                        portIdList(t), &capabilities, &error))
        return droneFailure(*t.client, doc, error);
    const quint32 portId = t.port.port_id().id();
    QString warning;
    *engine = portCapabilities(capabilities, portId, &warning);
    t.externalEngine = engine->engineId != "pcap";
    if (!warning.isEmpty())
        addWarning(doc, (t.agent.isEmpty() ? QString() : t.agent + ' ')
                            + QStringLiteral("port %1: %2")
                                  .arg(portId).arg(warning));
    return CliExit::Ok;
}

// A stream with what the engine does not have is not sent at all. Lengths out
// of range are not looked at: they are sent cut, with a warning
CliExit checkFeatures(Target &t, QJsonObject &doc)
{
    EngineCapabilities engine;
    const CliExit exit = portEngine(t, &engine, doc);
    if (exit != CliExit::Ok)
        return exit;
    const QList<ValidationIssue> issues = refusedStreams(engine, t.streams);
    if (issues.isEmpty())
        return CliExit::Ok;
    return invalidDocument(doc, issues, "invalid_streams",
                           "the port cannot send the streams: see issues");
}

// The speed and the capabilities of the port against its part of the scenario:
// the streams to send go to t.streams, what does not fit to *issues
CliExit checkFit(Target &t, const ScenarioPort &wanted, qsizetype index,
                 std::optional<quint64> seed, QList<ValidationIssue> *issues,
                 QJsonObject &doc)
{
    EngineCapabilities engine;
    const CliExit exit = portEngine(t, &engine, doc);
    if (exit != CliExit::Ok)
        return exit;

    if (t.receive) // nothing to send, and it keeps its mode
        return CliExit::Ok;

    const QString at = QStringLiteral("ports[%1].").arg(index);
    QList<ValidationIssue> found;
    t.mode = wanted.mode;
    // The same stream_id on two ports must not send the same frames
    std::optional<quint64> portSeed;
    if (seed)
        portSeed = streamSeed(*seed, quint32(index));
    t.streams = scenarioStreams(wanted, t.port.speed(), &found, portSeed);
    for (ValidationIssue &issue : found)
        issue.field.prepend(at);
    OstProto::Port asked = t.port;
    asked.set_transmit_mode(wanted.mode);
    if (!engine.transmitModes.contains(transmitMode(asked)))
        found.append({"unsupported_feature", at + "transmit_mode",
                      "the engine of the port does not have the mode",
                      "use another transmit_mode"});
    // A drone without it is not sent the field
    if (engine.features.contains(kExactRatesFeature)) {
        if (wanted.mode == OstProto::kInterleavedTransmit)
            t.exactRates = wanted.exactRates;
    } else if (wanted.exactRates) {
        found.append({"unsupported_feature", at + "exact_rates",
                      "the engine of the port does not have exact rates",
                      "remove exact_rates"});
    }
    for (ValidationIssue issue : validateStreams(engine, t.streams)) {
        // "stream[i].x" of the list is "streams[i].stream.x" of the document
        const qsizetype end = issue.field.indexOf(']');
        issue.field = at + "streams[" + issue.field.mid(7, end - 7)
            + "].stream." + issue.field.mid(end + 2);
        found.append(issue);
    }
    issues->append(found.mid(0, kMaxValidationIssues - issues->size()));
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

// Connects to the agents and checks every port; nothing is changed. A run also
// needs the ports to be free
CliExit checkScenario(const QCommandLineParser &parser,
                      const Scenario &scenario, const DroneAuth &auth,
                      bool forRun, Agents &agents, QList<Target> *targets,
                      QJsonObject &doc)
{
    const CliExit allowed = checkTokenAgents(parser, scenario, auth, doc);
    if (allowed != CliExit::Ok)
        return allowed;

    QList<ValidationIssue> issues;
    for (qsizetype p = 0; p < scenario.ports.size(); p++) {
        const ScenarioPort &wanted = scenario.ports.at(p);
        Target t;
        t.agent = wanted.agent;
        const auto [agent, added] = agents.try_emplace(wanted.agent);
        t.client = &agent->second;
        CliExit exit = CliExit::Ok;
        if (added) {
            DroneAddress address; // checked when the scenario was read
            parseAgentAddress(wanted.agent, &address.host, &address.port);
            exit = connectDrone(*t.client, address, auth, doc);
            if (exit != CliExit::Ok)
                return named(t, exit, doc);
        }
        t.wanted = wanted.port;
        t.streamStats = wanted.streamStats;
        t.receive = wanted.receiveOnly();
        exit = findPort(t, doc);
        if (exit == CliExit::Ok && forRun)
            exit = checkIdle(t, parser.isSet("replace-streams"), doc);
        if (exit == CliExit::Ok)
            exit = checkFit(t, wanted, p, scenario.seed, &issues, doc);
        if (exit != CliExit::Ok)
            return named(t, exit, doc);

        // Also when one entry has its id and the other its name
        const bool twice = std::any_of(
            targets->cbegin(), targets->cend(), [&](const Target &other) {
                return other.client == t.client
                    && other.port.port_id().id() == t.port.port_id().id();
            });
        if (twice && issues.size() < kMaxValidationIssues)
            issues.append({"duplicate_port",
                           QStringLiteral("ports[%1].port").arg(p),
                           "the port is in the document twice",
                           "join its streams"});
        targets->append(std::move(t));
    }
    return issues.isEmpty() ? CliExit::Ok : invalidScenario(doc, issues);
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
        Agents agents;
        QList<Target> targets;
        exit = checkScenario(parser, scenario, auth, false, agents, &targets,
                             doc);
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
        return invalidScenario(doc, issues);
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

    // shortcut: one token and one pin for every agent; take them per agent
    // when a scenario spans drones that do not share them
    Agents agents;
    QList<Target> targets;
    exit = checkScenario(parser, scenario, auth, true, agents, &targets, doc);
    if (exit == CliExit::Ok)
        exit = acquireLeases(targets, input, doc);
    for (Target &t : targets) {
        if (exit != CliExit::Ok)
            break;
        addWarning(doc, frameCutWarning(t.streams.stream()));
        exit = named(t, setUp(t, doc), doc);
    }
    QList<QJsonObject> results;
    if (exit == CliExit::Ok) {
        exit = transmit(targets, timeoutSeconds, &results, doc);
        if (exit != CliExit::Ok && exit != CliExit::Timeout)
            stopStarted(targets);
    }
    exit = releaseLeases(targets, exit, &results, doc);
    if (!results.isEmpty()) {
        QJsonArray ports;
        for (const QJsonObject &result : results)
            ports.append(result);
        doc["ports"] = ports;
    }
    return writeReport(report, exit, doc);
}

// Replaces the streams of the port, transmits them until the port stops or the
// timeout passes, and puts the results in doc
CliExit runStreams(DroneClient &client, const QCommandLineParser &parser,
                   const OstProto::StreamConfigList &streams,
                   int timeoutSeconds, QJsonObject &doc)
{
    QList<Target> targets(1);
    Target &t = targets[0];
    t.client = &client;
    t.wanted = parser.value("port");
    t.streams = streams;

    // Nothing is changed until all the checks have passed
    CliExit exit = findPort(t, doc);
    if (exit == CliExit::Ok)
        exit = checkIdle(t, parser.isSet("replace-streams"), doc);
    if (exit == CliExit::Ok)
        exit = checkFeatures(t, doc);
    if (exit == CliExit::Ok)
        exit = acquireLeases(targets, parser.value("streams"), doc);
    if (exit == CliExit::Ok)
        exit = setUp(t, doc);
    QList<QJsonObject> results;
    if (exit == CliExit::Ok) {
        exit = transmit(targets, timeoutSeconds, &results, doc);
        // Released, the port would go on sending with no owner
        if (exit != CliExit::Ok && exit != CliExit::Timeout
                && client.holdsLease())
            stopStarted(targets);
    }
    exit = releaseLeases(targets, exit, &results, doc);
    if (!results.isEmpty()) {
        const QJsonObject &result = results.at(0);
        for (auto it = result.begin(); it != result.end(); ++it)
            doc.insert(it.key(), it.value());
    }
    return exit;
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

    DroneClient client;
    exit = connectDrone(client, address, auth, doc);
    if (exit == CliExit::Ok)
        exit = runStreams(client, parser, streams, timeoutSeconds, doc);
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
