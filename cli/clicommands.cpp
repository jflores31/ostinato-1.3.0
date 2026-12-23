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

#include "droneclient.h"
#include "enginecapabilities.h"
#include "framecutwarning.h"
#include "ostmfileformat.h"
#include "ostprotolib.h"
#include "pcapfileformat.h"
#include "rpcframe.h"
#include "rpctoken.h"
#include "version.h"

#include <QCommandLineParser>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTimer>

#include <filesystem>

namespace {

const int kConnectTimeoutMs = 4000;
const int kPollMs = 100;
const int kMaxStopMs = 5000;
// drone copies the counters of the TX thread to the port once a second
// (server/pcaptxstats.cpp): a reading is settled when the next one, 1.2 s
// later, is the same
const int kSettleMs = 1200;
const int kSettleTries = 10;

const char kUsage[] =
    "Usage:\n"
    "  ostinato-cli import <capture> -o <file.ostm> [--legacy-importer] "
    "[--via-pdml]\n"
    "  ostinato-cli export <file.ostm> -o <file.pcap|.pcapng>\n"
    "  ostinato-cli ports --drone host[:port] [connection]\n"
    "  ostinato-cli run --drone host[:port] --port <id|name> "
    "--streams <file.ostm>\n"
    "               [--replace-streams] [--timeout s] "
    "[--report file.json] [connection]\n"
    "  ostinato-cli --help | --version\n"
    "\n"
    "connection: [--token-file file] [--tls --pin <sha256>]\n"
    "The token may also come in the OSTINATO_DRONE_TOKEN variable.\n"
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

// host, host:port, [ipv6] or [ipv6]:port
bool parseDroneAddress(const QString &text, DroneAddress *address)
{
    static const QRegularExpression pattern(QRegularExpression::anchoredPattern(
        "(?:\\[([^\\[\\]]+)\\]|([^\\[\\]:/]+))(?::([0-9]{1,5}))?"));
    const QRegularExpressionMatch match = pattern.match(text);
    if (!match.hasMatch())
        return false;
    address->host = match.captured(1) + match.captured(2);
    if (match.hasCaptured(3)) {
        const uint port = match.captured(3).toUInt();
        if (port == 0 || port > 65535)
            return false;
        address->port = quint16(port);
    }
    return true;
}

// The address of --drone, and --tls with --pin
CliExit connectionOptions(const QCommandLineParser &parser, QJsonObject &doc,
                          DroneAddress *address, DroneAuth *auth)
{
    if (!parseDroneAddress(parser.value("drone"), address))
        return usage(doc, "--drone is host[:port]");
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
    return fail(doc,
                client.errorCode() == "drone_refused" ? CliExit::Refused
                                                      : CliExit::Connection,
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

CliExit portsCommand(const QCommandLineParser &parser, QJsonObject &doc)
{
    DroneAddress address;
    DroneAuth auth;
    CliExit exit = connectionOptions(parser, doc, &address, &auth);
    if (exit == CliExit::Ok)
        exit = readToken(parser, doc, &auth.token);
    if (exit != CliExit::Ok)
        return exit;

    DroneClient client;
    exit = connectDrone(client, address, auth, doc);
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
        for (const OstProto::PortStats &s : stats.port_stats()) {
            if (s.port_id().id() != port.port_id().id())
                continue;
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
        list.append(QJsonObject{
            {"id", qint64(port.port_id().id())},
            {"name", QString::fromStdString(port.name())},
            {"description", QString::fromStdString(port.description())},
            {"speed_mbps", port.speed()},
            {"mtu", qint64(port.mtu())},
            {"transmit_mode", transmitMode(port)},
            {"link", link},
            {"capabilities", engine.toJson()}});
    }
    doc["ports"] = list;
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
    if (ack.status() != OstProto::Ack::kRpcSuccess)
        return fail(doc, CliExit::Refused, refusal,
                    QString::fromStdString(ack.notes()));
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

// Reads the counters again until they stop, from the reading in 'stats'
CliExit settlePortStats(DroneClient &client, quint32 portId,
                        OstProto::PortStats *stats, QJsonObject &doc)
{
    for (int i = 0; i < kSettleTries; i++) {
        waitMs(kSettleMs);
        const OstProto::PortStats last = *stats;
        const CliExit exit = readPortStats(client, portId, stats, doc);
        if (exit != CliExit::Ok)
            return exit;
        if (stats->tx_pkts() == last.tx_pkts()
                && stats->tx_bytes() == last.tx_bytes()
                && stats->tx_attempts() == last.tx_attempts()
                && stats->tx_failures() == last.tx_failures())
            break;
    }
    return CliExit::Ok;
}

// Replaces the streams of the port, transmits them until the port stops or the
// timeout passes, and puts the results in doc
CliExit transmit(DroneClient &client, const QCommandLineParser &parser,
                 OstProto::StreamConfigList streams, int timeoutSeconds,
                 QJsonObject &doc)
{
    using Stub = OstProto::OstService::Stub;
    QString error;
    OstProto::PortConfigList ports;
    if (!readPorts(client, &ports, &error))
        return droneFailure(client, doc, error);

    // A number is an id, anything else the exact name
    const QString wanted = parser.value("port");
    bool isId = false;
    const uint wantedId = wanted.toUInt(&isId);
    const OstProto::Port *port = nullptr;
    for (const OstProto::Port &p : ports.port()) {
        if (isId ? p.port_id().id() == wantedId
                 : QString::fromStdString(p.name()) == wanted) {
            port = &p;
            break;
        }
    }
    if (!port)
        return fail(doc, CliExit::Input, "port_not_found",
                    "drone has no port " + wanted);
    const quint32 portId = port->port_id().id();

    // Nothing is changed until both checks have passed
    OstProto::PortStats before;
    CliExit exit = readPortStats(client, portId, &before, doc);
    if (exit != CliExit::Ok)
        return exit;
    if (before.state().is_transmit_on())
        return fail(doc, CliExit::Refused, "port_busy",
                    "the port is transmitting");
    OstProto::StreamIdList old;
    if (!client.call(&Stub::getStreamIdList, port->port_id(), &old, &error))
        return droneFailure(client, doc, error);
    if (old.stream_id_size() && !parser.isSet("replace-streams"))
        return fail(doc, CliExit::Refused, "port_has_streams",
                    "the port has streams: --replace-streams deletes them");

    OstProto::StreamIdList added;
    *added.mutable_port_id() = port->port_id();
    *streams.mutable_port_id() = port->port_id();
    for (int i = 0; i < streams.stream_size(); i++) {
        OstProto::Stream *stream = streams.mutable_stream(i);
        stream->mutable_stream_id()->set_id(quint32(i + 1));
        stream->mutable_core()->set_ordinal(quint32(i));
        *added.add_stream_id() = stream->stream_id();
    }
    OstProto::PortIdList portList;
    *portList.add_port_id() = port->port_id();
    OstProto::BuildConfig build;
    *build.mutable_port_id() = port->port_id();

    if (old.stream_id_size())
        exit = ackCall(client, &Stub::deleteStream, old, doc);
    if (exit == CliExit::Ok)
        exit = ackCall(client, &Stub::addStream, added, doc);
    if (exit == CliExit::Ok)
        exit = ackCall(client, &Stub::modifyStream, streams, doc,
                       DroneClient::kBuildTimeoutMs);
    if (exit == CliExit::Ok)
        exit = ackCall(client, &Stub::resolveDeviceNeighbors, portList, doc);
    if (exit == CliExit::Ok)
        exit = ackCall(client, &Stub::build, build, doc,
                       DroneClient::kBuildTimeoutMs, "build_failed");
    if (exit == CliExit::Ok) // the transmission before may have just ended
        exit = settlePortStats(client, portId, &before, doc);
    if (exit == CliExit::Ok)
        exit = ackCall(client, &Stub::startTransmit, portList, doc);
    if (exit != CliExit::Ok)
        return exit;

    QElapsedTimer clock;
    clock.start();
    OstProto::PortStats stats;
    do {
        waitMs(kPollMs);
        exit = readPortStats(client, portId, &stats, doc);
        if (exit != CliExit::Ok)
            return exit;
    } while (stats.state().is_transmit_on()
             && clock.elapsed() < timeoutSeconds * 1000LL);

    const bool timedOut = stats.state().is_transmit_on();
    if (timedOut) {
        exit = ackCall(client, &Stub::stopTransmit, portList, doc);
        if (exit != CliExit::Ok)
            return exit;
    }
    double seconds = clock.elapsed() / 1000.0;
    clock.restart();
    while (stats.state().is_transmit_on() && clock.elapsed() < kMaxStopMs) {
        waitMs(kPollMs);
        exit = readPortStats(client, portId, &stats, doc);
        if (exit != CliExit::Ok)
            return exit;
    }

    exit = settlePortStats(client, portId, &stats, doc);
    if (exit != CliExit::Ok)
        return exit;

    OstProto::StreamGuidList guids; // no guid: all those of the port
    *guids.mutable_port_id_list() = portList;
    OstProto::StreamStatsList streamStats;
    if (!client.call(&Stub::getStreamStats, guids, &streamStats, &error))
        return droneFailure(client, doc, error);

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
            {"jitter", qint64(s.jitter())}});
    }
    if (measured > 0)
        seconds = measured;

    doc["port"] = QJsonObject{{"id", qint64(portId)},
                              {"name", QString::fromStdString(port->name())}};
    doc["transmit_mode"] = transmitMode(*port);
    doc["streams"] = streams.stream_size();
    doc["tx_pkts"] = qint64(stats.tx_pkts() - before.tx_pkts());
    doc["tx_bytes"] = qint64(stats.tx_bytes() - before.tx_bytes());
    // null: a 1.3.0 drone does not count them, which is not zero failures
    doc["tx_attempts"] = stats.has_tx_attempts()
        ? QJsonValue(qint64(stats.tx_attempts() - before.tx_attempts()))
        : QJsonValue(QJsonValue::Null);
    doc["tx_failures"] = stats.has_tx_failures()
        ? QJsonValue(qint64(stats.tx_failures() - before.tx_failures()))
        : QJsonValue(QJsonValue::Null);
    doc["tx_seconds"] = seconds;
    doc["stream_stats"] = perStream;
    if (timedOut) {
        QString message = QStringLiteral("the transmission did not end in %1 s")
            .arg(timeoutSeconds);
        if (stats.state().is_transmit_on())
            message += " and drone has not stopped it";
        return fail(doc, CliExit::Timeout, "timeout", message);
    }
    return CliExit::Ok;
}

CliExit transmitCommand(const QCommandLineParser &parser, QJsonObject &doc)
{
    DroneAddress address;
    DroneAuth auth;
    CliExit exit = connectionOptions(parser, doc, &address, &auth);
    if (exit != CliExit::Ok)
        return exit;
    int timeoutSeconds = 300;
    if (parser.isSet("timeout")) {
        bool ok = false;
        timeoutSeconds = parser.value("timeout").toInt(&ok);
        if (!ok || timeoutSeconds < 1 || timeoutSeconds > 86400)
            return usage(doc, "--timeout is 1 to 86400 seconds");
    }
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
    if (parser.isSet("report") && !report.open(QIODevice::WriteOnly))
        return fail(doc, CliExit::Input, "report_not_writable",
                    reportPath + ": " + report.errorString());

    DroneClient client;
    exit = connectDrone(client, address, auth, doc);
    if (exit == CliExit::Ok)
        exit = transmit(client, parser, streams, timeoutSeconds, doc);

    // An older report stays unless there are results
    if (report.isOpen() && doc.contains("tx_pkts")) {
        if (exit == CliExit::Ok)
            doc["ok"] = true;
        report.write(document(doc));
        if (!report.commit())
            return fail(doc, CliExit::Input, "report_not_writable",
                        reportPath + ": " + report.errorString());
    }
    return exit;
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
        {"run", 0, {"drone", "port", "streams", "replace-streams", "timeout",
                    "report", "token-file", "tls", "pin"}, transmitCommand},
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
            || option == "replace-streams" || option == "tls";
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
        if (command->options.contains(required) && !parser.isSet(required))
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
