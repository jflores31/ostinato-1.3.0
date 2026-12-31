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

// Runs the built ostinato-cli as a process, against FakeDrone for the commands
// that talk to a drone. No traffic is sent: everything stays on 127.0.0.1.

#include "fakedrone.h"
#include "streamrandom.h"

#include "auditlog.h"
#include "capture/rustcapturereader.h"
#include "crc32c.h"
#include "fileformat.pb.h"
#include "ostmfileformat.h"
#include "ostprotolib.h"
#include "pcapfileformat.h"
#include "protocolmanager.h"

#include <google/protobuf/util/message_differencer.h>

#include <QtEndian>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QTest>

extern ProtocolManager *OstProtocolManager;

namespace {

const char kToken[] = "test-token-0123456789";
const char kWrongToken[] = "wrong-token-0123456789";
// Of tests/tls/test-rsa.p12, as typed by hand: lower case, no ':'
const char kPin[] =
    "b07845ed6cb470e9ee315265deb6f13d8900cfc37e3f14aa93846a65957227cd";
const char kPinText[] =
    "B0:78:45:ED:6C:B4:70:E9:EE:31:52:65:DE:B6:F1:3D:89:00:CF:C3:7E:3F:14:AA:"
    "93:84:6A:65:95:72:27:CD";

struct Run
{
    int exitCode{-1};
    QByteArray out;
    QByteArray err;
    QJsonObject doc;    // empty if 'out' is not exactly one JSON document

    QString code() const
    {
        return doc.value("error").toObject().value("code").toString();
    }
    // "0 ok", "3 auth_failed"... to compare in one go
    QString summary() const
    {
        if (doc.isEmpty())
            return QStringLiteral("%1 not a JSON document").arg(exitCode);
        return QStringLiteral("%1 %2").arg(exitCode).arg(
            doc.value("ok").toBool() ? QStringLiteral("ok") : code());
    }
    QByteArray dump() const
    {
        return summary().toUtf8() + "\nout: " + out + "\nerr: " + err;
    }
};

// A drone that pauses after a wrong token, as MyService does; its clock does
// not move, and the CLI runs come one after another
class PausingDrone : public FakeDrone
{
public:
    void checkVersion(::google::protobuf::RpcController *controller,
                      const ::OstProto::VersionInfo *request,
                      ::OstProto::VersionCompatibility *response,
                      ::google::protobuf::Closure *done) override
    {
        applyVersionCheck(checkClientVersion({token}, "1.3.0", *request,
                              response, pause_, QHostAddress::LocalHost, 0),
                          *request, static_cast<PbRpcController*>(controller));
        done->Run();
    }

private:
    AuthPause pause_;
};

// 'run' is evaluated once: it may be a call to runCli()
#define CLI_COMPARE(run, expected) \
    do { \
        const Run &result_ = (run); \
        QVERIFY2(result_.summary() == QLatin1String(expected), \
                 result_.dump().constData()); \
    } while (false)

Run runCli(const QStringList &args, const QString &envToken = QString())
{
    QProcess process;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.remove(QStringLiteral("OSTINATO_DRONE_TOKEN"));
    if (!envToken.isEmpty())
        env.insert(QStringLiteral("OSTINATO_DRONE_TOKEN"), envToken);
    process.setProcessEnvironment(env);

    // Not waitForFinished(): FakeDrone needs the event loop of this thread
    QSignalSpy finished(&process, &QProcess::finished);
    process.start(QStringLiteral(OSTINATO_CLI), args);
    Run run;
    if (!finished.wait(60000)) {
        process.kill();
        run.err = "ostinato-cli did not finish";
        return run;
    }
    if (process.exitStatus() == QProcess::NormalExit)
        run.exitCode = process.exitCode();
    run.out = process.readAllStandardOutput();
    run.err = process.readAllStandardError();
    QJsonParseError parse;
    const QJsonDocument doc = QJsonDocument::fromJson(run.out, &parse);
    if (parse.error == QJsonParseError::NoError)
        run.doc = doc.object();
    return run;
}

QString corpus(const QString &name)
{
    return QStringLiteral(OST_CORPUS_DIR "/") + name;
}

bool writeFile(const QString &path, const QByteArray &data)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}

QByteArray readFile(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool libraryImport(const QString &capture, bool legacy, bool viaPdml,
                   OstProto::StreamConfigList &streams)
{
    PcapFileFormat format;
    format.setImportOptions({{"ViaPdml", viaPdml},
                             {"UseLegacyImporter", legacy},
                             {"DoDiff", false},
                             {"RecalculateCksums", true}});
    QString error;
    if (!format.open(capture, streams, error))
        return false;
    streams.mutable_port_id()->set_id(0); // required, the importers leave it
    return true;
}

// An .ostm with the 3 streams of pcap-le-usec.pcap
bool writeStreams(const QString &path)
{
    OstProto::StreamConfigList streams;
    OstmFileFormat ostm;
    QString error;
    return libraryImport(corpus("pcap-le-usec.pcap"), false, false, streams)
        && ostm.save(streams, path, error);
}

// The same file as a newer Ostinato would write it
bool makeNewer(const QString &path)
{
    QByteArray data = readFile(path);
    // format_version_minor (3) = 2 and format_version_revision (4) = 4
    const qsizetype version = data.indexOf(QByteArray("\x18\x02\x20\x04", 4));
    if (version < 0)
        return false;
    data[version + 3] = 5;
    // The checksum, the last 4 bytes, is computed with 0 in its place
    char *checksum = data.data() + data.size() - 4;
    qToLittleEndian<quint32>(0, checksum);
    qToLittleEndian<quint32>(
        checksumCrc32C(reinterpret_cast<quint8*>(data.data()), data.size()),
        checksum);
    return writeFile(path, data);
}

// The bytes of the frames of a capture
QList<QByteArray> frames(const QString &path)
{
    QList<QByteArray> list;
    RustCaptureReader reader;
    OstCapture::Error error;
    if (!reader.open(path, OstCapture::OpenOptions(), error))
        return list;
    for (;;) {
        const OstCapture::Batch batch = reader.nextBatch(1000, 1 << 20);
        for (const OstCapture::PacketMeta &p : batch.packets)
            list << batch.data.mid(p.dataOffset, p.capturedLen);
        if (batch.status != OstCapture::BatchStatus::More)
            return list;
    }
}

// moc does not read raw string literals: what has one stays out of the class
#ifndef Q_MOC_RUN
QString rate(double value, const char *unit)
{
    return QStringLiteral(R"("rate":{"value":%1,"unit":"%2"})")
        .arg(value, 0, 'f', 0).arg(QLatin1String(unit));
}

// A port of a scenario with one stream; 'extra' are members of the entry
QJsonObject scenarioPort(const QString &agent, const QString &port,
                         const QString &extra = QString(),
                         const QString &mode = QStringLiteral("sequential"),
                         const QString &frameLen = QStringLiteral("64"))
{
    const QString text = QStringLiteral(
        R"({"agent":"%1","port":"%2","transmit_mode":"%3","streams":[{)"
        R"("stream":{"stream_id":{"id":9},)"
        R"("core":{"is_enabled":true,"frame_len":%4},)"
        R"("protocol":[{"protocol_id":{"id":100},"[OstProto.mac]":{}}]})"
        R"(%5}]})")
        .arg(agent, port, mode, frameLen,
             extra.isEmpty() ? QString() : "," + extra);
    return QJsonDocument::fromJson(text.toUtf8()).object();
}

// An entry of a port, with its id and rate
QJsonObject scenarioEntry(int id, double value, const char *unit = "pps",
                          bool enabled = true)
{
    const QString text = QStringLiteral(
        R"({"stream":{"stream_id":{"id":%1},)"
        R"("core":{"is_enabled":%2,"frame_len":64},)"
        R"("protocol":[{"protocol_id":{"id":100},"[OstProto.mac]":{}}]},%3})")
        .arg(id)
        .arg(enabled ? "true" : "false", rate(value, unit));
    return QJsonDocument::fromJson(text.toUtf8()).object();
}
#endif

QJsonObject interleavedPort(const QString &agent, const QString &port,
                            const QJsonArray &entries)
{
    return {{"agent", agent}, {"port", port},
            {"transmit_mode", "interleaved"}, {"streams", entries}};
}

// A port with one Ethernet II stream at 'pps'
QJsonObject ethernetPort(const QString &agent, const QString &port, double pps)
{
    QJsonObject entry = scenarioEntry(9, pps);
    QJsonObject stream = entry.value("stream").toObject();
    QJsonArray protocols = stream.value("protocol").toArray();
    protocols.append(QJsonObject{{"protocol_id", QJsonObject{{"id", 200}}},
                                 {"[OstProto.eth2]", QJsonObject()}});
    stream["protocol"] = protocols;
    entry["stream"] = stream;
    return {{"agent", agent}, {"port", port},
            {"streams", QJsonArray{entry}}};
}

QJsonObject receivePort(const QString &agent, const QString &port)
{
    return {{"agent", agent}, {"port", port}, {"stream_stats", true}};
}

bool writeScenario(const QString &path, const QJsonArray &ports,
                   const QJsonValue &seed = QJsonValue::Undefined)
{
    QJsonObject root{
        {"format", "ostinato-scenario"}, {"version", 1}, {"ports", ports}};
    if (!seed.isUndefined())
        root["seed"] = seed;
    return writeFile(path, QJsonDocument(root).toJson());
}

// "code field" of each issue of the document
QStringList issuesOf(const Run &run)
{
    QStringList list;
    for (const QJsonValue &value : run.doc.value("issues").toArray()) {
        const QJsonObject issue = value.toObject();
        list << issue.value("code").toString() + " "
                    + issue.value("field").toString();
    }
    return list;
}

// The manifest of a port that has exact interleaved rates
QByteArray exactManifest()
{
    EngineCapabilities caps = FakeDrone::capabilities();
    caps.features = {QStringLiteral("exact_interleaved_rates")};
    return QJsonDocument(caps.toJson()).toJson(QJsonDocument::Compact);
}

// 'port' of a scenario, with its exact_rates
QJsonObject withExactRates(QJsonObject port, bool on)
{
    port["exact_rates"] = on;
    return port;
}

// A port with TCP connections in place of streams
QJsonObject astfPort(const QString &agent, const QString &port)
{
    return {{"agent", agent}, {"port", port},
            {"astf", QJsonObject{
                {"client_net", "16.0.0.0/24"}, {"server_net", "48.0.0.0/24"},
                {"connections_per_sec", 100}, {"duration_sec", 10},
                {"request_bytes", 100}, {"response_bytes", 1000},
                {"server_port", 80}}}};
}

} // namespace

class TestCli : public QObject
{
    Q_OBJECT

    QString tshark_;

private slots:
    void initTestCase()
    {
        OstProtocolManager = new ProtocolManager();
        tshark_ = QStandardPaths::findExecutable("tshark");
#ifdef Q_OS_WIN
        if (tshark_.isEmpty())
            tshark_ = QStandardPaths::findExecutable(
                "tshark", {"C:/Program Files/Wireshark"});
#endif
        OstProtoLib::setExternalApplicationPaths(
            tshark_, QStandardPaths::findExecutable("gzip"));
    }

    void importMatchesLibrary_data()
    {
        QTest::addColumn<QString>("capture");
        QTest::addColumn<bool>("legacy");
        QTest::addColumn<bool>("viaPdml");
        QTest::addColumn<QString>("output");

        const char *captures[] = {"pcap-le-usec.pcap", "pcap-be-nsec.pcap",
                                  "pcapng-le-single.pcapng",
                                  "pcapng-be-single.pcapng"};
        for (const char *capture : captures) {
            QTest::addRow("%s", capture)
                << QString(capture) << false << false
                << QStringLiteral("out.ostm");
            QTest::addRow("%s previous importer", capture)
                << QString(capture) << true << false
                << QStringLiteral("out.ostm");
        }
        QTest::newRow("via PDML")
            << QStringLiteral("pcap-le-usec.pcap") << false << true
            << QStringLiteral("out.ostm");
        QTest::newRow("spaces and non-Latin path")
            << QStringLiteral("pcap-le-usec.pcap") << false << false
            << QStringLiteral("a folder ñandú/прием 测试.ostm");
    }

    void importMatchesLibrary()
    {
        QFETCH(QString, capture);
        QFETCH(bool, legacy);
        QFETCH(bool, viaPdml);
        QFETCH(QString, output);

        if (tshark_.isEmpty()
                && (viaPdml || (legacy && capture.endsWith(".pcapng"))))
            QSKIP("this import needs tshark");

        OstProto::StreamConfigList expected;
        QVERIFY(libraryImport(corpus(capture), legacy, viaPdml, expected));
        QVERIFY(expected.stream_size() > 0);

        QTemporaryDir dir;
        const QString path = dir.filePath(output);
        QVERIFY(QDir().mkpath(QFileInfo(path).path()));
        QStringList args{"import", corpus(capture), "-o", path};
        if (legacy)
            args << "--legacy-importer";
        if (viaPdml)
            args << "--via-pdml";
        const Run run = runCli(args);
        CLI_COMPARE(run, "0 ok");
        QCOMPARE(run.doc.value("command").toString(), "import");
        QCOMPARE(run.doc.value("streams").toInt(), expected.stream_size());

        OstProto::StreamConfigList actual;
        OstmFileFormat ostm;
        QString error;
        QVERIFY2(ostm.open(path, actual, error), qPrintable(error));
        QVERIFY(google::protobuf::util::MessageDifferencer::Equals(actual,
                                                                  expected));
    }

    void exportRoundTrip_data()
    {
        QTest::addColumn<QString>("extension");
        QTest::newRow("pcap") << "pcap";
        QTest::newRow("pcapng") << "pcapng";
    }

    void exportRoundTrip()
    {
        QFETCH(QString, extension);
        QTemporaryDir dir;
        const QString ostm = dir.filePath("in.ostm");
        QVERIFY(writeStreams(ostm));
        const QList<QByteArray> original =
            frames(corpus("pcap-le-usec.pcap"));
        QCOMPARE(original.size(), 3);

        const QString capture = dir.filePath("out." + extension);
        Run run = runCli({"export", ostm, "-o", capture});
        CLI_COMPARE(run, "0 ok");
        QCOMPARE(run.doc.value("streams").toInt(), 3);
        QCOMPARE(frames(capture), original);

        const QString back = dir.filePath("back.ostm");
        CLI_COMPARE(runCli({"import", capture, "-o", back}), "0 ok");
        const QString again = dir.filePath("again." + extension);
        CLI_COMPARE(runCli({"export", back, "-o", again}), "0 ok");
        QCOMPARE(frames(again), original);
    }

    void failedImportKeepsOutput()
    {
        QTemporaryDir dir;
        const QString capture = dir.filePath("broken.pcap");
        const QString output = dir.filePath("keep.ostm");
        QVERIFY(writeFile(capture, "not a capture"));
        QVERIFY(writeFile(output, "what was there"));

        const Run run = runCli({"import", capture, "-o", output});
        CLI_COMPARE(run, "2 open_failed");
        QCOMPARE(readFile(output), QByteArray("what was there"));
    }

    void portsListsFakePorts()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        const Run run = runCli({"ports", "--drone", drone.address()});
        CLI_COMPARE(run, "0 ok");

        const QJsonArray ports = run.doc.value("ports").toArray();
        QCOMPARE(ports.size(), 2);
        const QJsonObject first = ports.at(0).toObject();
        QCOMPARE(first.value("id").toInt(), 1);
        QCOMPARE(first.value("name").toString(), "eth-fake0");
        QCOMPARE(first.value("description").toString(), "first fake port");
        QCOMPARE(first.value("speed_mbps").toDouble(), 1000.0);
        QCOMPARE(first.value("mtu").toInt(), 1500);
        QCOMPARE(first.value("transmit_mode").toString(), "sequential");
        QCOMPARE(first.value("link").toString(), "up");
        const QJsonObject second = ports.at(1).toObject();
        QCOMPARE(second.value("id").toInt(), 2);
        QCOMPARE(second.value("name").toString(), "eth-fake1");
        QCOMPARE(second.value("speed_mbps").toDouble(), 10000.0);
        QCOMPARE(second.value("mtu").toInt(), 9000);
        QCOMPARE(second.value("transmit_mode").toString(), "interleaved");
        QCOMPARE(second.value("link").toString(), "down");
        QVERIFY(drone.changes.isEmpty());
    }

    void portsIncludesManifest()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        const Run run = runCli({"ports", "--drone", drone.address()});
        CLI_COMPARE(run, "0 ok");

        const QJsonArray ports = run.doc.value("ports").toArray();
        QCOMPARE(ports.size(), 2);
        for (const QJsonValue &port : ports)
            QCOMPARE(port.toObject().value("capabilities").toObject(),
                     FakeDrone::capabilities().toJson());
        QVERIFY2(!run.doc.contains("warnings"), run.dump().constData());
        QCOMPARE(drone.capabilityCalls, 1);
    }

    // It is not asked what it does not have
    void portsOnLegacyDroneUsesLegacyManifest()
    {
        FakeDrone drone;
        drone.grantsCapabilities = false;
        QVERIFY(drone.start());
        const Run run = runCli({"ports", "--drone", drone.address()});
        CLI_COMPARE(run, "0 ok");

        const QJsonArray ports = run.doc.value("ports").toArray();
        QCOMPARE(ports.size(), 2);
        for (const QJsonValue &port : ports)
            QCOMPARE(port.toObject().value("capabilities").toObject(),
                     legacyCapabilities().toJson());
        QVERIFY2(!run.doc.contains("warnings"), run.dump().constData());
        QCOMPARE(drone.capabilityCalls, 0);
    }

    void portsWarnsAboutBadManifest()
    {
        FakeDrone drone;
        drone.manifests.insert(2, "{broken");
        QVERIFY(drone.start());
        const Run run = runCli({"ports", "--drone", drone.address()});
        CLI_COMPARE(run, "0 ok");

        const QJsonArray ports = run.doc.value("ports").toArray();
        QCOMPARE(ports.at(0).toObject().value("capabilities").toObject(),
                 FakeDrone::capabilities().toJson());
        QCOMPARE(ports.at(1).toObject().value("capabilities").toObject(),
                 legacyCapabilities().toJson());
        const QString warnings = run.doc.value("warnings").toString();
        QVERIFY2(warnings.startsWith("port 2: "), run.dump().constData());
        QVERIFY2(!warnings.contains("port 1"), run.dump().constData());
    }

    void agentsListsEnginesAndExcludedPorts()
    {
        // text of drone with control characters stays escaped
        const QJsonObject agent{
            {"drone_version", "1.3.0"},
            {"engines", QJsonArray{QJsonObject{{"engine_id", "pcap"},
                {"engine_version", "1.3.0"}, {"ports", QJsonArray{1, 2}}}}},
            {"excluded_ports", QJsonArray{QJsonObject{{"name", "docker0"},
                {"description", "\x1b[31mred\r\n"}, {"reason", "filtered"}}}}};
        FakeDrone drone;
        drone.agent = QJsonDocument(agent).toJson();
        QVERIFY(drone.start());
        const Run run = runCli({"agents", "--drone", drone.address()});
        CLI_COMPARE(run, "0 ok");

        QCOMPARE(run.doc.value("command").toString(), "agents");
        QCOMPARE(run.doc.value("agent").toObject(), agent);
        QVERIFY2(!run.doc.contains("warnings"), run.dump().constData());
        QVERIFY(!(run.out + run.err).contains('\x1b'));
        QCOMPARE(drone.capabilityCalls, 1);
        QVERIFY(drone.changes.isEmpty());
    }

    void agentsOfAnOldDrone()
    {
        // without the capability bit it is not asked; with it, but from before
        // agent_json, it answers with no such field
        for (bool grants : {false, true}) {
            FakeDrone drone;
            drone.grantsCapabilities = grants;
            QVERIFY(drone.start());
            const Run run = runCli({"agents", "--drone", drone.address()});
            CLI_COMPARE(run, "0 ok");

            QVERIFY(run.doc.contains("agent"));
            QVERIFY(run.doc.value("agent").isNull());
            QCOMPARE(run.doc.value("warnings").toString(),
                     "drone is too old to say what it is");
            QCOMPARE(drone.capabilityCalls, grants ? 1 : 0);
        }
    }

    void agentsDistrustsTheDrone_data()
    {
        QTest::addColumn<QByteArray>("agent");
        QTest::addColumn<QString>("warning");  // empty: accepted
        const QString notObject = "what drone says of itself is not a JSON "
                                  "object";
        const auto object = [](int size) {  // {"pad":"xxx..."}
            return "{\"pad\":\"" + QByteArray(size - 10, 'x') + "\"}";
        };

        QTest::newRow("empty") << QByteArray() << notObject;
        QTest::newRow("not JSON") << QByteArray("{broken") << notObject;
        QTest::newRow("array") << QByteArray("[{}]") << notObject;
        QTest::newRow("number") << QByteArray("7") << notObject;
        QTest::newRow("256 KiB") << object(256 * 1024) << QString();
        QTest::newRow("over 256 KiB") << object(256 * 1024 + 1)
            << "what drone says of itself is over 256 KiB";
    }

    void agentsDistrustsTheDrone()
    {
        QFETCH(QByteArray, agent);
        QFETCH(QString, warning);
        FakeDrone drone;
        drone.agent = agent;
        QVERIFY(drone.start());
        const Run run = runCli({"agents", "--drone", drone.address()});
        CLI_COMPARE(run, "0 ok");

        QCOMPARE(run.doc.value("warnings").toString(), warning);
        QVERIFY(run.doc.contains("agent"));
        QCOMPARE(run.doc.value("agent").isNull(), !warning.isEmpty());
        QCOMPARE(run.doc.value("agent").isObject(), warning.isEmpty());
    }

    // It may be ::1 first, where this drone does not listen
    void hostName()
    {
        FakeDrone drone;
        QVERIFY(drone.start());
        CLI_COMPARE(runCli({"ports", "--drone",
                            drone.address().replace("127.0.0.1", "localhost")}),
                    "0 ok");
    }

    void runAppliesStartsAndReports()
    {
        QTemporaryDir dir;
        const QString ostm = dir.filePath("in.ostm");
        const QString report = dir.filePath("report.json");
        QVERIFY(writeStreams(ostm));
        FakeDrone drone;
        QVERIFY(drone.start());

        const Run run = runCli({"run", "--drone", drone.address(), "--port",
                                "2", "--streams", ostm, "--report", report});
        CLI_COMPARE(run, "0 ok");
        QCOMPARE(drone.changes,
                 QStringList({"addStream", "modifyStream",
                              "resolveDeviceNeighbors", "build",
                              "startTransmit"}));
        QCOMPARE(drone.addedIds, QList<quint32>({1, 2, 3}));
        QCOMPARE(drone.startedPort, 2);
        QCOMPARE(drone.modified.port_id().id(), 2u);
        QCOMPARE(drone.modified.stream_size(), 3);
        for (int i = 0; i < 3; i++) {
            QCOMPARE(drone.modified.stream(i).stream_id().id(), quint32(i + 1));
            QCOMPARE(drone.modified.stream(i).core().ordinal(), quint32(i));
        }

        const QJsonObject port = run.doc.value("port").toObject();
        QCOMPARE(port.value("id").toInt(), 2);
        QCOMPARE(port.value("name").toString(), "eth-fake1");
        QCOMPARE(run.doc.value("transmit_mode").toString(), "interleaved");
        QCOMPARE(run.doc.value("streams").toInt(), 3);
        QCOMPARE(run.doc.value("tx_pkts").toInt(), 100);
        QCOMPARE(run.doc.value("tx_bytes").toInt(), 6400);
        QCOMPARE(run.doc.value("tx_attempts").toInt(), 103);
        QCOMPARE(run.doc.value("tx_failures").toInt(), 3);
        QCOMPARE(run.doc.value("tx_seconds").toDouble(), 0.5);
        const QJsonObject stream =
            run.doc.value("stream_stats").toArray().at(0).toObject();
        QCOMPARE(stream.value("guid").toInt(), 77);
        QCOMPARE(stream.value("tx_pkts").toInt(), 100);
        QCOMPARE(stream.value("rx_pkts").toInt(), 99);
        QCOMPARE(stream.value("tx_duration").toDouble(), 0.5);
        QVERIFY(stream.contains("sequence"));
        QVERIFY2(stream.value("sequence").isNull(), run.dump().constData());
        QVERIFY(stream.contains("latency_stats"));
        QVERIFY2(stream.value("latency_stats").isNull(),
                 run.dump().constData());
        QCOMPARE(QJsonDocument::fromJson(readFile(report)).object(), run.doc);
    }

    void runReportsSequenceCounts()
    {
        QTemporaryDir dir;
        const QString ostm = dir.filePath("in.ostm");
        QVERIFY(writeStreams(ostm));
        FakeDrone drone;
        drone.sequences = true;
        QVERIFY(drone.start());

        const Run run = runCli({"run", "--drone", drone.address(), "--port",
                                "2", "--streams", ostm});
        CLI_COMPARE(run, "0 ok");
        const QJsonObject stream =
            run.doc.value("stream_stats").toArray().at(0).toObject();
        const QJsonObject expected{
            {"unique", 98}, {"duplicates", 1}, {"reordered", 2},
            {"max_reorder_depth", 3}, {"late", 4}, {"stale", 5},
            {"gaps", QJsonObject{{"1", 6}, {"2-3", 7}, {"4-7", 8},
                                 {"8-15", 9}, {"16+", 10}}}};
        QCOMPARE(stream.value("sequence").toObject(), expected);
    }

    void runReportsLatencyStats()
    {
        QTemporaryDir dir;
        const QString ostm = dir.filePath("in.ostm");
        QVERIFY(writeStreams(ostm));
        FakeDrone drone;
        drone.latency.set_latency(4000);
        drone.latency.set_latency_samples(120);
        drone.latency.set_latency_min(-5);
        drone.latency.set_latency_max(9000);
        drone.latency.set_latency_stddev(12.5);
        drone.latency.set_latency_p50(3000);
        drone.latency.set_latency_p95(5000);
        drone.latency.set_latency_p99(8000);
        drone.latency.set_ipdv_min(-700);
        drone.latency.set_ipdv_max(500);
        drone.latency.set_ipdv_p99_abs(650);
        drone.latency.set_timestamp_source("software-pcap");
        QVERIFY(drone.start());

        const Run run = runCli({"run", "--drone", drone.address(), "--port",
                                "2", "--streams", ostm});
        CLI_COMPARE(run, "0 ok");
        const QJsonObject stream =
            run.doc.value("stream_stats").toArray().at(0).toObject();
        QCOMPARE(stream.value("latency").toInt(), 4000);
        const QJsonObject expected{
            {"samples", 120}, {"min_ns", -5}, {"max_ns", 9000},
            {"stddev_ns", 12.5}, {"p50_ns", 3000}, {"p95_ns", 5000},
            {"p99_ns", 8000}, {"p999_ns", QJsonValue::Null},
            {"ipdv", QJsonObject{{"min_ns", -700}, {"max_ns", 500},
                                 {"p99_abs_ns", 650}}},
            {"timestamp_source", "software-pcap"}};
        QCOMPARE(stream.value("latency_stats").toObject(), expected);
    }

    // Too few samples for a percentile, or for IPDV: null, not zero
    void runReportsMissingLatencyAsNull_data()
    {
        QTest::addColumn<int>("samples");
        QTest::newRow("one sample") << 1;
        QTest::newRow("two samples") << 2;
    }

    void runReportsMissingLatencyAsNull()
    {
        QFETCH(int, samples);
        QTemporaryDir dir;
        const QString ostm = dir.filePath("in.ostm");
        QVERIFY(writeStreams(ostm));
        FakeDrone drone;
        drone.latency.set_latency_samples(quint64(samples));
        if (samples > 1) {
            drone.latency.set_latency_p50(3000);
            drone.latency.set_ipdv_min(-7);
            drone.latency.set_ipdv_max(-7);
        }
        QVERIFY(drone.start());

        const Run run = runCli({"run", "--drone", drone.address(), "--port",
                                "2", "--streams", ostm});
        CLI_COMPARE(run, "0 ok");
        const QJsonObject latency = run.doc.value("stream_stats").toArray()
            .at(0).toObject().value("latency_stats").toObject();
        QCOMPARE(latency.value("samples").toInt(), samples);
        QCOMPARE(latency.value("p50_ns"),
                 samples > 1 ? QJsonValue(3000) : QJsonValue(QJsonValue::Null));
        for (const char *key : {"p95_ns", "p99_ns", "p999_ns"}) {
            QVERIFY2(latency.contains(key), key);
            QVERIFY2(latency.value(key).isNull(), key);
        }
        QVERIFY(latency.contains("ipdv"));
        const QJsonObject ipdv{{"min_ns", -7}, {"max_ns", -7},
                               {"p99_abs_ns", QJsonValue::Null}};
        QCOMPARE(latency.value("ipdv"), samples > 1
                     ? QJsonValue(ipdv) : QJsonValue(QJsonValue::Null));
    }

    // A 1.3.0 drone does not say that nothing failed
    void runWithoutSendCountersReportsNull()
    {
        QTemporaryDir dir;
        const QString ostm = dir.filePath("in.ostm");
        QVERIFY(writeStreams(ostm));
        FakeDrone drone;
        drone.sendsCounters = false;
        QVERIFY(drone.start());

        const Run run = runCli({"run", "--drone", drone.address(), "--port",
                                "2", "--streams", ostm});
        CLI_COMPARE(run, "0 ok");
        QCOMPARE(run.doc.value("tx_pkts").toInt(), 100);
        QVERIFY(run.doc.contains("tx_attempts"));
        QVERIFY2(run.doc.value("tx_attempts").isNull(), run.dump().constData());
        QVERIFY(run.doc.contains("tx_failures"));
        QVERIFY2(run.doc.value("tx_failures").isNull(), run.dump().constData());
    }

    // It opens, without what this version does not know
    void newerFileWarns()
    {
        QTemporaryDir dir;
        const QString ostm = dir.filePath("in.ostm");
        QVERIFY(writeStreams(ostm));
        QVERIFY(makeNewer(ostm));
        FakeDrone drone;
        QVERIFY(drone.start());

        for (const Run &run : {
                 runCli({"export", ostm, "-o", dir.filePath("out.pcap")}),
                 runCli({"run", "--drone", drone.address(), "--port", "1",
                         "--streams", ostm})}) {
            CLI_COMPARE(run, "0 ok");
            QVERIFY2(run.doc.value("warnings").toString()
                         .contains("newer version"),
                     run.dump().constData());
        }
    }

    // drone is still counting the packets of the transmission before
    void runCountsOnlyItsPackets()
    {
        QTemporaryDir dir;
        const QString ostm = dir.filePath("in.ostm");
        QVERIFY(writeStreams(ostm));
        FakeDrone drone;
        drone.latePkts = 50;
        QVERIFY(drone.start());

        const Run run = runCli({"run", "--drone", drone.address(), "--port",
                                "1", "--streams", ostm});
        CLI_COMPARE(run, "0 ok");
        QCOMPARE(run.doc.value("tx_pkts").toInt(), 100);
    }

    // drone cuts them without a word, and the counters do not show it
    void runWarnsAboutCutFrames()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("in.ostm");
        OstProto::StreamConfigList streams;
        QVERIFY(libraryImport(corpus("pcap-le-usec.pcap"), false, false,
                              streams));
        streams.mutable_stream(0)->mutable_core()->set_frame_len(20000);
        OstmFileFormat ostm;
        QString error;
        QVERIFY(ostm.save(streams, path, error));
        FakeDrone drone;
        QVERIFY(drone.start());

        const Run run = runCli({"run", "--drone", drone.address(), "--port",
                                "1", "--streams", path});
        CLI_COMPARE(run, "0 ok");
        QVERIFY2(run.doc.value("warnings").toString().contains("1 of 3"),
                 run.dump().constData());
    }

    void portWithStreamsNeedsReplace()
    {
        QTemporaryDir dir;
        const QString ostm = dir.filePath("in.ostm");
        QVERIFY(writeStreams(ostm));
        FakeDrone drone;
        drone.streamIds = {7, 9};
        QVERIFY(drone.start());

        const QStringList args{"run", "--drone", drone.address(), "--port",
                               "eth-fake0", "--streams", ostm};
        const Run refused = runCli(args);
        CLI_COMPARE(refused, "4 port_has_streams");
        QCOMPARE(refused.doc.value("error").toObject().value("message")
                     .toString(),
                 "the port has streams: --replace-streams deletes them");
        QVERIFY(drone.changes.isEmpty());

        CLI_COMPARE(runCli(args + QStringList{"--replace-streams"}), "0 ok");
        QCOMPARE(drone.changes.value(0), "deleteStream");
        QCOMPARE(drone.deletedIds, QList<quint32>({7, 9}));
        QCOMPARE(drone.startedPort, 1);
    }

    void transmittingPortIsRefused()
    {
        QTemporaryDir dir;
        const QString ostm = dir.filePath("in.ostm");
        QVERIFY(writeStreams(ostm));
        FakeDrone drone;
        drone.transmitting = true;
        drone.txPolls = -1;
        QVERIFY(drone.start());

        CLI_COMPARE(runCli({"run", "--drone", drone.address(), "--port", "1",
                            "--streams", ostm, "--replace-streams"}),
                    "4 port_busy");
        QVERIFY(drone.changes.isEmpty());
    }

    void buildErrorDoesNotTransmit()
    {
        QTemporaryDir dir;
        const QString ostm = dir.filePath("in.ostm");
        const QString report = dir.filePath("report.json");
        QVERIFY(writeStreams(ostm));
        QVERIFY(writeFile(report, "an older report"));
        FakeDrone drone;
        drone.buildError = "frame 1 could not be built";
        QVERIFY(drone.start());

        const Run run = runCli({"run", "--drone", drone.address(), "--port",
                                "1", "--streams", ostm, "--report", report});
        CLI_COMPARE(run, "4 build_failed");
        QVERIFY(run.out.contains("frame 1 could not be built"));
        QVERIFY(!drone.changes.contains("startTransmit"));
        QCOMPARE(readFile(report), QByteArray("an older report"));
    }

    void refusedCallExits4()
    {
        QTemporaryDir dir;
        const QString ostm = dir.filePath("in.ostm");
        QVERIFY(writeStreams(ostm));
        FakeDrone drone;
        drone.refuseAdd = true;
        QVERIFY(drone.start());

        const Run run = runCli({"run", "--drone", drone.address(), "--port",
                                "1", "--streams", ostm});
        CLI_COMPARE(run, "4 drone_refused");
        QVERIFY(run.out.contains("fake refusal"));
        QVERIFY(!drone.changes.contains("startTransmit"));
    }

    void droppedConnectionExits3()
    {
        QTemporaryDir dir;
        const QString ostm = dir.filePath("in.ostm");
        QVERIFY(writeStreams(ostm));
        FakeDrone drone;
        drone.dropAtBuild = true;
        QVERIFY(drone.start());

        CLI_COMPARE(runCli({"run", "--drone", drone.address(), "--port", "1",
                            "--streams", ostm}),
                    "3 connection_lost");
        QVERIFY(!drone.changes.contains("startTransmit"));
    }

    void runTimeoutStopsAndReports()
    {
        QTemporaryDir dir;
        const QString ostm = dir.filePath("in.ostm");
        const QString report = dir.filePath("report.json");
        QVERIFY(writeStreams(ostm));
        FakeDrone drone;
        drone.txPolls = -1;
        QVERIFY(drone.start());

        const Run run = runCli({"run", "--drone", drone.address(), "--port",
                                "1", "--streams", ostm, "--timeout", "1",
                                "--report", report});
        CLI_COMPARE(run, "5 timeout");
        QCOMPARE(drone.changes.last(), "stopTransmit");
        QCOMPARE(run.doc.value("tx_pkts").toInt(), 100);
        QCOMPARE(QJsonDocument::fromJson(readFile(report)).object(), run.doc);
    }

    void unreachableDroneExitsQuickly()
    {
        QTcpServer closed;
        QVERIFY(closed.listen(QHostAddress::LocalHost, 0));
        const QString address =
            QStringLiteral("127.0.0.1:%1").arg(closed.serverPort());
        closed.close();

        QElapsedTimer clock;
        clock.start();
        CLI_COMPARE(runCli({"ports", "--drone", address}), "3 unreachable");
        // On Windows it takes the whole deadline of the CLI, 4 s; the rest is
        // for a busy computer
        QVERIFY2(clock.elapsed() < 8000,
                 qPrintable(QString::number(clock.elapsed())));
    }

    void wrongTokenExits3()
    {
        QTemporaryDir dir;
        const QString good = dir.filePath("good.token");
        const QString wrong = dir.filePath("wrong.token");
        QVERIFY(writeFile(good, QByteArray(kToken) + "\r\n"));
        QVERIFY(writeFile(wrong, QByteArray(kWrongToken) + "\n"));
        FakeDrone drone;
        drone.token = kToken;
        QVERIFY(drone.start());
        const QStringList args{"ports", "--drone", drone.address()};

        for (const Run &run : {runCli(args + QStringList{"--token-file", wrong}),
                               runCli(args, kWrongToken),
                               // the file wins over the variable
                               runCli(args + QStringList{"--token-file", wrong},
                                      kToken),
                               runCli(args)}) {
            CLI_COMPARE(run, "3 auth_failed");
            QVERIFY(!(run.out + run.err).contains(kWrongToken));
            QVERIFY(!(run.out + run.err).contains(kToken));
        }
        for (const Run &run : {runCli(args + QStringList{"--token-file", good}),
                               runCli(args, kToken)}) {
            CLI_COMPARE(run, "0 ok");
            QVERIFY(!(run.out + run.err).contains(kToken));
        }
    }

    // With the text of drone, which says how long to wait
    void wrongTokenPauseSaysHowLong()
    {
        PausingDrone drone;
        drone.token = kToken;
        QVERIFY(drone.start());
        const QStringList args{"ports", "--drone", drone.address()};

        CLI_COMPARE(runCli(args, kWrongToken), "3 auth_failed");
        const Run run = runCli(args, kToken);
        CLI_COMPARE(run, "3 auth_failed");
        QCOMPARE(run.doc.value("error").toObject().value("message").toString(),
            QString("Too many wrong tokens from this address: wait 1 s"));
        QVERIFY(!(run.out + run.err).contains(kToken));
    }

    void tlsConnects()
    {
        FakeDrone drone;
        QVERIFY(drone.start(RpcTlsMode::Required));
        const Run run = runCli({"ports", "--drone", drone.address(), "--tls",
                                "--pin", kPin});
        CLI_COMPARE(run, "0 ok");
        QCOMPARE(run.doc.value("ports").toArray().size(), 2);
    }

    void tlsPinMismatchExits3()
    {
        FakeDrone drone;
        QVERIFY(drone.start(RpcTlsMode::Optional));
        const QString other = QString(64, '0');
        const Run run = runCli({"ports", "--drone", drone.address(), "--tls",
                                "--pin", other});
        CLI_COMPARE(run, "3 tls_pin_mismatch");
        const QJsonObject error = run.doc.value("error").toObject();
        QCOMPARE(error.value("presented").toString(), kPinText);
        QCOMPARE(error.value("pinned").toString(),
                 QByteArray(32, '\0').toHex(':'));
    }

    void tlsRequiredExits3()
    {
        FakeDrone drone;
        QVERIFY(drone.start(RpcTlsMode::Required));
        CLI_COMPARE(runCli({"ports", "--drone", drone.address()}),
                    "3 tls_required");
    }

    // Never back to clear text
    void tlsAgainstPlainDroneExits3()
    {
        FakeDrone drone;
        drone.token = kToken;
        QVERIFY(drone.start());
        CLI_COMPARE(runCli({"ports", "--drone", drone.address(), "--tls",
                            "--pin", kPin}, kToken),
                    "3 tls_failed");
    }

    void usageErrorsExit1_data()
    {
        QTest::addColumn<QStringList>("args");
        const QStringList run{"run", "--drone", "127.0.0.1:1", "--port", "1",
                              "--streams", "{ostm}"};
        const QStringList ports{"ports", "--drone", "127.0.0.1:1"};

        QTest::newRow("no command") << QStringList();
        QTest::newRow("unknown command") << QStringList{"frobnicate"};
        QTest::newRow("unknown option")
            << (ports + QStringList{"--replace-streams"});
        QTest::newRow("token on the command line")
            << (ports + QStringList{"--token", kToken});
        QTest::newRow("no -o") << QStringList{"import", "{pcap}"};
        QTest::newRow("no capture") << QStringList{"import", "-o", "x.ostm"};
        QTest::newRow("import extension")
            << QStringList{"import", "{pcap}", "-o", "x.pcap"};
        QTest::newRow("export extension")
            << QStringList{"export", "{ostm}", "-o", "x.ostm"};
        QTest::newRow("both importers")
            << QStringList{"import", "{pcap}", "-o", "x.ostm",
                           "--via-pdml", "--legacy-importer"};
        QTest::newRow("import onto itself")
            << QStringList{"import", "{ostm}", "-o", "{ostm}"};
        QTest::newRow("report onto the streams")
            << (run + QStringList{"--report", "{ostm}"});
        QTest::newRow("no --drone") << QStringList{"ports"};
        QTest::newRow("port out of range")
            << QStringList{"ports", "--drone", "127.0.0.1:65536"};
        QTest::newRow("port 0")
            << QStringList{"ports", "--drone", "127.0.0.1:0"};
        QTest::newRow("bare IPv6")
            << QStringList{"ports", "--drone", "::1"};
        QTest::newRow("--tls without --pin") << (ports + QStringList{"--tls"});
        QTest::newRow("--pin without --tls")
            << (ports + QStringList{"--pin", kPin});
        QTest::newRow("short pin")
            << (ports + QStringList{"--tls", "--pin", "B0:78"});
        QTest::newRow("pin with other text")
            << (ports + QStringList{"--tls", "--pin",
                                    QString(kPin).replace(0, 2, "zz")});
        QTest::newRow("agents without --drone") << QStringList{"agents"};
        QTest::newRow("agents with a file")
            << QStringList{"agents", "x", "--drone", "127.0.0.1:1"};
        QTest::newRow("agents unknown option")
            << QStringList{"agents", "--drone", "127.0.0.1:1", "--port", "1"};
        QTest::newRow("--timeout 0") << (run + QStringList{"--timeout", "0"});
        QTest::newRow("--timeout too long")
            << (run + QStringList{"--timeout", "86401"});
    }

    void usageErrorsExit1()
    {
        QFETCH(QStringList, args);
        QTemporaryDir dir;
        const QString ostm = dir.filePath("in.ostm");
        QVERIFY(writeStreams(ostm));
        const QByteArray before = readFile(ostm);
        for (QString &arg : args) {
            arg.replace("{ostm}", ostm);
            arg.replace("{pcap}", corpus("pcap-le-usec.pcap"));
        }
        const Run run = runCli(args);
        CLI_COMPARE(run, "1 usage");
        QCOMPARE(readFile(ostm), before);
        QVERIFY(!(run.out + run.err).contains(kToken));
    }

    void missingFileExits2_data()
    {
        QTest::addColumn<QStringList>("args");
        QTest::addColumn<QString>("code");
        const QStringList run{"run", "--drone", "127.0.0.1:1", "--port", "1",
                              "--streams"};

        QTest::newRow("capture")
            << QStringList{"import", "{dir}/no.pcap", "-o", "{dir}/x.ostm"}
            << "open_failed";
        QTest::newRow("capture, previous importer")
            << QStringList{"import", "{dir}/no.pcap", "-o", "{dir}/x.ostm",
                           "--legacy-importer"}
            << "open_failed";
        QTest::newRow("streams to export")
            << QStringList{"export", "{dir}/no.ostm", "-o", "{dir}/x.pcap"}
            << "open_failed";
        QTest::newRow("output folder")
            << QStringList{"export", "{dir}/in.ostm", "-o",
                           "{dir}/no/x.pcap"}
            << "save_failed";
        QTest::newRow("scenario")
            << QStringList{"validate", "{dir}/no.json"} << "open_failed";
        QTest::newRow("streams to run")
            << (run + QStringList{"{dir}/no.ostm"}) << "open_failed";
        QTest::newRow("no streams to run")
            << (run + QStringList{"{dir}/empty.ostm"}) << "no_streams";
        QTest::newRow("token file")
            << (run + QStringList{"{dir}/in.ostm", "--token-file",
                                  "{dir}/no.token"})
            << "open_failed";
        QTest::newRow("short token")
            << (run + QStringList{"{dir}/in.ostm", "--token-file",
                                  "{dir}/short.token"})
            << "bad_token";
        QTest::newRow("token file too big")
            << (run + QStringList{"{dir}/in.ostm", "--token-file",
                                  "{dir}/big.token"})
            << "bad_token";
        QTest::newRow("report folder")
            << (run + QStringList{"{dir}/in.ostm", "--report",
                                  "{dir}/no/r.json"})
            << "report_not_writable";
    }

    void missingFileExits2()
    {
        QFETCH(QStringList, args);
        QFETCH(QString, code);
        QTemporaryDir dir;
        QVERIFY(writeStreams(dir.filePath("in.ostm")));
        OstProto::StreamConfigList none;
        none.mutable_port_id()->set_id(0);
        OstmFileFormat ostm;
        QString error;
        QVERIFY(ostm.save(none, dir.filePath("empty.ostm"), error));
        QVERIFY(writeFile(dir.filePath("short.token"), "short\n"));
        QVERIFY(writeFile(dir.filePath("big.token"), QByteArray(5000, 'a')));
        for (QString &arg : args)
            arg.replace("{dir}", dir.path());

        const Run run = runCli(args);
        QCOMPARE(run.summary(), "2 " + code);
        QVERIFY(!QFile::exists(dir.filePath("x.ostm")));
    }

    void unknownPortExits2()
    {
        QTemporaryDir dir;
        const QString ostm = dir.filePath("in.ostm");
        QVERIFY(writeStreams(ostm));
        FakeDrone drone;
        QVERIFY(drone.start());

        for (const char *port : {"3", "eth-fake", "ETH-FAKE0"})
            CLI_COMPARE(runCli({"run", "--drone", drone.address(), "--port",
                                port, "--streams", ostm}),
                        "2 port_not_found");
        QVERIFY(drone.changes.isEmpty());
    }

    void validateReportsIssuesAsJson()
    {
        QTemporaryDir dir;
        const QString file = dir.filePath("s.json");
        QTcpServer agent;
        QVERIFY(agent.listen(QHostAddress::LocalHost, 0));
        const QString address =
            QStringLiteral("127.0.0.1:%1").arg(agent.serverPort());

        QVERIFY(writeScenario(file, {scenarioPort(
            address, "1", rate(0, "pps"))}));
        const Run bad = runCli({"validate", file});
        CLI_COMPARE(bad, "2 invalid_scenario");
        QCOMPARE(issuesOf(bad), QStringList(
                     "invalid_value ports[0].streams[0].rate.value"));
        const QJsonObject issue = bad.doc.value("issues").toArray()[0]
                                      .toObject();
        QVERIFY(!issue.value("reason").toString().isEmpty());
        QVERIFY(!issue.value("recommendation").toString().isEmpty());

        QVERIFY(writeScenario(file, {scenarioPort(address, "1"),
                                     scenarioPort(address, "2")}));
        const Run good = runCli({"validate", file});
        CLI_COMPARE(good, "0 ok");
        QCOMPARE(good.doc.value("ports").toInt(), 2);
        QCOMPARE(good.doc.value("streams").toInt(), 2);
        // Where a run would connect
        QCOMPARE(good.doc.value("agents").toArray(), QJsonArray{address});
        QVERIFY(!agent.hasPendingConnections());
    }

    void validateOnlineChecksThePort()
    {
        QTemporaryDir dir;
        const QString file = dir.filePath("s.json");
        FakeDrone drone;
        drone.noSpeed = true;
        EngineCapabilities caps = FakeDrone::capabilities();
        caps.protocols = {200};
        drone.manifests[1] = QJsonDocument(caps.toJson()).toJson();
        QVERIFY(drone.start());

        QVERIFY(writeScenario(file, {scenarioPort(
            drone.address(), "1",
            rate(10, "line_percent"))}));
        const Run bad = runCli({"validate", file, "--online"});
        CLI_COMPARE(bad, "2 invalid_scenario");
        QCOMPARE(issuesOf(bad), QStringList({
            "out_of_range ports[0].streams[0].rate.value",
            "unsupported_feature "
            "ports[0].streams[0].stream.protocol[0].protocol_id"}));

        QVERIFY(writeScenario(file, {scenarioPort(drone.address(), "2")}));
        CLI_COMPARE(runCli({"validate", file, "--online"}), "0 ok");
        QVERIFY(writeScenario(file, {scenarioPort(drone.address(), "9")}));
        CLI_COMPARE(runCli({"validate", file, "--online"}),
                    "2 port_not_found");
        QVERIFY(drone.changes.isEmpty());
    }

    // A drone that does not know the length list: nothing of the port changes,
    // although its streams would be deleted first
    void runValidatesBeforeTouchingPort()
    {
        QTemporaryDir dir;
        const QString ostm = dir.filePath("in.ostm");
        OstProto::StreamConfigList streams;
        QVERIFY(libraryImport(corpus("pcap-le-usec.pcap"), false, false,
                              streams));
        OstProto::StreamCore *core = streams.mutable_stream(0)->mutable_core();
        core->set_len_mode(OstProto::StreamCore::e_fl_list);
        core->add_length_list()->set_length(64);
        OstmFileFormat format;
        QString error;
        QVERIFY(format.save(streams, ostm, error));
        FakeDrone drone;
        drone.grantsCapabilities = false;
        drone.streamIds = {7};
        QVERIFY(drone.start());

        const Run file = runCli({"run", "--drone", drone.address(), "--port",
                                 "1", "--streams", ostm, "--replace-streams"});
        CLI_COMPARE(file, "2 invalid_streams");
        QCOMPARE(issuesOf(file),
                 QStringList("unsupported_feature stream[0].core.len_mode"));
        QVERIFY2(file.doc.value("issues").toArray()[0].toObject()
                     .value("reason").toString().contains("length mode list"),
                 file.dump().constData());
        QVERIFY(drone.changes.isEmpty());

        const QString scenario = dir.filePath("s.json");
        QVERIFY(writeScenario(scenario, {scenarioPort(
            drone.address(), "1", QString(), "sequential",
            R"(64,"len_mode":"e_fl_list","length_list":[{"length":64}])")},
            42));
        const Run run = runCli({"run", "--scenario", scenario,
                                "--replace-streams"});
        CLI_COMPARE(run, "2 invalid_scenario");
        QCOMPARE(issuesOf(run), QStringList({
            "unsupported_feature ports[0].streams[0].stream.core.len_mode",
            "unsupported_feature "
            "ports[0].streams[0].stream.core.random_seed"}));
        QVERIFY(drone.changes.isEmpty());
    }

    // The same stream_id on two ports does not send the same frames
    void runScenarioSeedsStreams()
    {
        QTemporaryDir dir;
        const QString file = dir.filePath("s.json");
        FakeDrone drone;
        drone.manifests[1] = drone.manifests[2] =
            QJsonDocument(pcapCapabilities().toJson()).toJson();
        QVERIFY(drone.start());
        QVERIFY(writeScenario(file, {scenarioPort(drone.address(), "1"),
                                     scenarioPort(drone.address(), "2")},
                              42));

        CLI_COMPARE(runCli({"run", "--scenario", file}), "0 ok");
        for (int p = 0; p < 2; p++) {
            const auto sent = drone.modifiedByPort.value(p + 1);
            QCOMPARE(sent.stream_size(), 1);
            QCOMPARE(quint64(sent.stream(0).core().random_seed()),
                     streamSeed(streamSeed(42, p), 9));
        }
    }

    void runScenarioAgainstFakeDrone()
    {
        QTemporaryDir dir;
        const QString file = dir.filePath("s.json");
        const QString report = dir.filePath("report.json");
        FakeDrone one, two;
        QVERIFY(one.start());
        QVERIFY(two.start());
        // Port 1 of 'one' is sequential and port 2 interleaved: both change
        QVERIFY(writeScenario(file, {
            scenarioPort(one.address(), "1",
                         rate(1000, "pps"),
                         "interleaved"),
            scenarioPort(one.address(), "eth-fake1",
                         rate(10, "line_percent") + ",\"duration_sec\":0.5",
                         "sequential", "1518"),
            scenarioPort(two.address(), "eth-fake0",
                         rate(512000, "bps_l2") + ",\"duration_sec\":2.5")}));

        const Run run = runCli({"run", "--scenario", file,
                                "--report", report});
        CLI_COMPARE(run, "0 ok");
        const QStringList setup{"addStream", "modifyStream",
                                "resolveDeviceNeighbors", "build"};
        QCOMPARE(one.changes,
                 (QStringList{"modifyPort"} + setup + QStringList{"modifyPort"}
                  + setup + QStringList{"startTransmit", "startTransmit"}));
        QCOMPARE(two.changes, setup + QStringList{"startTransmit"});
        QCOMPARE(one.modes.value(1), int(OstProto::kInterleavedTransmit));
        QCOMPARE(one.modes.value(2), int(OstProto::kSequentialTransmit));
        QCOMPARE(one.startedPorts, QList<int>({1, 2}));
        QCOMPARE(two.startedPorts, QList<int>({1}));

        const auto control = [](FakeDrone &drone, quint32 id) {
            return drone.modifiedByPort.value(id).stream(0).control();
        };
        QCOMPARE(control(one, 1).packets_per_sec(), 1000.0);
        QVERIFY(qAbs(control(one, 2).packets_per_sec() - 81274.38) < 0.01);
        QCOMPARE(control(one, 2).num_packets(), 40637u);
        QCOMPARE(control(two, 1).packets_per_sec(), 1000.0);
        QCOMPARE(control(two, 1).num_packets(), 2500u);

        const QJsonArray ports = run.doc.value("ports").toArray();
        QCOMPARE(ports.size(), 3);
        QCOMPARE(ports[0].toObject().value("agent").toString(), one.address());
        QCOMPARE(ports[0].toObject().value("transmit_mode").toString(),
                 "interleaved");
        QCOMPARE(ports[1].toObject().value("port").toObject()
                     .value("id").toInt(), 2);
        // Both counters were read before either port of 'one' started
        QCOMPARE(ports[0].toObject().value("tx_pkts").toInt(), 200);
        QCOMPARE(ports[2].toObject().value("agent").toString(), two.address());
        for (const char *key : {"streams", "tx_bytes", "tx_attempts",
                                "tx_failures", "tx_seconds", "stream_stats"})
            QVERIFY2(ports[2].toObject().contains(key), key);
        QCOMPARE(QJsonDocument::fromJson(readFile(report)).object(), run.doc);
    }

    void runScenarioChangesNothingIfAPortFails_data()
    {
        QTest::addColumn<QString>("problem");
        QTest::addColumn<QString>("expected");
        QTest::newRow("busy") << "busy" << "4 port_busy";
        QTest::newRow("has streams") << "streams" << "4 port_has_streams";
        QTest::newRow("no such port") << "missing" << "2 port_not_found";
        QTest::newRow("by id and by name")
            << "twice" << "2 invalid_scenario";
    }

    void runScenarioChangesNothingIfAPortFails()
    {
        QFETCH(QString, problem);
        QFETCH(QString, expected);
        QTemporaryDir dir;
        const QString file = dir.filePath("s.json");
        FakeDrone one, two;
        if (problem == "busy") {
            two.transmitting = true;
            two.txPolls = -1;
        } else if (problem == "streams") {
            two.streamIds = {7};
        }
        QVERIFY(one.start());
        QVERIFY(two.start());
        QJsonArray ports{scenarioPort(one.address(), "1"),
                         scenarioPort(two.address(),
                                      problem == "missing" ? "9" : "1")};
        if (problem == "twice")
            ports.append(scenarioPort(two.address(), "eth-fake0"));
        QVERIFY(writeScenario(file, ports));

        const Run run = runCli({"run", "--scenario", file});
        CLI_COMPARE(run, expected.toLatin1());
        if (problem == "twice")
            QCOMPARE(issuesOf(run),
                     QStringList("duplicate_port ports[2].port"));
        else
            QCOMPARE(run.doc.value("error").toObject().value("agent")
                         .toString(), two.address());
        QVERIFY(one.changes.isEmpty());
        QVERIFY(two.changes.isEmpty());
    }

    void runScenarioStopsTheOthers()
    {
        QTemporaryDir dir;
        const QString file = dir.filePath("s.json");
        FakeDrone lost, other;
        lost.txPolls = other.txPolls = -1;
        lost.dropWhileTransmitting = true;
        QVERIFY(lost.start());
        QVERIFY(other.start());
        QVERIFY(writeScenario(file, {scenarioPort(lost.address(), "1"),
                                     scenarioPort(other.address(), "1")}));

        const Run run = runCli({"run", "--scenario", file});
        CLI_COMPARE(run, "3 connection_lost");
        QCOMPARE(run.doc.value("error").toObject().value("agent").toString(),
                 lost.address());
        QCOMPARE(other.changes.last(), "stopTransmit");
    }

    // An engine that breaks half way ends the run, and stops the others
    void engineFailureExits4()
    {
        QTemporaryDir dir;
        const QString file = dir.filePath("s.json");
        const QString ostm = dir.filePath("in.ostm");
        QVERIFY(writeStreams(ostm));
        FakeDrone failing, other;
        failing.txError = QStringLiteral("fake engine broke");
        other.txPolls = -1;
        QVERIFY(failing.start());
        QVERIFY(other.start());
        QVERIFY(writeScenario(file, {scenarioPort(failing.address(), "1"),
                                     scenarioPort(other.address(), "1")}));

        const Run run = runCli({"run", "--scenario", file});
        CLI_COMPARE(run, "4 engine_failed");
        QVERIFY(run.out.contains("fake engine broke"));
        QCOMPARE(run.doc.value("error").toObject().value("agent").toString(),
                 failing.address());
        QCOMPARE(other.changes.last(), "stopTransmit");

        FakeDrone single;
        single.txError = failing.txError;
        QVERIFY(single.start());
        CLI_COMPARE(runCli({"run", "--drone", single.address(), "--port", "1",
                            "--streams", ostm}),
                    "4 engine_failed");
    }

    void cutTransmitIsAFailure_data()
    {
        QTest::addColumn<QString>("engine");    // empty: drone sends no manifest
        QTest::addColumn<QByteArray>("outcome");
        QTest::newRow("pcap port") << "pcap" << QByteArray("4 transmit_stopped");
        QTest::newRow("no manifests")
            << QString() << QByteArray("4 transmit_stopped");
        QTest::newRow("external engine")
            << "trex-stl" << QByteArray("4 engine_failed");
    }

    // drone stopped the port at its limit of time: the run did not end well
    void cutTransmitIsAFailure()
    {
        QFETCH(QString, engine);
        QFETCH(QByteArray, outcome);
        QTemporaryDir dir;
        const QString ostm = dir.filePath("in.ostm");
        QVERIFY(writeStreams(ostm));
        FakeDrone drone;
        drone.txError = QStringLiteral(
            "stopped after 60 s, the limit of Safety/MaxDuration");
        if (engine.isEmpty()) {
            drone.grantsCapabilities = false;
        } else {
            EngineCapabilities caps = FakeDrone::capabilities();
            caps.engineId = engine;
            drone.manifests[1] = QJsonDocument(caps.toJson()).toJson();
        }
        QVERIFY(drone.start());

        const Run run = runCli({"run", "--drone", drone.address(), "--port",
                                "1", "--streams", ostm});
        CLI_COMPARE(run, outcome.constData());
        QVERIFY(run.out.contains("limit of Safety/MaxDuration"));
    }

    void failedSendsAreWarned_data()
    {
        QTest::addColumn<int>("failures"); // of 103 attempts
        QTest::newRow("none") << 0;
        QTest::newRow("some") << 3;
        QTest::newRow("all") << 103;
    }

    // The run ends well all the same: the warning is what tells
    void failedSendsAreWarned()
    {
        QFETCH(int, failures);
        QTemporaryDir dir;
        FakeDrone drone;
        drone.failuresPerStart = failures;
        QVERIFY(drone.start());
        const QString file = dir.filePath("s.json");
        QVERIFY(writeScenario(file,
                              {ethernetPort(drone.address(), "1", 800)}));

        const Run run = runCli({"run", "--scenario", file});
        CLI_COMPARE(run, "0 ok");
        QCOMPARE(run.doc.value("warnings").toString(),
                 failures ? drone.address() + QString(" port 1: %1 of 103 "
                                "frames could not be sent").arg(failures)
                          : QString());
    }

    void rateIsReported_data()
    {
        QTest::addColumn<bool>("streams"); // --streams, not a scenario
        QTest::addColumn<int>("failures"); // of 103 attempts
        QTest::addColumn<double>("duration"); // 0: a 1.3.0 drone
        QTest::newRow("100 packets") << false << 3 << 0.1;
        QTest::newRow("99 packets") << false << 4 << 0.1;
        QTest::newRow("1.3.0 drone") << false << 3 << 0.0;
        QTest::newRow("--streams") << true << 3 << 0.1;
    }

    void rateIsReported()
    {
        QFETCH(bool, streams);
        QFETCH(int, failures);
        QFETCH(double, duration);
        QTemporaryDir dir;
        FakeDrone drone;
        drone.failuresPerStart = failures;
        if (duration > 0) {
            drone.rateStats.set_tx_duration(duration);
            if (!streams) {
                drone.rateStats.set_tx_windows(3);
                drone.rateStats.set_tx_window_pps_min(998);
                drone.rateStats.set_tx_window_pps_max(1002);
            }
        }
        QVERIFY(drone.start());

        QStringList args;
        if (streams) { // port 2 is interleaved
            const QString ostm = dir.filePath("in.ostm");
            QVERIFY(writeStreams(ostm));
            args = {"run", "--drone", drone.address(), "--port", "2",
                    "--streams", ostm};
        } else {
            const QString file = dir.filePath("s.json");
            QVERIFY(writeScenario(file,
                                  {ethernetPort(drone.address(), "1", 800)}));
            args = {"run", "--scenario", file};
        }
        const Run run = runCli(args);
        CLI_COMPARE(run, "0 ok");
        const QJsonObject port = streams
            ? run.doc : run.doc.value("ports").toArray().at(0).toObject();
        QCOMPARE(port.value("role").toString(),
                 streams ? "" : "transmit");
        QCOMPARE(port.value("tx_seconds").toDouble(),
                 duration > 0 ? duration : 0.5);
        QVERIFY(port.contains("rate"));
        if (duration == 0) {
            QVERIFY2(port.value("rate").isNull(), run.dump().constData());
            return;
        }
        const QJsonObject rate = port.value("rate").toObject();
        const int sent = 103 - failures;
        QCOMPARE(rate.value("achieved_pps").toDouble(), sent / duration);
        if (streams) {
            QVERIFY2(rate.value("windows").isNull(), run.dump().constData());
            return;
        }
        QCOMPARE(rate.value("target_pps").toDouble(), 800.0);
        QVERIFY(rate.contains("deviation_percent"));
        if (sent >= 100)
            QCOMPARE(rate.value("deviation_percent").toDouble(), 25.0);
        else
            QVERIFY2(rate.value("deviation_percent").isNull(),
                     run.dump().constData());
        // 100 packets of 64 bytes and 14 of header, without the FCS
        const QJsonObject bps{
            {"l1", 704000}, {"l2", 544000}, {"l3", 400000}};
        QCOMPARE(rate.value("achieved_bps").toObject(), bps);
        const QJsonObject windows{
            {"count", 3}, {"min_pps", 998}, {"max_pps", 1002}};
        QCOMPARE(rate.value("windows").toObject(), windows);
    }

    // It is set up and cleared, never started, and keeps its streams
    void receiveOnlyPortIsRead()
    {
        QTemporaryDir dir;
        const QString file = dir.filePath("s.json");
        FakeDrone drone;
        drone.streamIds = {7};
        QVERIFY(drone.start());
        QVERIFY(writeScenario(file, {
            receivePort(drone.address(), "2"),
            ethernetPort(drone.address(), "1", 800)}));

        const Run run = runCli({"run", "--scenario", file,
                                "--replace-streams"});
        CLI_COMPARE(run, "0 ok");
        QCOMPARE(drone.changes,
                 QStringList({"modifyPort", "deleteStream", "addStream",
                              "modifyStream", "resolveDeviceNeighbors",
                              "build", "clearStreamStats", "startTransmit"}));
        QCOMPARE(drone.tracking, (QMap<quint32, bool>{{2, true}}));
        QVERIFY(drone.modes.isEmpty()); // port 2 keeps its interleaved mode
        QCOMPARE(drone.deletedIds, QList<quint32>({7})); // of port 1 only
        QCOMPARE(drone.clearedPorts, QList<quint32>({2}));
        QCOMPARE(drone.clearedGuids, 0);
        QCOMPARE(drone.startedPorts, QList<int>({1}));
        QCOMPARE(drone.streamStatsReads.value(1), 1);
        QCOMPARE(drone.streamStatsReads.value(2), 2);

        const QJsonArray ports = run.doc.value("ports").toArray();
        QCOMPARE(ports.size(), 2);
        const QJsonObject receiver = ports.at(0).toObject();
        QCOMPARE(receiver.keys(),
                 QStringList({"agent", "port", "role", "rx_bytes", "rx_pkts",
                              "stream_stats"}));
        QCOMPARE(receiver.value("role").toString(), "receive");
        QCOMPARE(receiver.value("rx_pkts").toInt(), 100);
        QCOMPARE(receiver.value("rx_bytes").toInt(), 6400);
        QCOMPARE(receiver.value("stream_stats").toArray().size(), 1);
        QCOMPARE(ports.at(1).toObject().value("role").toString(), "transmit");
    }

    // Somebody else's traffic does not keep it reading
    void receivePortStopsReading()
    {
        QTemporaryDir dir;
        const QString file = dir.filePath("s.json");
        FakeDrone drone;
        drone.rxGrows = true;
        drone.trackingPorts = {2};
        QVERIFY(drone.start());
        QVERIFY(writeScenario(file, {
            ethernetPort(drone.address(), "1", 800),
            receivePort(drone.address(), "2")}));

        CLI_COMPARE(runCli({"run", "--scenario", file}), "0 ok");
        QVERIFY(drone.tracking.isEmpty()); // already on
        QCOMPARE(drone.streamStatsReads.value(2), 10);
    }

    // drone answers that it turned them on even if it could not
    void streamStatsThatDoNotStart()
    {
        QTemporaryDir dir;
        const QString file = dir.filePath("s.json");
        FakeDrone drone;
        drone.trackingFails = true;
        QVERIFY(drone.start());
        QVERIFY(writeScenario(file, {
            ethernetPort(drone.address(), "1", 800),
            receivePort(drone.address(), "2")}));

        const Run run = runCli({"run", "--scenario", file});
        CLI_COMPARE(run, "4 no_stream_stats");
        QCOMPARE(run.doc.value("error").toObject().value("port").toString(),
                 "2");
        QVERIFY(drone.startedPorts.isEmpty());
    }

    void receivePortUntouchedOnError_data()
    {
        QTest::addColumn<bool>("busy");
        QTest::addColumn<QString>("expected");
        QTest::newRow("it is transmitting") << true << "4 port_busy";
        QTest::newRow("a stream does not fit")
            << false << "2 invalid_scenario";
    }

    void receivePortUntouchedOnError()
    {
        QFETCH(bool, busy);
        QFETCH(QString, expected);
        QTemporaryDir dir;
        const QString file = dir.filePath("s.json");
        FakeDrone drone;
        if (busy)
            drone.busyPorts = {2};
        else
            drone.noSpeed = true;
        QVERIFY(drone.start());
        QVERIFY(writeScenario(file, {
            receivePort(drone.address(), "2"),
            busy ? ethernetPort(drone.address(), "1", 800)
                 : scenarioPort(drone.address(), "1",
                                rate(10, "line_percent"))}));

        const Run run = runCli({"run", "--scenario", file});
        CLI_COMPARE(run, expected.toLatin1());
        if (busy)
            QCOMPARE(run.doc.value("error").toObject().value("port")
                         .toString(), "2");
        else
            QCOMPARE(issuesOf(run), QStringList(
                         "out_of_range ports[1].streams[0].rate.value"));
        QVERIFY(drone.changes.isEmpty());
    }

    void runNeedsOneSource()
    {
        QTemporaryDir dir;
        const QString file = dir.filePath("s.json");
        const QString ostm = dir.filePath("in.ostm");
        QVERIFY(writeStreams(ostm));
        QVERIFY(writeScenario(file, {scenarioPort("127.0.0.1:1", "1")}));
        CLI_COMPARE(runCli({"run", "--scenario", file, "--streams", ostm}),
                    "1 usage");
        CLI_COMPARE(runCli({"run"}), "1 usage");
        CLI_COMPARE(runCli({"run", "--scenario", file, "--report", file}),
                    "1 usage");
        CLI_COMPARE(runCli({"validate", file, "--tls", "--pin", kPin}),
                    "1 usage");
        CLI_COMPARE(runCli({"validate", file, "--allow-agent", "lab"}),
                    "1 usage");
        CLI_COMPARE(runCli({"run", "--scenario", file, "--allow-agent",
                            "::1"}),
                    "1 usage");
        CLI_COMPARE(runCli({"run", "--drone", "127.0.0.1:1", "--port", "1",
                            "--streams", ostm, "--allow-agent", "lab"}),
                    "1 usage");
    }

    // A document of somebody else may name any address: without --tls --pin
    // the token leaves this machine only for the agents the user names
    void scenarioTokenNeedsAnAllowedAgent_data()
    {
        QTest::addColumn<QStringList>("args");
        QTest::addColumn<QString>("token");
        QTest::addColumn<QStringList>("refused");
        const QStringList run{"run", "--scenario", "{file}"};
        const QStringList both{"drone.invalid:7878", "127.0.0.1.invalid:1"};

        QTest::newRow("run") << run << kWrongToken << both;
        QTest::newRow("validate")
            << QStringList{"validate", "{file}", "--online"}
            << kWrongToken << both;
        QTest::newRow("token file")
            << (run + QStringList{"--token-file", "{token}"})
            << QString() << both;
        QTest::newRow("other agents allowed")
            << (run + QStringList{"--allow-agent", "DRONE.invalid",
                                  "--allow-agent", "127.0.0.1.invalid:2"})
            << kWrongToken << both.mid(1);
        QTest::newRow("allowed")
            << (run + QStringList{"--allow-agent", "DRONE.invalid",
                                  "--allow-agent", "127.0.0.1.invalid:1"})
            << kWrongToken << QStringList();
        QTest::newRow("pinned certificate")
            << (run + QStringList{"--tls", "--pin", kPin})
            << kWrongToken << QStringList();
        QTest::newRow("no token") << run << QString() << QStringList();
    }

    void scenarioTokenNeedsAnAllowedAgent()
    {
        QFETCH(QStringList, args);
        QFETCH(QString, token);
        QFETCH(QStringList, refused);
        QTemporaryDir dir;
        const QString file = dir.filePath("s.json");
        const QString tokenFile = dir.filePath("wrong.token");
        QVERIFY(writeFile(tokenFile, kWrongToken));
        // The first agent rejects every client: a 2 instead of a 3 means that
        // nothing was connected to, and the other agents are never looked up
        FakeDrone drone;
        drone.token = kToken;
        QVERIFY(drone.start());
        QVERIFY(writeScenario(file, {
            scenarioPort(drone.address(), "1"),
            scenarioPort("localhost:1", "1"), scenarioPort("[::1]:1", "1"),
            scenarioPort("drone.invalid", "1"),
            scenarioPort("127.0.0.1.invalid:1", "1")}));
        for (QString &arg : args) {
            arg.replace("{file}", file);
            arg.replace("{token}", tokenFile);
        }

        const Run run = runCli(args, token);
        const QJsonObject error = run.doc.value("error").toObject();
        QVERIFY(!(run.out + run.err).contains(kWrongToken));
        if (refused.isEmpty()) {
            QVERIFY2(run.exitCode == 3, run.dump().constData());
            QCOMPARE(error.value("agent").toString(), drone.address());
        } else {
            CLI_COMPARE(run, "2 agent_not_allowed");
            QCOMPARE(error.value("agents").toArray(),
                     QJsonArray::fromStringList(refused));
        }
    }

    void scheduleReport()
    {
        QTemporaryDir dir;
        const QString file = dir.filePath("s.json");
        QTcpServer agent;
        QVERIFY(agent.listen(QHostAddress::LocalHost, 0));
        const QString address =
            QStringLiteral("127.0.0.1:%1").arg(agent.serverPort());
        QVERIFY(writeScenario(file, {
            scenarioPort(address, "2"), // sequential: not reported
            interleavedPort(address, "1", {
                scenarioEntry(1, 1000), scenarioEntry(4, 500, "pps", false),
                scenarioEntry(2, 7), scenarioEntry(3, 5)})}));

        const Run run = runCli({"schedule", file});
        CLI_COMPARE(run, "0 ok");
        const QJsonArray ports = run.doc.value("ports").toArray();
        QCOMPARE(ports.size(), 1);
        const QJsonObject port = ports[0].toObject();
        QCOMPARE(port.value("agent").toString(), address);
        QCOMPARE(port.value("port").toString(), QString("1"));
        QCOMPARE(port.value("turn_ns").toInteger(), qint64(200000000));
        QVERIFY(qAbs(port.value("fairness").toDouble() - 0.969697) < 1e-6);
        QVERIFY(port.value("line_load_pct").isNull());
        QCOMPARE(port.value("order_hash").toString(),
                 QString("87b542f55cdb9ea7"));
        QCOMPARE(port.value("starvation"), QJsonValue(false));

        const QJsonArray streams = port.value("streams").toArray();
        QCOMPARE(streams.size(), 3);
        const QJsonObject thousand = streams[0].toObject();
        QCOMPARE(thousand.value("stream_id").toInt(), 1);
        QCOMPARE(thousand.value("packets").toInt(), 200);
        QCOMPARE(thousand.value("target_pps").toDouble(), 1000.0);
        QCOMPARE(thousand.value("scheduled_pps").toDouble(), 1000.0);
        QCOMPARE(thousand.value("deviation_pct").toDouble(-1), 0.0);
        QCOMPARE(thousand.value("max_gap_ns").toInteger(), qint64(1000000));
        QCOMPARE(thousand.value("starved"), QJsonValue(false));
        const QJsonObject seven = streams[1].toObject();
        QCOMPARE(seven.value("stream_id").toInt(), 2);
        QCOMPARE(seven.value("scheduled_pps").toDouble(), 10.0);
        QVERIFY(qAbs(seven.value("deviation_pct").toDouble() - 42.8571)
                < 1e-4);
        QCOMPARE(streams[2].toObject().value("stream_id").toInt(), 3);
        QVERIFY(!agent.hasPendingConnections());

        // A percent of the line needs the speed of the port
        QVERIFY(writeScenario(file, {interleavedPort(
            address, "1", {scenarioEntry(1, 10, "line_percent")})}));
        const Run noSpeed = runCli({"schedule", file});
        CLI_COMPARE(noSpeed, "2 invalid_scenario");
        QCOMPARE(issuesOf(noSpeed), QStringList(
                     "out_of_range ports[0].streams[0].rate.value"));
        QVERIFY(noSpeed.doc.value("issues").toArray()[0].toObject()
                    .value("recommendation").toString().contains("--speed"));

        const Run fast = runCli({"schedule", file, "--speed", "1000"});
        CLI_COMPARE(fast, "0 ok");
        const QJsonObject loaded =
            fast.doc.value("ports").toArray()[0].toObject();
        QVERIFY(qAbs(loaded.value("line_load_pct").toDouble() - 10) < 0.01);
        const QJsonObject stream =
            loaded.value("streams").toArray()[0].toObject();
        QVERIFY(qAbs(stream.value("target_pps").toDouble() - 148809.5) < 0.1);
        QVERIFY(!agent.hasPendingConnections());

        // Frames of 4 bytes are not sent: the stream takes no part, whatever
        // its rate
        QJsonObject empty = scenarioEntry(5, 1000000);
        QJsonObject emptyStream = empty.value("stream").toObject();
        QJsonObject core = emptyStream.value("core").toObject();
        core["frame_len"] = 4;
        emptyStream["core"] = core;
        empty["stream"] = emptyStream;
        QVERIFY(writeScenario(file, {interleavedPort(
            address, "1", {scenarioEntry(1, 1000), empty})}));
        const Run some = runCli({"schedule", file});
        CLI_COMPARE(some, "0 ok");
        const QJsonObject report =
            some.doc.value("ports").toArray()[0].toObject();
        QCOMPARE(report.value("turn_ns").toInteger(), qint64(100000000));
        const QJsonObject unsent =
            report.value("streams").toArray()[1].toObject();
        QCOMPARE(unsent.value("packets").toInt(), 0);
        QCOMPARE(unsent.value("target_pps").toDouble(), 0.0);
    }

    // Nothing new on the command line: a document with TCP connections is one
    // more, and its port has no schedule
    void astfDocumentIsAccepted()
    {
        QTemporaryDir dir;
        const QString file = dir.filePath("s.json");
        QTcpServer agent;
        QVERIFY(agent.listen(QHostAddress::LocalHost, 0));
        const QString address =
            QStringLiteral("127.0.0.1:%1").arg(agent.serverPort());

        QVERIFY(writeScenario(file, {astfPort(address, "1")}));
        const Run valid = runCli({"validate", file});
        CLI_COMPARE(valid, "0 ok");
        QCOMPARE(valid.doc.value("ports").toInt(), 1);
        QCOMPARE(valid.doc.value("streams").toInt(-1), 0);
        CLI_COMPARE(runCli({"schedule", file}), "2 no_interleaved_port");

        QVERIFY(writeScenario(file, {
            astfPort(address, "1"),
            interleavedPort(address, "2", {scenarioEntry(1, 1000)})}));
        const Run mixed = runCli({"schedule", file});
        CLI_COMPARE(mixed, "0 ok");
        const QJsonArray ports = mixed.doc.value("ports").toArray();
        QCOMPARE(ports.size(), 1);
        QCOMPARE(ports[0].toObject().value("port").toString(), QString("2"));
        QVERIFY(!agent.hasPendingConnections());
    }

    void scheduleWithExactRates()
    {
        QTemporaryDir dir;
        const QString file = dir.filePath("s.json");
        const QJsonObject port = interleavedPort("127.0.0.1:1", "1", {
            scenarioEntry(1, 1000), scenarioEntry(2, 7),
            scenarioEntry(3, 5)});
        for (bool exact : {false, true}) {
            QVERIFY(writeScenario(file, {withExactRates(port, exact)}));
            const Run run = runCli({"schedule", file});
            CLI_COMPARE(run, "0 ok");
            const QJsonObject report =
                run.doc.value("ports").toArray()[0].toObject();
            QCOMPARE(report.value("exact_rates"), QJsonValue(exact));
            QCOMPARE(report.value("turn_ns").toInteger(),
                     qint64(exact ? 1000000000 : 200000000));
            QCOMPARE(report.value("streams").toArray()[1].toObject()
                         .value("scheduled_pps").toDouble(),
                     exact ? 7.0 : 10.0);
        }
    }

    void portsShowsExactRates()
    {
        FakeDrone drone;
        drone.manifests[1] = exactManifest();
        drone.manifests[2] = exactManifest();
        drone.exactPorts = {2};
        QVERIFY(drone.start());
        const Run run = runCli({"ports", "--drone", drone.address()});
        CLI_COMPARE(run, "0 ok");
        const QJsonArray ports = run.doc.value("ports").toArray();
        QCOMPARE(ports.at(0).toObject().value("exact_interleaved_rates"),
                 QJsonValue(false));
        QCOMPARE(ports.at(1).toObject().value("exact_interleaved_rates"),
                 QJsonValue(true));

        // Not of a port that does not have it
        drone.manifests.clear();
        const Run old = runCli({"ports", "--drone", drone.address()});
        CLI_COMPARE(old, "0 ok");
        QVERIFY(!old.doc.value("ports").toArray().at(1).toObject()
                     .contains("exact_interleaved_rates"));
    }

    void oldDroneRefusesExactRates()
    {
        QTemporaryDir dir;
        const QString file = dir.filePath("s.json");
        FakeDrone drone;
        QVERIFY(drone.start());
        const QJsonObject port = interleavedPort(drone.address(), "1",
                                                 {scenarioEntry(1, 1000)});
        QVERIFY(writeScenario(file, {withExactRates(port, true)}));

        const Run run = runCli({"run", "--scenario", file});
        CLI_COMPARE(run, "2 invalid_scenario");
        QCOMPARE(issuesOf(run), QStringList(
                     "unsupported_feature ports[0].exact_rates"));
        QVERIFY(drone.changes.isEmpty());

        // Without asking for them it runs, and the field is not sent
        for (const QJsonObject &plain : {port, withExactRates(port, false)}) {
            QVERIFY(writeScenario(file, {plain}));
            const Run some = runCli({"run", "--scenario", file});
            CLI_COMPARE(some, "0 ok");
            QVERIFY(drone.exactRates.isEmpty());
        }
    }

    void exactRatesReachTheDrone()
    {
        QTemporaryDir dir;
        const QString file = dir.filePath("s.json");
        FakeDrone drone;
        drone.manifests[1] = exactManifest();
        QVERIFY(drone.start());
        QVERIFY(writeScenario(file, {withExactRates(
            interleavedPort(drone.address(), "1", {scenarioEntry(1, 1000)}),
            true)}));

        const Run run = runCli({"run", "--scenario", file});
        CLI_COMPARE(run, "0 ok");
        QCOMPARE(drone.changes.first(), "modifyPort");
        QCOMPARE(drone.exactRates, (QMap<quint32, bool>{{1, true}}));
        QCOMPARE(drone.modes.value(1), int(OstProto::kInterleavedTransmit));
    }

    void scenarioWithoutTheKeyTurnsItOff()
    {
        QTemporaryDir dir;
        const QString file = dir.filePath("s.json");
        const QString ostm = dir.filePath("in.ostm");
        QVERIFY(writeStreams(ostm));
        FakeDrone drone;
        drone.manifests[2] = exactManifest();
        drone.exactPorts = {2}; // port 2 is interleaved already
        QVERIFY(drone.start());

        // --streams leaves the port as it is, as it does with its mode
        const Run streams = runCli({"run", "--drone", drone.address(),
                                    "--port", "2", "--streams", ostm});
        CLI_COMPARE(streams, "0 ok");
        QVERIFY(!drone.changes.contains("modifyPort"));

        QVERIFY(writeScenario(file, {interleavedPort(
            drone.address(), "2", {scenarioEntry(1, 1000)})}));
        const Run run = runCli({"run", "--scenario", file});
        CLI_COMPARE(run, "0 ok");
        QCOMPARE(drone.exactRates, (QMap<quint32, bool>{{2, false}}));
    }

    void scheduleRefuses_data()
    {
        QTest::addColumn<QStringList>("args");
        QTest::addColumn<QString>("expected");
        const QStringList run{"schedule", "{interleaved}"};

        QTest::newRow("no interleaved port")
            << QStringList{"schedule", "{sequential}"}
            << "2 no_interleaved_port";
        QTest::newRow("turn too long")
            << QStringList{"schedule", "{long}"} << "2 schedule_too_long";
        const std::pair<const char *, const char *> speeds[] = {
            {"--speed 0", "0"}, {"--speed negative", "-1"},
            {"--speed text", "fast"}, {"--speed infinite", "inf"}};
        for (const auto &[name, value] : speeds)
            QTest::newRow(name)
                << (run + QStringList{"--speed", value}) << "1 usage";
        QTest::newRow("--drone")
            << (run + QStringList{"--drone", "127.0.0.1:1"}) << "1 usage";
        QTest::newRow("--token-file")
            << (run + QStringList{"--token-file", "x"}) << "1 usage";
        QTest::newRow("--tls")
            << (run + QStringList{"--tls", "--pin", kPin}) << "1 usage";
        QTest::newRow("no file") << QStringList{"schedule"} << "1 usage";
    }

    void scheduleRefuses()
    {
        QFETCH(QStringList, args);
        QFETCH(QString, expected);
        QTemporaryDir dir;
        const QString interleaved = dir.filePath("i.json");
        const QString sequential = dir.filePath("q.json");
        const QString tooLong = dir.filePath("l.json");
        QVERIFY(writeScenario(interleaved, {interleavedPort(
            "127.0.0.1:1", "1", {scenarioEntry(1, 1000)})}));
        QVERIFY(writeScenario(sequential,
                              {scenarioPort("127.0.0.1:1", "1")}));
        // 10^8 steps of the fast stream in a gap of the slow one
        QVERIFY(writeScenario(tooLong, {interleavedPort(
            "127.0.0.1:1", "eth9",
            {scenarioEntry(1, 100000000), scenarioEntry(2, 1)})}));
        for (QString &arg : args) {
            arg.replace("{interleaved}", interleaved);
            arg.replace("{sequential}", sequential);
            arg.replace("{long}", tooLong);
        }

        const Run result = runCli(args);
        QCOMPARE(result.summary(), expected);
        QVERIFY(!result.doc.contains("ports"));
        if (result.code() == "schedule_too_long")
            QVERIFY(result.doc.value("error").toObject().value("message")
                        .toString().contains("eth9"));
    }

    // Port leases (ADR-0006): run takes them, renews them and gives them back
    void runTakesAndReleasesTheLease()
    {
        QTemporaryDir dir;
        const QString ostm = dir.filePath("in.ostm");
        const QString report = dir.filePath("report.json");
        QVERIFY(writeStreams(ostm));
        FakeDrone drone;
        QVERIFY(drone.start());

        const Run run = runCli({"run", "--drone", drone.address(), "--port",
                                "2", "--streams", ostm, "--report", report});
        CLI_COMPARE(run, "0 ok");
        QCOMPARE(drone.leaseCalls, QStringList({"acquire", "release"}));
        QCOMPARE(drone.leasedPorts, QList<quint32>({2}));
        QCOMPARE(drone.leaseOwner, "ostinato-cli: in.ostm");
        QCOMPARE(drone.askedTtlMs, 30000u);
        // The id is a secret
        QVERIFY(!(run.out + run.err + readFile(report))
                     .contains(FakeDrone::kFakeLeaseId));

        const QString file = dir.filePath("s.json");
        FakeDrone scenario;
        QVERIFY(scenario.start());
        QVERIFY(writeScenario(file, {
            ethernetPort(scenario.address(), "1", 800),
            ethernetPort(scenario.address(), "2", 800)}));
        CLI_COMPARE(runCli({"run", "--scenario", file}), "0 ok");
        QCOMPARE(scenario.leaseCalls, QStringList({"acquire", "release"}));
        QCOMPARE(scenario.leasedPorts, QList<quint32>({1, 2}));
        QCOMPARE(scenario.leaseOwner, "ostinato-cli: s.json");
    }

    // The drone that ends first keeps its lease until the results are read
    void leaseOutlivesALongRun()
    {
        QTemporaryDir dir;
        const QString file = dir.filePath("s.json");
        FakeDrone quick, slow;
        quick.leaseTtlMs = slow.leaseTtlMs = 1500;
        slow.txPolls = 25;
        QVERIFY(quick.start());
        QVERIFY(slow.start());
        QVERIFY(writeScenario(file, {scenarioPort(quick.address(), "1"),
                                     scenarioPort(slow.address(), "1")}));

        CLI_COMPARE(runCli({"run", "--scenario", file}), "0 ok");
        QVERIFY(quick.leaseCalls.count("renew") >= 3);
        QVERIFY(slow.leaseCalls.count("renew") >= 3);
        QCOMPARE(quick.leaseCalls.last(), "release");
    }

    void leaseOutlivesTheBuildOfAnotherDrone()
    {
        QTemporaryDir dir;
        const QString file = dir.filePath("s.json");
        FakeDrone waiting, building;
        waiting.leaseTtlMs = building.leaseTtlMs = 1500;
        building.buildMs = 3500;
        QVERIFY(waiting.start());
        QVERIFY(building.start());
        QVERIFY(writeScenario(file, {scenarioPort(waiting.address(), "1"),
                                     scenarioPort(building.address(), "1")}));

        CLI_COMPARE(runCli({"run", "--scenario", file}), "0 ok");
        QVERIFY(waiting.leaseCalls.count("renew") >= 3);
        // One waits for its reply, they do not pile up behind the build: 1,
        // and those of the 1.2 s before that getStats (7 more would be there)
        QVERIFY2(building.renewalsAfterBuild >= 0
                     && building.renewalsAfterBuild <= 4,
                 qPrintable(QString::number(building.renewalsAfterBuild)));
    }

    void takeAwayDuringRunExits4_data()
    {
        QTest::addColumn<QString>("at");
        // startTransmit finds it lost: the Ack says so
        QTest::newRow("before the start") << "build";
        QTest::newRow("while sending") << "getStats";
    }

    void takeAwayDuringRunExits4()
    {
        QFETCH(QString, at);
        QTemporaryDir dir;
        const QString ostm = dir.filePath("in.ostm");
        const QString report = dir.filePath("report.json");
        QVERIFY(writeStreams(ostm));
        QVERIFY(writeFile(report, "an older report"));
        FakeDrone drone;
        drone.txPolls = -1;
        drone.takeAwayAt = at;
        drone.takeAwayStops = true;
        QVERIFY(drone.start());

        const Run run = runCli({"run", "--drone", drone.address(), "--port",
                                "1", "--streams", ostm, "--report", report});
        CLI_COMPARE(run, "4 lease_expired");
        QVERIFY(!run.doc.contains("tx_pkts"));
        QCOMPARE(readFile(report), QByteArray("an older report"));
        QVERIFY(!drone.changes.contains("stopTransmit"));
    }

    // The renewal finds it lost while another one sends on the port
    void lostLeaseStopsNothing()
    {
        QTemporaryDir dir;
        const QString file = dir.filePath("s.json");
        FakeDrone lost, other;
        lost.txPolls = other.txPolls = -1;
        lost.leaseTtlMs = 600;
        lost.takeAwayAt = "getStats";
        QVERIFY(lost.start());
        QVERIFY(other.start());
        QVERIFY(writeScenario(file, {scenarioPort(lost.address(), "1"),
                                     scenarioPort(other.address(), "1")}));

        const Run run = runCli({"run", "--scenario", file, "--timeout", "30"});
        CLI_COMPARE(run, "4 lease_expired");
        QCOMPARE(run.doc.value("error").toObject().value("agent").toString(),
                 lost.address());
        QVERIFY(!lost.changes.contains("stopTransmit"));
        QCOMPARE(other.changes.last(), "stopTransmit");
    }

    // Lost between two renewals: asked before the stop of the timeout
    void lostLeaseIsAskedBeforeStopping()
    {
        QTemporaryDir dir;
        const QString ostm = dir.filePath("in.ostm");
        QVERIFY(writeStreams(ostm));
        FakeDrone drone;
        drone.txPolls = -1;
        drone.takeAwayAt = "getStats";
        QVERIFY(drone.start());

        CLI_COMPARE(runCli({"run", "--drone", drone.address(), "--port", "1",
                            "--streams", ostm, "--timeout", "1"}),
                    "4 lease_expired");
        QVERIFY(drone.leaseCalls.contains("renew"));
        QVERIFY(!drone.changes.contains("stopTransmit"));
    }

    void takenAtTheEndIsAFailure_data()
    {
        QTest::addColumn<int>("txPolls");
        QTest::newRow("ended") << 2;
        QTest::newRow("timed out") << -1;
    }

    void takenAtTheEndIsAFailure()
    {
        QFETCH(int, txPolls);
        QTemporaryDir dir;
        const QString ostm = dir.filePath("in.ostm");
        const QString report = dir.filePath("report.json");
        QVERIFY(writeStreams(ostm));
        FakeDrone drone;
        drone.txPolls = txPolls;
        drone.takeAwayAt = "getStreamStats"; // the last reading
        QVERIFY(drone.start());

        const Run run = runCli({"run", "--drone", drone.address(), "--port",
                                "1", "--streams", ostm, "--timeout", "1",
                                "--report", report});
        CLI_COMPARE(run, "4 lease_expired");
        QVERIFY(!run.doc.contains("tx_pkts"));
        QVERIFY(!QFile::exists(report));
    }

    void failedStreamsRunStopsThePort_data()
    {
        QTest::addColumn<bool>("confirmed");
        QTest::newRow("stopped, then released") << true;
        // Not stopped: the lease is left to expire, which stops the port
        QTest::newRow("not confirmed") << false;
    }

    void failedStreamsRunStopsThePort()
    {
        QFETCH(bool, confirmed);
        QTemporaryDir dir;
        const QString ostm = dir.filePath("in.ostm");
        QVERIFY(writeStreams(ostm));
        FakeDrone drone;
        drone.startError = "fake warning";
        drone.refuseRenew = !confirmed;
        QVERIFY(drone.start());

        CLI_COMPARE(runCli({"run", "--drone", drone.address(), "--port", "1",
                            "--streams", ostm}),
                    "4 drone_refused");
        QCOMPARE(drone.changes.contains("stopTransmit"), confirmed);
        QCOMPARE(drone.leaseCalls.contains("release"), confirmed);
        if (confirmed)
            QCOMPARE(drone.changesAtRelease.last(), "stopTransmit");
    }

    // Its expiry is what is left to stop a port that goes on after the stop
    void portStillSendingKeepsTheLease()
    {
        QTemporaryDir dir;
        const QString ostm = dir.filePath("in.ostm");
        QVERIFY(writeStreams(ostm));
        FakeDrone drone;
        drone.txPolls = -1;
        drone.ignoresStop = true;
        QVERIFY(drone.start());

        const Run run = runCli({"run", "--drone", drone.address(), "--port",
                                "1", "--streams", ostm, "--timeout", "1"});
        CLI_COMPARE(run, "5 timeout");
        QVERIFY(run.out.contains("has not stopped it"));
        QVERIFY(drone.changes.contains("stopTransmit"));
        QVERIFY(!drone.leaseCalls.contains("release"));
    }

    void receiveOnlyPortIsNotLeased()
    {
        QTemporaryDir dir;
        const QString file = dir.filePath("s.json");
        FakeDrone drone, receiver;
        QVERIFY(drone.start());
        QVERIFY(receiver.start());
        QVERIFY(writeScenario(file, {
            receivePort(drone.address(), "2"),
            ethernetPort(drone.address(), "1", 800),
            receivePort(receiver.address(), "2")}));

        CLI_COMPARE(runCli({"run", "--scenario", file}), "0 ok");
        QCOMPARE(drone.leasedPorts, QList<quint32>({1}));
        QVERIFY(receiver.leaseCalls.isEmpty());
    }

    void runOnLeasedPortExits4_data()
    {
        QTest::addColumn<bool>("receiveOnly");
        QTest::newRow("a port that sends") << false;
        QTest::newRow("a port that only receives") << true;
    }

    void runOnLeasedPortExits4()
    {
        QFETCH(bool, receiveOnly);
        QTemporaryDir dir;
        const QString file = dir.filePath("s.json");
        FakeDrone drone;
        drone.holders[receiveOnly ? 2 : 1] = "alice";
        drone.busyPorts = {1, 2}; // the lease is what is said first
        QVERIFY(drone.start());
        QJsonArray ports{ethernetPort(drone.address(), "1", 800)};
        if (receiveOnly) {
            drone.busyPorts.clear();
            ports.append(receivePort(drone.address(), "2"));
        }
        QVERIFY(writeScenario(file, ports));

        const Run run = runCli({"run", "--scenario", file});
        CLI_COMPARE(run, "4 port_leased");
        QVERIFY2(run.doc.value("error").toObject().value("message").toString()
                     .contains("\"alice\""),
                 run.dump().constData());
        QVERIFY(drone.changes.isEmpty());
        QVERIFY(drone.leaseCalls.isEmpty());
    }

    void secondDroneLeasedLeavesTheFirstAlone_data()
    {
        QTest::addColumn<bool>("late");
        QTest::newRow("seen at the checks") << false;
        QTest::newRow("refused when asked") << true;
    }

    void secondDroneLeasedLeavesTheFirstAlone()
    {
        QFETCH(bool, late);
        QTemporaryDir dir;
        const QString file = dir.filePath("s.json");
        FakeDrone free, leased;
        if (late)
            leased.lateHolder = "alice";
        else
            leased.holders[1] = "alice";
        QVERIFY(free.start());
        QVERIFY(leased.start());
        QVERIFY(writeScenario(file, {scenarioPort(free.address(), "1"),
                                     scenarioPort(leased.address(), "1")}));

        const Run run = runCli({"run", "--scenario", file});
        CLI_COMPARE(run, "4 port_leased");
        QVERIFY(run.out.contains("alice"));
        QCOMPARE(run.doc.value("error").toObject().value("agent").toString(),
                 leased.address());
        QCOMPARE(free.leaseCalls, late ? QStringList({"acquire", "release"})
                                       : QStringList());
        QVERIFY(free.changes.isEmpty());
        QVERIFY(leased.changes.isEmpty());
    }

    // A drone without the bit gets the calls of before the leases
    void runOnOldDroneAsToday_data()
    {
        QTest::addColumn<QString>("problem");
        QTest::addColumn<QString>("expected");
        QTest::addColumn<QString>("lastCall");
        QTest::newRow("ok") << "" << "0 ok" << "startTransmit";
        QTest::newRow("timeout") << "timeout" << "5 timeout" << "stopTransmit";
        QTest::newRow("refused start")
            << "start" << "4 drone_refused" << "startTransmit";
    }

    void runOnOldDroneAsToday()
    {
        QFETCH(QString, problem);
        QFETCH(QString, expected);
        QFETCH(QString, lastCall);
        QTemporaryDir dir;
        const QString ostm = dir.filePath("in.ostm");
        QVERIFY(writeStreams(ostm));
        FakeDrone drone;
        drone.grantsLeases = false;
        if (problem == "timeout")
            drone.txPolls = -1;
        if (problem == "start")
            drone.startError = "fake warning";
        QVERIFY(drone.start());

        CLI_COMPARE(runCli({"run", "--drone", drone.address(), "--port", "1",
                            "--streams", ostm, "--timeout", "1"}),
                    expected.toLatin1());
        QCOMPARE(drone.changes.mid(0, 5),
                 QStringList({"addStream", "modifyStream",
                              "resolveDeviceNeighbors", "build",
                              "startTransmit"}));
        QCOMPARE(drone.changes.last(), lastCall);
        QVERIFY(drone.leaseCalls.isEmpty());
    }

    void portsShowTheLease()
    {
        FakeDrone drone;
        drone.holders[1] = "alice";
        QVERIFY(drone.start());
        const Run run = runCli({"ports", "--drone", drone.address()});
        CLI_COMPARE(run, "0 ok");
        const QJsonArray ports = run.doc.value("ports").toArray();
        QCOMPARE(ports.at(0).toObject().value("lease").toObject(),
                 (QJsonObject{{"owner", "alice"}, {"ttl_ms", 30000}}));
        QVERIFY(ports.at(1).toObject().contains("lease"));
        QVERIFY(ports.at(1).toObject().value("lease").isNull());

        FakeDrone old;
        old.grantsLeases = false;
        QVERIFY(old.start());
        const Run before = runCli({"ports", "--drone", old.address()});
        CLI_COMPARE(before, "0 ok");
        const QJsonObject first =
            before.doc.value("ports").toArray().at(0).toObject();
        QVERIFY(first.contains("lease") && first.value("lease").isNull());
    }

    // The log of drone, with no drone
    void auditVerify_data()
    {
        QTest::addColumn<QString>("damage");
        QTest::addColumn<QStringList>("args");
        QTest::addColumn<QString>("expected");
        const QStringList verify{"audit", "verify", "{log}"};
        const auto contains = [&verify](const QString &hash) {
            return verify + QStringList{"--contains", hash};
        };

        QTest::newRow("good") << "" << verify << "0 ok";
        QTest::newRow("hash that is there")
            << "" << contains("{hash}") << "0 ok";
        QTest::newRow("hash that is not")
            << "" << contains(QString(64, 'a')) << "2 hash_not_found";
        QTest::newRow("broken") << "break" << verify << "2 audit_broken";
        QTest::newRow("broken, with a hash")
            << "break" << contains("{hash}") << "2 audit_broken";
        QTest::newRow("cut at the end") << "cut" << verify << "0 ok";
        QTest::newRow("no folder")
            << "" << QStringList{"audit", "verify", "{log}/none"}
            << "2 open_failed";
        QTest::newRow("empty folder")
            << "" << QStringList{"audit", "verify", "{empty}"}
            << "2 open_failed";

        QTest::newRow("no verb") << "" << QStringList{"audit"} << "1 usage";
        QTest::newRow("no folder given")
            << "" << QStringList{"audit", "verify"} << "1 usage";
        QTest::newRow("another verb")
            << "" << QStringList{"audit", "show", "{log}"} << "1 usage";
        QTest::newRow("two folders")
            << "" << (verify + QStringList{"{empty}"}) << "1 usage";
        QTest::newRow("short hash") << "" << contains("abcd") << "1 usage";
        QTest::newRow("hash that is not hex")
            << "" << contains(QString(64, 'z')) << "1 usage";
        QTest::newRow("empty hash") << "" << contains("") << "1 usage";
        QTest::newRow("it connects to no drone")
            << "" << (verify + QStringList{"--drone", "127.0.0.1:1"})
            << "1 usage";
    }

    void auditVerify()
    {
        QFETCH(QString, damage);
        QFETCH(QStringList, args);
        QFETCH(QString, expected);
        QTemporaryDir dir;
        QTemporaryDir empty;
        const QString file = dir.filePath("audit-000001.jsonl");
        {
            AuditLog log(1024 * 1024, 0);
            QString error;
            QVERIFY2(log.open(dir.path(), &error), qPrintable(error));
            for (int port = 0; port < 3; port++)
                QVERIFY(log.append("stop", {{"port", port}}));
        }
        QByteArrayList list = readFile(file).split('\n');
        QCOMPARE(list.size(), 4);   // the last one is empty
        const auto hashOf = [&list](int line) {
            return QString::fromLatin1(QCryptographicHash::hash(list.at(line),
                QCryptographicHash::Sha256).toHex());
        };
        const QString second = hashOf(1);
        const QString last = hashOf(2);
        if (damage == "break") {
            list[1].replace("\"port\":1", "\"port\":7");
            QVERIFY(writeFile(file, list.join('\n')));
        } else if (damage == "cut") {
            QVERIFY(writeFile(file, list.join('\n') + "{\"seq\""));
        }
        for (QString &arg : args) {
            arg.replace("{log}", dir.path());
            arg.replace("{empty}", empty.path());
            arg.replace("{hash}", second.toUpper());
        }

        const Run run = runCli(args);
        QVERIFY2(run.summary() == expected, run.dump().constData());
        const QString command =
            args.value(0) == "audit" ? "audit" : QString();
        QCOMPARE(run.doc.value("command").toString(), command);
        const QJsonObject error = run.doc.value("error").toObject();
        if (expected == "0 ok") {
            QCOMPARE(run.doc.value("files"), QJsonValue(1));
            QCOMPARE(run.doc.value("entries"), QJsonValue(3));
            QCOMPARE(run.doc.value("last_hash").toString(), last);
            QCOMPARE(run.doc.contains("warnings"), damage == "cut");
        } else if (run.code() == "audit_broken") {
            QCOMPARE(error.value("file").toString(), "audit-000001.jsonl");
            QCOMPARE(error.value("line"), QJsonValue(3));
            QVERIFY(error.value("message").toString().contains("prev"));
        }
        // nothing is written, the lock neither
        QVERIFY(QDir(empty.path()).isEmpty());
        QCOMPARE(QDir(dir.path()).entryList(QDir::Files),
                 QStringList{"audit-000001.jsonl"});
    }

    void helpAndVersion()
    {
        for (const QString &option : {QStringLiteral("--help"),
                                      QStringLiteral("--version")}) {
            const Run run = runCli({option});
            QCOMPARE(run.exitCode, 0);
            QVERIFY(run.out.contains("ostinato-cli"));
        }
        QVERIFY(runCli({"--help"}).out.contains("ostinato-cli audit verify"));
    }
};

QTEST_GUILESS_MAIN(TestCli)
#include "tst_cli.moc"
