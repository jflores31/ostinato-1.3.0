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

#include "corpusdump.h"
#include "engines/enginescript.h"
#include "engines/moongen.h"
#include "jobstore.h"
#include "settings.h"
#include "hexdump.pb.h"
#include "ip4.pb.h"
#include "mac.pb.h"
#include "payload.pb.h"
#include "protocolmanager.h"
#include "sign.pb.h"
#include "streambase.h"
#include "userscript.pb.h"

#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QProcess>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>

#include <algorithm>
#include <atomic>
#include <memory>

extern ProtocolManager *OstProtocolManager;

namespace {

using Streams = QList<OstProto::Stream>;
using Settings = QMap<QString, QString>;    // of the fake libmoon
using Next = OstProto::StreamControl;

const QStringList kCounters{"opackets", "obytes", "ipackets", "ibytes",
                            "oerrors", "ierrors"};
const int kSequential = OstProto::kSequentialTransmit;
const int kInterleaved = OstProto::kInterleavedTransmit;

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

OstProto::Protocol *addProtocol(OstProto::Stream &stream, int number)
{
    OstProto::Protocol *protocol = stream.add_protocol();
    protocol->mutable_protocol_id()->set_id(quint32(number));
    return protocol;
}

OstProto::Protocol *protocolOf(OstProto::Stream &stream, int number)
{
    for (int i = 0; i < stream.protocol_size(); i++) {
        if (stream.protocol(i).protocol_id().id() == quint32(number))
            return stream.mutable_protocol(i);
    }
    return nullptr;
}

// MAC, Ethernet II, IPv4, UDP and a fixed payload; the IP id tells the
// streams apart
OstProto::Stream frameStream(int ordinal = 0, int frameLen = 64)
{
    OstProto::Stream stream;
    stream.mutable_stream_id()->set_id(quint32(ordinal + 1));
    stream.mutable_core()->set_is_enabled(true);
    stream.mutable_core()->set_ordinal(quint32(ordinal));
    stream.mutable_core()->set_frame_len(quint32(frameLen));
    stream.mutable_control()->set_num_packets(1);
    stream.mutable_control()->set_packets_per_sec(10);
    stream.mutable_control()->set_next(Next::e_nw_goto_next);

    auto *mac = addProtocol(stream, OstProto::Protocol::kMacFieldNumber)
                    ->MutableExtension(OstProto::mac);
    mac->set_dst_mac_mode(OstProto::Mac::e_mm_fixed);
    mac->set_dst_mac(0x001122334455);
    mac->set_src_mac_mode(OstProto::Mac::e_mm_fixed);
    mac->set_src_mac(0x00aabbccddee);
    addProtocol(stream, OstProto::Protocol::kEth2FieldNumber);
    auto *ip = addProtocol(stream, OstProto::Protocol::kIp4FieldNumber)
                   ->MutableExtension(OstProto::ip4);
    ip->set_src_ip(0x0a000001);
    ip->set_dst_ip(0x0a000002);
    ip->set_id(quint32(ordinal));
    addProtocol(stream, OstProto::Protocol::kUdpFieldNumber);
    addProtocol(stream, OstProto::Protocol::kPayloadFieldNumber)
        ->MutableExtension(OstProto::payload)->set_pattern(0x12345678);
    return stream;
}

OstProto::Stream packets(int ordinal, int count, double pps,
                         Next::NextWhat next = Next::e_nw_goto_next)
{
    OstProto::Stream stream = frameStream(ordinal);
    stream.mutable_control()->set_num_packets(quint32(count));
    stream.mutable_control()->set_packets_per_sec(pps);
    stream.mutable_control()->set_next(next);
    return stream;
}

OstProto::Stream bursts(int ordinal, quint32 size, quint32 count, double rate,
                        Next::NextWhat next = Next::e_nw_goto_next)
{
    OstProto::Stream stream = frameStream(ordinal);
    auto *control = stream.mutable_control();
    control->set_unit(Next::e_su_bursts);
    control->set_packets_per_burst(size);
    control->set_num_bursts(count);
    control->set_bursts_per_sec(rate);
    control->set_next(next);
    return stream;
}

std::unique_ptr<StreamBase> makeStream(const OstProto::Stream &proto)
{
    auto stream = std::make_unique<StreamBase>(0);
    stream->protoDataCopyFrom(proto);
    stream->setId(proto.stream_id().id());
    return stream;
}

QByteArray frameOf(const OstProto::Stream &proto)
{
    QByteArray frame(kMaxDronePktSize, 0);
    frame.resize(makeStream(proto)->frameValue(
        reinterpret_cast<uchar*>(frame.data()), int(frame.size()), 0));
    return frame;
}

QByteArray luaTemplate()
{
    return readFile(QStringLiteral(OST_MOONGEN_TEMPLATE));
}

QByteArray scriptOf(const Streams &protos, int mode, QString *problem,
                    QString *code = nullptr, int device = 0)
{
    std::vector<std::unique_ptr<StreamBase>> owned;
    QList<const StreamBase*> streams;
    for (const OstProto::Stream &proto : protos) {
        owned.push_back(makeStream(proto));
        streams.append(owned.back().get());
    }
    QString ignored;
    return moonGenScript(luaTemplate(), device, streams,
                         OstProto::TransmitMode(mode), problem,
                         code ? code : &ignored);
}

// ---- the script on the Lua of tshark (tests/data/moongen/fake) ----

struct Tx { double time; int queue; QByteArray frame; };
struct Line { double time; EngineEvent::Kind kind; QJsonObject json; };

struct LuaRun
{
    QList<Tx> tx;
    QList<Line> lines;  // of stdout
    QString problem;    // what is never right
};

QString tshark()
{
    return findTool("OST_TEST_TSHARK", "tshark", "C:/Program Files/Wireshark");
}

LuaRun runLua(const QByteArray &script, const Settings &settings)
{
    LuaRun run;
    QTemporaryDir dir;
    const QString path = dir.filePath("job.lua");
    const QString log = dir.filePath("log.txt");
    if (script.isEmpty() || !writeFile(path, script)) {
        run.problem = "no script";
        return run;
    }
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("OST_FAKE_SCRIPT", path);
    env.insert("OST_FAKE_LOG", log);
    for (auto it = settings.begin(); it != settings.end(); ++it)
        env.insert("OST_FAKE_" + it.key(), it.value());
    QProcess process;
    process.setProcessEnvironment(env);
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(tshark(), {"-X",
        QStringLiteral("lua_script:" OST_MOONGEN_FAKE), "-G", "ftypes"});
    if (!process.waitForFinished(60000)) {
        run.problem = "tshark did not end";
        return run;
    }

    QByteArray last;
    int finals = 0;
    for (const QByteArray &raw : readFile(log).split('\n')) {
        if (raw.isEmpty())
            continue;
        last = raw;
        const QList<QByteArray> words = raw.split(' ');
        if (words.at(0) == "tx" && words.size() == 4) {
            run.tx.append({words.at(1).toDouble(), words.at(2).toInt(),
                           QByteArray::fromHex(words.at(3))});
            if (finals)
                run.problem = "a frame after the last line";
        } else if (words.at(0) == "out") {
            const QByteArray text =
                raw.mid(words.at(0).size() + words.at(1).size() + 2);
            const auto event = text.startsWith("OSTSTATS ")
                ? parseEngineEvent(text.mid(9), kCounters) : std::nullopt;
            if (!event) {
                run.problem = "a line drone cannot read: " + text;
                continue;
            }
            if (finals)
                run.problem = "a line after the last one: " + text;
            finals += event->kind == EngineEvent::End
                      || event->kind == EngineEvent::Error;
            run.lines.append({words.at(1).toDouble(), event->kind,
                QJsonDocument::fromJson(text.mid(9)).object()});
        }
    }
    if (last != "done")
        run.problem = "the fake did not end: " + last + "\n"
                      + process.readAll().left(2000);
    else if (run.problem.isEmpty() && finals != 1)
        run.problem = QStringLiteral("%1 lines end the script").arg(finals);
    return run;
}

// ---- the backend, with fakeengine as MoonGen (tests/fakeengine.cpp) ----

MoonGenSettings fakeSettings()
{
    MoonGenSettings settings;
    settings.path = QStringLiteral(FAKE_ENGINE);
    settings.templatePath = QStringLiteral(OST_MOONGEN_TEMPLATE);
    settings.silenceTimeoutMs = 20000;
    settings.stopGraceMs = 10000;
    return settings;
}

// An EnginePort and its backend
struct Engine
{
    explicit Engine(const MoonGenSettings &settings, int device = 1)
        : port(0, "moongen:1"), backend(&port, settings, device) {}

    void add(const OstProto::Stream &proto)
    {
        auto *stream = new StreamBase(port.id());
        stream->protoDataCopyFrom(proto);
        stream->setId(proto.stream_id().id());
        port.addStream(stream);
    }
    AbstractPort::PortStats stats()
    {
        AbstractPort::PortStats stats;
        port.stats(&stats);
        return stats;
    }

    EnginePort port;
    MoonGenBackend backend;
};

// scriptSpec() is not public
struct SpecAccess : ScriptBackend { using ScriptBackend::scriptSpec; };

#define NEEDS_TSHARK() \
    do { if (tshark().isEmpty()) QSKIP("no tshark"); } while (false)

} // namespace

Q_DECLARE_METATYPE(OstProto::Stream)

class TestMoonGen : public QObject
{
    Q_OBJECT

    QTemporaryDir dir_;

    // where the fake MoonGen writes the path of its script
    QString seenFile() const { return dir_.filePath("seen.txt"); }
    QString seen() const { return QString::fromUtf8(readFile(seenFile())); }

private slots:
    void initTestCase()
    {
        QLoggingCategory::setFilterRules("*.debug=false");
        OstProtocolManager = new ProtocolManager();
        QVERIFY(dir_.isValid());
        qputenv("FAKE_MOONGEN_SCRIPT_FILE", QFile::encodeName(seenFile()));
    }

    // MoonGen sends by itself: it must not outlive drone
    void diesWithDrone()
    {
        const Engine engine(fakeSettings());
        QVERIFY((engine.backend.*&SpecAccess::scriptSpec)().killWithDrone);
    }

    // a record while MoonGen runs, for the next drone should this one die
    void recordsItsProcess()
    {
        QTemporaryDir dir;
        const QString folder = dir.filePath("jobs");
        const auto records = [&folder] {
            QStringList files;
            QDirIterator it(folder, {"*.json"}, QDir::Files,
                            QDirIterator::Subdirectories);
            while (it.hasNext())
                files.append(it.next());
            return files;
        };
        JobStore store(folder);
        Engine engine(fakeSettings());
        engine.backend.setJobStore(&store);
        engine.add(frameStream());
        qputenv("FAKE_MOONGEN_MODE", "endless");

        QVERIFY(engine.backend.prepare().ok);
        QVERIFY(engine.backend.start().ok);
        QTRY_VERIFY_WITH_TIMEOUT(!engine.backend.isStarting(), 20000);
        QCOMPARE(records().size(), 1);
        const QByteArray data = readFile(records().at(0));
        const QJsonObject json = QJsonDocument::fromJson(data).object();
        QCOMPARE(json.value("port").toString(), "moongen:1");
        QCOMPARE(json.value("program").toString(), QString(FAKE_ENGINE));

        QVERIFY(engine.backend.stop().ok);
        QCOMPARE(records(), QStringList());
    }

    void capabilities()
    {
        const EngineCapabilities caps = moonGenCapabilities();
        QString error;
        const auto read = EngineCapabilities::fromJson(caps.toJson(), &error);
        QVERIFY2(read && *read == caps, qPrintable(error));
        QCOMPARE(caps.engineId, "moongen");
        QVERIFY(caps.tx && caps.statelessStreams && !caps.rx);
        QCOMPARE(caps.rateUnits, (QStringList{"pps", "bursts_per_sec"}));
        QCOMPARE(caps.transmitModes,
                 (QStringList{"sequential", "interleaved"}));
        QCOMPARE(caps.lengthModes, QStringList{"fixed"});
        QVERIFY(caps.fieldModifiers.isEmpty() && caps.features.isEmpty());
        QCOMPARE(caps.signatures, QStringList{"guid"});
        QCOMPARE(caps.minFrameBytes, 64);
        QCOMPARE(caps.maxFrameBytes, 1518);
        QVERIFY(caps.protocols.contains(
            OstProto::Protocol::kUdpFieldNumber));
    }

    void scriptMatchesReference_data()
    {
        QTest::addColumn<Streams>("streams");
        QTest::addColumn<int>("mode");
        QTest::addColumn<int>("device");
        const auto stop = Next::e_nw_stop;
        const auto loop = Next::e_nw_goto_id;

        QTest::newRow("packets")
            << Streams{packets(0, 100, 1000)} << kSequential << 0;
        // by ordinal; without the disabled one and the one with no packets
        OstProto::Stream disabled = packets(1, 5, 5);
        disabled.mutable_core()->set_is_enabled(false);
        QTest::newRow("several") << Streams{packets(3, 7, 2.5, stop),
            packets(0, 100, 1000), disabled, packets(2, 0, 5),
            packets(4, 9, 9)} << kSequential << 3;
        QTest::newRow("bursts and goto first") << Streams{
            packets(0, 10, 100), bursts(1, 10, 5, 0.5, loop),
            packets(2, 5, 5)} << kSequential << 0;
        QTest::newRow("interleaved") << Streams{packets(1, 0, 0, stop),
            packets(0, 10, 500)} << kInterleaved << 1;
        QTest::newRow("top speed") << Streams{packets(0, 1000000, 0),
            bursts(1, 64, 100, 0)} << kSequential << 255;
    }

    void scriptMatchesReference()
    {
        QFETCH(Streams, streams);
        QFETCH(int, mode);
        QFETCH(int, device);

        QString problem;
        const QByteArray script =
            scriptOf(streams, mode, &problem, nullptr, device);
        QVERIFY2(problem.isEmpty(), qPrintable(problem));
        QVERIFY(!script.isEmpty());

        QString name = QString::fromLatin1(QTest::currentDataTag());
        name.replace(' ', '_');
        const QString path =
            QStringLiteral(OST_MOONGEN_SCRIPTS) + '/' + name + ".lua";
        if (qEnvironmentVariableIntValue("OST_MOONGEN_WRITE_REFERENCES"))
            QVERIFY(writeFile(path, script));
        QCOMPARE(script, readFile(path));
    }

    void scriptHasOnlyTemplateAndNumbers()
    {
        const QByteArray evil = "\"]] os.exit() --";
        OstProto::Stream stream = frameStream();
        stream.mutable_core()->set_name(evil.toStdString());
        stream.mutable_protocol()->DeleteSubrange(2, 3);
        addProtocol(stream, OstProto::Protocol::kHexDumpFieldNumber)
            ->MutableExtension(OstProto::hexDump)
            ->set_content(evil.toStdString());

        QString problem;
        const QByteArray script =
            scriptOf({stream}, kSequential, &problem, nullptr, 7);
        QVERIFY2(problem.isEmpty(), qPrintable(problem));
        QVERIFY(script.contains(evil.toHex()));
        QVERIFY(!script.contains("os.exit"));

        const QString row = R"(\t\{ burst = [0-9]+, rate = [0-9.e+-]+, )"
                            R"(bursts = [0-9]+, frame = "[0-9a-f]+" \},)";
        const QList<std::pair<QByteArray, QString>> marks{
            {"@DEVICE@", "[0-9]+"}, {"@INTERLEAVED@", "true|false"},
            {"@LOOP@", "true|false"},
            {"@STREAMS@", row + "(?:\\n" + row + ")*"}};
        const QString source = QString::fromLatin1(luaTemplate());
        QString pattern;
        qsizetype from = 0;
        for (const auto &[mark, value] : marks) {
            const QString name = QString::fromLatin1(mark);
            QCOMPARE(source.count(name), 1);
            const qsizetype at = source.indexOf(name);
            QVERIFY2(at >= from, "the marks are in this order");
            pattern += QRegularExpression::escape(
                           source.mid(from, at - from))
                       + "(?:" + value + ")";
            from = at + name.size();
        }
        pattern += QRegularExpression::escape(source.mid(from));
        const QRegularExpression whole(
            QRegularExpression::anchoredPattern(pattern));
        QVERIFY2(whole.isValid(), qPrintable(whole.errorString()));
        QVERIFY2(whole.match(QString::fromLatin1(script)).hasMatch(),
                 script.constData());
    }

    void noEnabledStreamNoScript()
    {
        OstProto::Stream stream = frameStream();
        stream.mutable_core()->set_is_enabled(false);
        QString problem;
        QVERIFY(scriptOf({stream}, kSequential, &problem).isEmpty());
        QVERIFY2(problem.isEmpty(), qPrintable(problem));
    }

    void rejects_data()
    {
        QTest::addColumn<Streams>("streams");
        QTest::addColumn<int>("mode");
        QTest::addColumn<QString>("code");      // empty: accepted
        QTest::addColumn<QString>("reason");    // part of it

        using F = OstProto::VariableField;
        using Core = OstProto::StreamCore;
        const int payload = OstProto::Protocol::kPayloadFieldNumber;
        const int ip4 = OstProto::Protocol::kIp4FieldNumber;
        const int mac = OstProto::Protocol::kMacFieldNumber;
        const QString feature = "unsupported_feature";
        const QString range = "out_of_range";
        const QString same = "stream 1: MoonGen sends the same frame";
        const auto ok = [](const char *name, const OstProto::Stream &stream) {
            QTest::newRow(name) << Streams{stream} << kSequential
                                << QString() << QString();
        };
        const auto no = [](const char *name, const OstProto::Stream &stream,
                           const QString &code, const QString &reason) {
            QTest::newRow(name) << Streams{stream} << kSequential << code
                                << reason;
        };

        ok("64 bytes", frameStream(0, 64));
        no("63 bytes", frameStream(0, 63), range, "63 bytes");
        ok("1518 bytes", frameStream(0, 1518));
        no("1519 bytes", frameStream(0, 1519), range, "1519 bytes");

        OstProto::Stream s = frameStream();
        s.mutable_core()->set_len_mode(Core::e_fl_inc);
        no("variable length", s, feature, "length mode increment");
        s = frameStream();
        s.mutable_core()->set_random_seed(1);
        no("seed", s, feature, "random seed");
        s = frameStream();
        auto *sign = addProtocol(s, OstProto::Protocol::kSignFieldNumber)
                         ->MutableExtension(OstProto::sign);
        ok("signature", s);
        sign = protocolOf(s, OstProto::Protocol::kSignFieldNumber)
                   ->MutableExtension(OstProto::sign);
        sign->set_sequence_numbers(true);
        no("sequence numbers", s, feature, "sequence numbers");
        s = frameStream();
        auto *field = protocolOf(s, payload)->add_variable_field();
        field->set_type(F::kCounter8);
        field->set_mode(F::kIncrement);
        field->set_count(4);
        no("field modifier", s, feature, "field modifier increment");

        s = frameStream();
        auto *macData = protocolOf(s, mac)->MutableExtension(OstProto::mac);
        macData->set_dst_mac_mode(OstProto::Mac::e_mm_inc);
        macData->set_dst_mac_count(1);
        ok("MAC of one value", s);
        protocolOf(s, mac)->MutableExtension(OstProto::mac)
            ->set_dst_mac_count(2);
        no("MAC that changes", s, feature, same);
        s = frameStream();
        auto *ipData = protocolOf(s, ip4)->MutableExtension(OstProto::ip4);
        ipData->set_src_ip_mode(OstProto::Ip4::e_im_inc_host);
        ipData->set_src_ip_count(1);
        ok("IP of one value", s);
        protocolOf(s, ip4)->MutableExtension(OstProto::ip4)
            ->set_src_ip_count(2);
        no("IP that changes", s, feature, same);
        s = frameStream();
        protocolOf(s, payload)->MutableExtension(OstProto::payload)
            ->set_pattern_mode(OstProto::Payload::e_dp_random);
        ok("random payload, one packet", s);
        s.mutable_control()->set_num_packets(2);
        no("random payload, two packets", s, feature, same);

        const auto scripted = [](int count) {
            OstProto::Stream stream = frameStream();
            stream.mutable_protocol()->DeleteSubrange(2, 3);
            addProtocol(stream, OstProto::Protocol::kUserScriptFieldNumber)
                ->MutableExtension(OstProto::userScript)->set_program(
                    "protocol.protocolFrameVariableCount = "
                    + std::to_string(count) + ";\n"
                    "protocol.protocolFrameSize = function() { return 4; }\n"
                    "protocol.protocolFrameValue = function(i) "
                    "{ return [i % 4, 0, 0, 0]; }\n");
            return stream;
        };
        ok("script of one value", scripted(1));
        no("script that varies", scripted(4), feature, same);

        QTest::newRow("1000 streams") << Streams(1000, frameStream())
            << kSequential << QString() << QString();
        QTest::newRow("1001 streams") << Streams(1001, frameStream())
            << kSequential << range << "1000 streams";
        QTest::newRow("64 interleaved") << Streams(64, frameStream())
            << kInterleaved << QString() << QString();
        QTest::newRow("65 interleaved") << Streams(65, frameStream())
            << kInterleaved << range << "64 streams";
        QTest::newRow("65 sequential") << Streams(65, frameStream())
            << kSequential << QString() << QString();

        ok("2^53 packets", bursts(0, 1u << 23, 1u << 30, 1));
        no("over 2^53 packets", bursts(0, 1u << 23, (1u << 30) + 1, 1),
           range, "stream 1: more than 2^53 packets");

        QTest::newRow("bursts, interleaved")
            << Streams{bursts(0, 2, 2, 1)} << kInterleaved << feature
            << "stream 1: MoonGen cannot send bursts in interleaved mode";
    }

    // validateStreams() first, then the script: as ScriptBackend does
    void rejects()
    {
        QFETCH(Streams, streams);
        QFETCH(int, mode);
        QFETCH(QString, code);
        QFETCH(QString, reason);

        OstProto::StreamConfigList config;
        for (const OstProto::Stream &stream : std::as_const(streams))
            *config.add_stream() = stream;
        const QList<ValidationIssue> issues =
            validateStreams(moonGenCapabilities(), config);
        QString problem, problemCode;
        QByteArray script;
        if (!issues.isEmpty()) {
            problem = issues.first().reason;
            problemCode = issues.first().code;
        } else {
            script = scriptOf(streams, mode, &problem, &problemCode);
        }

        QCOMPARE(problemCode, code);
        QVERIFY2(problem.contains(reason), qPrintable(problem));
        QCOMPARE(problem.isEmpty(), code.isEmpty());
        QCOMPARE(script.isEmpty(), !code.isEmpty());
    }

    void parseStats_data()
    {
        QTest::addColumn<QByteArray>("output");
        QTest::addColumn<bool>("good");
        QTest::addColumn<quint64>("opackets");
        QTest::addColumn<QString>("failure");   // part of it

        const QByteArray counters =
            R"("opackets": 7, "obytes": 2, "ipackets": 0, "ibytes": 0, )"
            R"("oerrors": 0, "ierrors": 0, "seconds": 1.5})";
        const QByteArray stats =
            "OSTSTATS {\"event\": \"stats\", " + counters + "\n";
        const QByteArray end =
            "OSTSTATS {\"event\": \"end\", " + counters + "\n";
        const auto with = [&](const char *what, const char *by) {
            return QByteArray(end).replace(what, by);
        };
        const QString unreadable = "cannot be read";

        QTest::newRow("stats and end")
            << QByteArray("OSTSTATS {\"event\": \"running\"}\n" + stats + end)
            << true << quint64(7) << QString();
        // what libmoon and DPDK write is not for drone
        QTest::newRow("other lines")
            << QByteArray("[INFO] Initializing DPDK\n{broken\n"
                          "{\"event\": \"error\", \"message\": \"no\"}\n"
                          + end + "Phy device link is down\n")
            << true << quint64(7) << QString();
        QTest::newRow("end without the prefix")
            << end.mid(9) << false << quint64(0)
            << "the script ended with code 0";
        QTest::newRow("broken JSON")
            << QByteArray(end.left(40) + "\n") << false << quint64(0)
            << unreadable;
        QTest::newRow("negative")
            << with("\": 7,", "\": -7,") << false << quint64(0) << unreadable;
        QTest::newRow("2^53")
            << with("\": 7,", "\": 9007199254740992,") << true
            << (quint64(1) << 53) << QString();
        QTest::newRow("over 2^53")
            << with("\": 7,", "\": 9007199254740994,") << false << quint64(0)
            << unreadable;
        QTest::newRow("error")
            << QByteArray(stats + "OSTSTATS {\"event\": \"error\", "
                          "\"message\": \"no link\"}\n")
            << false << quint64(7) << "MoonGen: no link";
    }

    // cmake writes the job file, which is what a script would say
    void parseStats()
    {
        QFETCH(QByteArray, output);
        QFETCH(bool, good);
        QFETCH(quint64, opackets);
        QFETCH(QString, failure);

        const EngineScriptSpec spec{"MoonGen", QStringLiteral(OST_CMAKE),
            "Engines/MoonGen/Path", {"-E", "cat"}, "", "job.lua",
            "OSTSTATS ", "", 20000, 10000};
        EngineScript script(spec, kCounters);
        QCOMPARE(script.start(output), QString());
        script.waitForEnd();
        QCOMPARE(script.state(),
                 good ? JobState::Completed : JobState::Failed);
        QCOMPARE(script.counters().at(0), opackets);
        QVERIFY2(script.failure().contains(failure),
                 qPrintable(script.failure()));
        QCOMPARE(script.failure().isEmpty(), good);
    }

    void luaSends_data()
    {
        QTest::addColumn<Streams>("streams");
        QTest::addColumn<int>("mode");
        QTest::addColumn<Settings>("settings");
        QTest::addColumn<QList<int>>("who");        // stream of each frame
        QTest::addColumn<QList<double>>("when");    // seconds after the first
        QTest::addColumn<double>("tolerance");
        const auto loop = Next::e_nw_goto_id;

        // 'count' frames of 'stream' at 'time', behind those there are
        struct Expected {
            QList<int> who;
            QList<double> when;
            Expected &add(int stream, double time, int count = 1)
            {
                who += QList<int>(count, stream);
                when += QList<double>(count, time);
                return *this;
            }
        };
        const auto row = [](const char *name, const Streams &streams,
                            const Expected &expected,
                            const Settings &settings = {},
                            int mode = kSequential, double tolerance = 0.01) {
            QTest::newRow(name) << streams << mode << settings << expected.who
                                << expected.when << tolerance;
        };
        const auto closeAt = [](const char *time) {
            return Settings{{"STDIN_CLOSE", time}};
        };

        row("packets", {packets(0, 5, 10)}, Expected().add(0, 0).add(0, .1)
            .add(0, .2).add(0, .3).add(0, .4));
        row("bursts", {bursts(0, 3, 3, 5)},
            Expected().add(0, 0, 3).add(0, .2, 3).add(0, .4, 3));
        row("a burst over 63", {bursts(0, 100, 2, 4)},
            Expected().add(0, 0, 100).add(0, .25, 100));
        row("several streams", {packets(1, 2, 50), packets(0, 3, 100)},
            Expected().add(1, 0).add(1, .01).add(1, .02).add(0, .03)
                .add(0, .05));
        // not at top speed: the rounds keep the distance of the rate
        row("goto first with one packet", {packets(0, 1, 4, loop)},
            Expected().add(0, 0).add(0, .25).add(0, .5), closeAt("0.6"));
        row("goto first from bursts to packets",
            {bursts(0, 2, 2, 4), packets(1, 1, 4, loop)},
            Expected().add(0, 0, 2).add(0, .25, 2).add(1, .5),
            closeAt("0.6"));
        row("goto first with a top speed stream",
            {packets(0, 1, 4), packets(1, 1, 0, loop)},
            Expected().add(0, 0).add(1, .25).add(0, .25).add(1, .5)
                .add(0, .5), closeAt("0.6"));
        row("top speed", {packets(0, 200, 0), packets(1, 3, 10)},
            Expected().add(0, 0, 200).add(1, .01).add(1, .11).add(1, .21),
            {}, kSequential, 0.02);
        row("interleaved", {packets(0, 1, 4), packets(1, 1, 2)},
            Expected().add(0, 0).add(0, .25).add(0, .5).add(1, 0).add(1, .5),
            closeAt("0.6"), kInterleaved);
        // -1 of poll() says nothing about stdin
        row("a poll cut by a signal", {packets(0, 3, 10)},
            Expected().add(0, 0).add(0, .1).add(0, .2), {{"EINTR", "1"}});
        // nothing lost, nothing twice, in order
        row("a card that takes part",
            {bursts(0, 100, 2, 4), packets(1, 3, 100)},
            Expected().add(0, 0, 100).add(0, .25, 100).add(1, .5)
                .add(1, .51).add(1, .52), {{"ACCEPT", "7"}},
            kSequential, 0.02);
        // behind its rate it catches up, but never past its bursts
        row("a card slower than the rate",
            {bursts(0, 100, 2, 100), packets(1, 2, 10)},
            Expected().add(0, 0, 200).add(1, .07).add(1, .17),
            {{"ACCEPT", "3"}}, kSequential, 0.1);
    }

    void luaSends()
    {
        NEEDS_TSHARK();
        QFETCH(Streams, streams);
        QFETCH(int, mode);
        QFETCH(Settings, settings);
        QFETCH(QList<int>, who);
        QFETCH(QList<double>, when);
        QFETCH(double, tolerance);

        QString problem;
        LuaRun run = runLua(scriptOf(streams, mode, &problem), settings);
        QVERIFY2(run.problem.isEmpty(), qPrintable(run.problem));
        QVERIFY(run.lines.first().kind == EngineEvent::Running);
        QVERIFY(run.lines.last().kind == EngineEvent::End);
        QCOMPARE(run.lines.last().json.value("stopped").toBool(),
                 settings.contains("STDIN_CLOSE"));
        QCOMPARE(run.lines.last().json.value("opackets").toInteger(),
                 run.tx.size());
        QCOMPARE(run.tx.size(), who.size());

        QList<QByteArray> frames;
        for (const OstProto::Stream &stream : std::as_const(streams))
            frames.append(frameOf(stream));
        const double first = run.tx.first().time;
        // a queue for each stream, in the order of the streams
        if (mode == kInterleaved) {
            std::stable_sort(run.tx.begin(), run.tx.end(),
                [](const Tx &a, const Tx &b) { return a.queue < b.queue; });
        }
        for (int i = 0; i < who.size(); i++) {
            const Tx &tx = run.tx.at(i);
            QCOMPARE(tx.queue, mode == kInterleaved ? who.at(i) : 0);
            QCOMPARE(tx.frame, frames.at(who.at(i)));
            QVERIFY2(qAbs(tx.time - first - when.at(i)) <= tolerance,
                     qPrintable(QStringLiteral("frame %1 at %2 s, not %3")
                         .arg(i).arg(tx.time - first).arg(when.at(i))));
        }
    }

    void luaStops_data()
    {
        QTest::addColumn<Streams>("streams");
        QTest::addColumn<int>("mode");
        QTest::addColumn<double>("close");      // of stdin
        QTest::addColumn<Settings>("settings");
        QTest::addColumn<int>("frames");        // -1: some
        const auto loop = Next::e_nw_goto_id;
        const auto row = [](const char *name, const Streams &streams,
                            double close, int frames, int mode = kSequential,
                            const Settings &settings = {}) {
            QTest::newRow(name) << streams << mode << close << settings
                                << frames;
        };

        row("before the start", {packets(0, 100, 4)}, 0, 0);
        row("sequential", {packets(0, 100, 4)}, .6, 3);
        row("interleaved", {packets(0, 1, 4), packets(1, 1, 2)}, .6, 5,
            kInterleaved);
        row("interleaved at top speed",
            {packets(0, 1, 0), packets(1, 1, 0)}, .05, -1, kInterleaved);
        row("top speed in a loop", {packets(0, 1, 0, loop)}, .05, -1);
        row("waiting for its turn",
            {packets(0, 1, .01), packets(1, 5, 10)}, .3, 1);
        row("waiting for its turn at top speed",
            {packets(0, 1, .01), packets(1, 5, 0)}, .3, 1);
        row("a card that takes nothing", {packets(0, 100, 10)}, .3, 0,
            kSequential, {{"ACCEPT", "0"}});
    }

    void luaStops()
    {
        NEEDS_TSHARK();
        QFETCH(Streams, streams);
        QFETCH(int, mode);
        QFETCH(double, close);
        QFETCH(Settings, settings);
        QFETCH(int, frames);

        settings.insert("STDIN_CLOSE", QString::number(close));
        QString problem;
        const LuaRun run =
            runLua(scriptOf(streams, mode, &problem), settings);
        QVERIFY2(run.problem.isEmpty(), qPrintable(run.problem));
        if (frames < 0)
            QVERIFY(!run.tx.isEmpty());
        else
            QCOMPARE(run.tx.size(), frames);
        const Line &last = run.lines.last();
        QVERIFY2(last.time <= close + 0.25, qPrintable(QString::number(
            last.time)));
        if (close == 0) {
            QCOMPARE(run.lines.size(), 1);
            QCOMPARE(last.kind, EngineEvent::Error);
            QCOMPARE(last.json.value("message").toString(),
                     "stdin was closed before the start");
            return;
        }
        QCOMPARE(last.kind, EngineEvent::End);
        QVERIFY(last.json.value("stopped").toBool());
        QCOMPARE(last.json.value("opackets").toInteger(), run.tx.size());
    }

    void luaFails_data()
    {
        QTest::addColumn<Settings>("settings");
        QTest::addColumn<int>("device");
        QTest::addColumn<QString>("reason");    // part of the message
        QTest::addColumn<bool>("running");      // it got to say so

        QTest::newRow("no link")
            << Settings{{"LINK", "0"}} << 0 << "no link on port 0" << false;
        QTest::newRow("no such port")
            << Settings{{"PORTS", "1"}} << 3
            << "[FATAL] there are only 1 ports" << false;
        // quotes, a backslash, a new line, colours, bytes over 0x7f
        QTest::newRow("a worker that fails")
            << Settings{{"FAIL", "1"}} << 0
            << "a \"quoted\" \\ word\n?? in red xxxx" << true;
        QTest::newRow("a worker that dies")
            << Settings{{"DIE", "1"}} << 0
            << "a worker ended without saying why" << true;
        QTest::newRow("no free core")
            << Settings{{"CORES", "1"}} << 0 << "Not enough cores" << false;
    }

    // two workers, of which the first would go on for ever
    void luaFails()
    {
        NEEDS_TSHARK();
        QFETCH(Settings, settings);
        QFETCH(int, device);
        QFETCH(QString, reason);
        QFETCH(bool, running);

        QString problem;
        const QByteArray script = scriptOf(
            {packets(0, 1, 10), packets(1, 1, 10)}, kInterleaved, &problem,
            nullptr, device);
        const LuaRun run = runLua(script, settings);
        QVERIFY2(run.problem.isEmpty(), qPrintable(run.problem));
        QCOMPARE(run.lines.size(), running ? 2 : 1);
        const Line &last = run.lines.last();
        QCOMPARE(last.kind, EngineEvent::Error);
        QVERIFY2(last.time < 0.5, "noticed at once");

        const QString message = last.json.value("message").toString();
        QVERIFY2(message.contains(reason), qPrintable(message));
        QVERIFY2(message.size() <= 500, qPrintable(message));
        for (const QChar c : message)
            QVERIFY2(c != QChar(0x1b) && c.unicode() < 128,
                     qPrintable(message));
    }

    void luaCounts()
    {
        NEEDS_TSHARK();
        Settings settings{{"PACKETS", "1000"}, {"BYTES", "70000"},
                          {"ERRORS", "3"}, {"NEW_ERRORS", "2"},
                          {"COUNT_DELAY", "0.3"}};
        QString problem;
        const QByteArray script =
            scriptOf({packets(0, 25, 10)}, kSequential, &problem);
        LuaRun run = runLua(script, settings);
        QVERIFY2(run.problem.isEmpty(), qPrintable(run.problem));
        QCOMPARE(run.tx.size(), 25);

        qint64 before = 0;
        int stats = 0;
        for (const Line &line : std::as_const(run.lines)) {
            if (line.kind == EngineEvent::Running)
                continue;
            stats += line.kind == EngineEvent::Stats;
            const qint64 count = line.json.value("opackets").toInteger();
            QVERIFY(count >= before && count <= 25);
            QCOMPARE(line.json.value("obytes").toInteger(), count * 60);
            before = count;
        }
        QCOMPARE(stats, 2);     // at 1 and 2 s of 2.4
        QJsonObject end = run.lines.last().json;
        QCOMPARE(end.value("opackets").toInteger(), 25);
        QCOMPARE(end.value("oerrors").toInteger(), 2);
        QCOMPARE(end.value("ipackets").toInteger(), 0);
        QCOMPARE(end.value("ibytes").toInteger(), 0);
        QCOMPARE(end.value("ierrors").toInteger(), 0);
        QCOMPARE(end.value("stopped"), QJsonValue(false));
        // of the last worker: without the wait for the card
        const double seconds = end.value("seconds").toDouble();
        QVERIFY2(seconds > 2.39 && seconds < 2.43,
                 qPrintable(QString::number(seconds)));

        // a card that counts later than drone can wait
        settings["COUNT_DELAY"] = "5";
        run = runLua(script, settings);
        QVERIFY2(run.problem.isEmpty(), qPrintable(run.problem));
        end = run.lines.last().json;
        QCOMPARE(end.value("opackets").toInteger(), 0);
        QCOMPARE(end.value("seconds").toDouble(), seconds);
        // and it was waited for, 1 s and no more
        const double waited = run.lines.last().time - seconds;
        QVERIFY2(waited > 0.99 && waited < 1.05,
                 qPrintable(QString::number(waited)));
    }

    void copiedTemplate()
    {
        QVERIFY(!luaTemplate().isEmpty());
        QCOMPARE(readFile(QStringLiteral(OST_MOONGEN_COPY)), luaTemplate());
    }

    void templateUnreadable_data()
    {
        QTest::addColumn<QString>("name");
        QTest::newRow("missing") << "no-such-template";
        QTest::newRow("empty") << "empty-template";
    }

    void templateUnreadable()
    {
        QFETCH(QString, name);
        QVERIFY(writeFile(dir_.filePath("empty-template"), {}));
        MoonGenSettings settings = fakeSettings();
        settings.templatePath = dir_.filePath(name);
        Engine engine(settings);
        engine.add(packets(0, 1, 10));
        const QString why =
            "MoonGen: the script template of drone cannot be read";
        const QList<ValidationIssue> issues = engine.backend.validate();
        QCOMPARE(issues.size(), 1);
        QCOMPARE(issues.first().code, "engine_failed");
        QCOMPARE(issues.first().reason, why);
        const BackendResult result = engine.backend.prepare();
        QVERIFY(!result.ok);
        QCOMPARE(result.error, why);
    }

    // drone does not see the frames of MoonGen: with a list of targets, nothing
    void engineWithTargetsRefused()
    {
        QFile::remove(seenFile());
        Engine engine(fakeSettings());
        engine.add(frameStream());
        SafetyPolicy policy;
        policy.targets.append(QHostAddress::parseSubnet("10.0.0.0/8"));
        engine.port.setSafetyPolicy(policy);

        const BackendResult result = engine.backend.prepare();

        QVERIFY(!result.ok);
        QCOMPARE(result.error,
                 "drone cannot see the frames of this engine, and "
                 "Safety/AllowedTargets in drone.ini sets a limit");
        QVERIFY(!engine.backend.start().ok);
        QVERIFY(!engine.backend.isStarting());
        QVERIFY(!QFile::exists(seenFile()));
    }

    void engineOverTheRateRefused()
    {
        QFile::remove(seenFile());
        Engine engine(fakeSettings());
        engine.add(bursts(0, 10, 5, 100));  // 1000 packets/s of 64 bytes
        SafetyPolicy policy;
        policy.maxBitsPerSec = 100'000;
        engine.port.setSafetyPolicy(policy);

        const BackendResult result = engine.backend.prepare();

        QVERIFY(!result.ok);
        QCOMPARE(result.error,
                 "stream 1 would send 0.672 Mbit/s, over the 0.1 Mbit/s of "
                 "Safety/MaxRate in drone.ini");
        QVERIFY(!engine.backend.start().ok);
        QVERIFY(!engine.backend.isStarting());
        QVERIFY(!QFile::exists(seenFile()));
    }

    // The mean rate is under the limit; what leaves at once is not
    void engineLongBurstRefused_data()
    {
        QTest::addColumn<bool>("interleaved");
        QTest::addColumn<int>("size");  // packets per burst, or streams
        QTest::addColumn<double>("pps");    // Safety/MaxPacketRate
        QTest::addColumn<QString>("problem");   // empty: prepared

        const QString over(" would send too much together: %1 packets, over "
                           "the %2 packets that Safety/MaxPacketRate in "
                           "drone.ini lets out in a second");
        QTest::newRow("a long burst") << false << 600 << 500.
            << "stream 1" + over.arg("600", "500");
        QTest::newRow("a burst of one second") << false << 500 << 500.
            << QString();
        QTest::newRow("a frame of each stream at once") << true << 3 << 2.
            << "the schedule of the port" + over.arg("3", "2");
        QTest::newRow("two frames at once") << true << 2 << 2. << QString();
    }

    void engineLongBurstRefused()
    {
        QFETCH(bool, interleaved);
        QFETCH(int, size);
        QFETCH(double, pps);
        QFETCH(QString, problem);

        Engine engine(fakeSettings());
        if (interleaved) {
            for (int i = 0; i < size; i++) {
                OstProto::Stream stream = frameStream(i);
                stream.mutable_control()->set_packets_per_sec(0.1);
                engine.add(stream);
            }
            OstProto::Port port;
            port.set_transmit_mode(OstProto::kInterleavedTransmit);
            engine.port.modify(port);
        } else {
            engine.add(bursts(0, quint32(size), 1, 0.1));
        }
        SafetyPolicy policy;
        policy.maxPacketsPerSec = pps;
        engine.port.setSafetyPolicy(policy);

        const BackendResult result = engine.backend.prepare();

        QCOMPARE(result.error, problem);
        QCOMPARE(result.ok, problem.isEmpty());
    }

    void nothingToSend()
    {
        QFile::remove(seenFile());
        Engine engine(fakeSettings());
        OstProto::Stream disabled = frameStream();
        disabled.mutable_core()->set_is_enabled(false);
        engine.add(disabled);
        QVERIFY(engine.backend.prepare().ok);
        QVERIFY(engine.backend.start().ok);
        QVERIFY(!engine.backend.isStarting());
        QCOMPARE(engine.backend.state(), JobState::Completed);
        QVERIFY(engine.backend.stop().ok);
        QVERIFY(!QFile::exists(seenFile()));    // no process
    }

    void runs()
    {
        qputenv("FAKE_MOONGEN_MODE", "ok");
        Engine engine(fakeSettings());
        engine.add(packets(0, 100, 1000));

        for (quint64 run = 1; run <= 2; run++) {
            QVERIFY(engine.backend.prepare().ok);
            QVERIFY(!engine.port.isDirty());
            QVERIFY(engine.backend.start().ok);
            QVERIFY(engine.backend.isStarting());
            QVERIFY(engine.port.isTransmitOn());
            QCOMPARE(engine.backend.state(), JobState::Preparing);
            QVERIFY(!engine.backend.prepare().ok);
            QVERIFY(!engine.backend.start().ok);
            // ends by itself, with no stop()
            QTRY_COMPARE_WITH_TIMEOUT(engine.backend.state(),
                                      JobState::Completed, 20000);
            QVERIFY(!engine.port.isTransmitOn());
            QCOMPARE(engine.backend.failure(), QString());
            QCOMPARE(engine.port.lastTransmitDuration(), 1.0);

            const AbstractPort::PortStats stats = engine.stats();
            QCOMPARE(stats.txPkts, 200 * run);
            QCOMPARE(stats.txBytes, 12000 * run);
            QCOMPARE(stats.txFailures, 2 * run);
            QCOMPARE(stats.rxPkts, 0u);
            QCOMPARE(stats.rxBytes, 0u);
        }
        const BackendStats snapshot = engine.backend.snapshot();
        QCOMPARE(snapshot.txPkts, 400u);
        QCOMPARE(snapshot.source, "engine");
    }

    void stopWhileRunning()
    {
        qputenv("FAKE_MOONGEN_MODE", "endless");
        QFile::remove(seenFile());
        const Streams streams{packets(0, 100, 1000)};
        {
            Engine engine(fakeSettings(), 1);
            engine.add(streams.first());
            QVERIFY(engine.backend.prepare().ok);
            QVERIFY(engine.backend.start().ok);
            QTRY_VERIFY_WITH_TIMEOUT(!engine.backend.isStarting(), 20000);
            QCOMPARE(engine.backend.state(), JobState::Running);
            QTRY_VERIFY_WITH_TIMEOUT(engine.stats().txPkts >= 100u, 20000);

            // on disk while it runs: each worker of MoonGen reads it
            const QString script = seen();
            QString problem;
            QCOMPARE(readFile(script), scriptOf(streams, kSequential,
                                                &problem, nullptr, 1));

            engine.backend.requestStop();
            engine.backend.requestStop();
            const BackendResult result = engine.backend.stop();
            QVERIFY2(result.ok, qPrintable(result.error));
            QCOMPARE(engine.backend.state(), JobState::Completed);
            QCOMPARE(engine.backend.failure(), QString());
            QVERIFY(!QFile::exists(script));
            QCOMPARE(engine.stats().txPkts, 200u);
            QVERIFY(engine.backend.stop().ok);
        }

        // one that does not listen is killed
        qputenv("FAKE_MOONGEN_MODE", "stubborn");
        MoonGenSettings settings = fakeSettings();
        settings.stopGraceMs = 500;
        Engine engine(settings);
        engine.add(streams.first());
        QVERIFY(engine.backend.prepare().ok);
        QVERIFY(engine.backend.start().ok);
        QTRY_VERIFY_WITH_TIMEOUT(!engine.backend.isStarting(), 20000);
        const BackendResult result = engine.backend.stop();
        QVERIFY(!result.ok);
        QCOMPARE(result.error, "MoonGen: the script had to be killed");
        QCOMPARE(engine.backend.state(), JobState::Failed);
        QCOMPARE(engine.backend.failure(), result.error);
        QVERIFY(engine.backend.stop().ok);      // told once
    }

    void stopWhileStarting()
    {
        // it sees its stdin closed, or it is deaf and is killed
        struct Case { const char *mode; int graceMs; const char *why; };
        const Case cases[] = {
            {"slow", 10000, "MoonGen: stdin was closed before the start"},
            {"silent", 500, "MoonGen: the script had to be killed"}};
        for (const Case &with : cases) {
            MoonGenSettings settings = fakeSettings();
            settings.stopGraceMs = with.graceMs;
            Engine engine(settings);
            engine.add(packets(0, 1, 10));
            qputenv("FAKE_MOONGEN_MODE", with.mode);
            QVERIFY(engine.backend.prepare().ok);
            QVERIFY(engine.backend.start().ok);
            QVERIFY(engine.backend.isStarting());
            const BackendResult result = engine.backend.stop();
            QVERIFY(!result.ok);
            QCOMPARE(result.error, with.why);
            QCOMPARE(engine.backend.state(), JobState::Failed);
            QVERIFY(!engine.port.isTransmitOn());

            // the next start begins clean
            QVERIFY(engine.backend.prepare().ok);
            QCOMPARE(engine.backend.failure(), QString());
        }
    }

    // drone asks for a stop, and whether the engine starts, without the lock of
    // the port, while another thread prepares, starts and stops: the run
    // changes under its feet (ASan)
    void requestStopWhileItRestarts()
    {
        qputenv("FAKE_MOONGEN_MODE", "endless");
        Engine engine(fakeSettings());
        engine.add(packets(0, 100, 1000));

        std::atomic<bool> done{false};
        std::atomic<int> asked{0};      // answers "there was one to stop"
        std::unique_ptr<QThread> other(QThread::create([&] {
            while (!done) {
                engine.backend.isStarting();
                if (engine.backend.requestStop())
                    asked++;
                QThread::yieldCurrentThread();
            }
        }));
        other->start();
        const auto join = qScopeGuard([&] {
            done = true;
            other->wait();
        });

        QElapsedTimer clock;
        clock.start();
        for (int i = 0; i < 20; i++) {
            const int before = asked;
            QVERIFY(engine.backend.prepare().ok);
            QVERIFY(engine.backend.start().ok);
            QTRY_VERIFY(asked > before);
            engine.backend.stop();      // broken or not: the stop may be early
            QVERIFY(engine.backend.stop().ok);      // told once
            QVERIFY(!engine.port.isTransmitOn());
        }
        QVERIFY(clock.elapsed() < 60000);
        QVERIFY(!engine.backend.requestStop());
    }

    void failures_data()
    {
        QTest::addColumn<QByteArray>("mode");
        QTest::addColumn<bool>("starts");       // reaches "running"
        QTest::addColumn<QString>("failure");

        const auto row = [](const char *name, const char *mode, bool starts,
                            const char *failure) {
            QTest::newRow(name) << QByteArray(mode) << starts << failure;
        };
        row("no link", "error", false, "MoonGen: no link on port 1");
        row("fails while sending", "error-late", true,
            "MoonGen: a worker ended without saying why");
        row("cannot be run", "no-program", false,
            "MoonGen: the Path of Engines/MoonGen/Path could not be run");
        row("says nothing", "silent", false,
            "MoonGen: the script said nothing for 0.5 s");
        row("no end line", "noend", true,
            "MoonGen: the script ended with code 0");
        row("dies", "dies", true,
            "MoonGen: the script ended with code 3: boom");
        row("crashes", "crash", true, "MoonGen: the script crashed");
        row("a line that cannot be read", "garbage", true,
            "MoonGen: the script wrote a line that cannot be read");
    }

    void failures()
    {
        QFETCH(QByteArray, mode);
        QFETCH(bool, starts);
        QFETCH(QString, failure);

        qputenv("FAKE_MOONGEN_MODE", mode);
        QFile::remove(seenFile());
        MoonGenSettings settings = fakeSettings();
        if (mode == "silent")
            settings.silenceTimeoutMs = 500;
        if (mode == "no-program")
            settings.path = dir_.filePath("no-such-MoonGen");
        Engine engine(settings);
        engine.add(packets(0, 1, 10));
        QVERIFY(engine.backend.prepare().ok);
        QVERIFY(engine.backend.start().ok);
        QTRY_VERIFY_WITH_TIMEOUT(!engine.backend.isStarting(), 20000);
        QCOMPARE(engine.backend.state() == JobState::Running, starts);
        QTRY_COMPARE_WITH_TIMEOUT(engine.backend.state(), JobState::Failed,
                                  20000);
        QVERIFY(!engine.port.isTransmitOn());
        QTRY_COMPARE_WITH_TIMEOUT(engine.backend.failure(), failure, 20000);
        // an error line ends the need of the script
        if (mode.startsWith("error"))
            QVERIFY(!QFile::exists(seen()));

        // the next start begins clean
        QVERIFY(engine.backend.prepare().ok);
        QCOMPARE(engine.backend.failure(), QString());
    }

    void onlyOneAtATime()
    {
        const QString busy =
            "MoonGen: another port is transmitting, and only one can";
        MoonGenSettings settings = fakeSettings();
        settings.stopGraceMs = 1000;    // of the one that has to be killed
        Engine first(settings, 0), second(fakeSettings(), 1),
            empty(settings, 2);
        first.add(packets(0, 1, 10));
        second.add(packets(0, 1, 10));
        QVERIFY(first.backend.prepare().ok);
        QVERIFY(second.backend.prepare().ok);

        const auto refused = [&] {
            const BackendResult result = second.backend.start();
            return !result.ok && result.error == busy
                && second.backend.state() == JobState::Preparing
                && !second.port.isTransmitOn();
        };
        // second starts and stops without preparing again
        const auto secondSends = [&] {
            qputenv("FAKE_MOONGEN_MODE", "endless");
            const BackendResult result = second.backend.start();
            if (!result.ok)
                qWarning("%s", qPrintable(result.error));
            return result.ok && second.backend.stop().ok;
        };

        qputenv("FAKE_MOONGEN_MODE", "endless");
        QVERIFY(first.backend.start().ok);
        QVERIFY(first.backend.isStarting());
        QVERIFY(refused());
        QTRY_VERIFY_WITH_TIMEOUT(!first.backend.isStarting(), 20000);
        QVERIFY(refused());
        QCOMPARE(first.backend.start().error,
                 "the streams of the port are not prepared");
        // a port with nothing to send takes no card
        QVERIFY(empty.backend.prepare().ok);
        QVERIFY(empty.backend.start().ok);
        QVERIFY(first.backend.stop().ok);
        QVERIFY(secondSends());

        // its last line is in, its process is not gone
        for (const char *mode : {"lingers", "error-lingers"}) {
            QVERIFY(first.backend.prepare().ok);
            QVERIFY(second.backend.prepare().ok);
            qputenv("FAKE_MOONGEN_MODE", mode);
            QFile::remove(seenFile());
            QVERIFY(first.backend.start().ok);
            QTRY_VERIFY_WITH_TIMEOUT(seen().endsWith(".lua"), 20000);
            QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(seen()), 20000);
            QVERIFY(refused());
            first.backend.stop();
            QVERIFY(secondSends());
        }

        // it broke, or it was killed: the cards are free
        for (const char *mode : {"dies", "stubborn"}) {
            QVERIFY(first.backend.prepare().ok);
            QVERIFY(second.backend.prepare().ok);
            qputenv("FAKE_MOONGEN_MODE", mode);
            QVERIFY(first.backend.start().ok);
            QTRY_VERIFY_WITH_TIMEOUT(!first.backend.isStarting(), 20000);
            if (mode == QByteArray("dies"))
                QTRY_VERIFY_WITH_TIMEOUT(
                    first.backend.failure().contains("code 3"), 20000);
            else
                QVERIFY(!first.backend.stop().ok);
            QVERIFY(secondSends());
        }
    }

    void portsFromSettings()
    {
        const QString templatePath = QStringLiteral(OST_MOONGEN_TEMPLATE);
        QSettings none(dir_.filePath("none.ini"), QSettings::IniFormat);
        QTest::failOnWarning();
        QString problem = "of before";
        QVERIFY(createMoonGenPorts(none, templatePath, 3, &problem).isEmpty());
        QCOMPARE(problem, QString());

        const QString path = dir_.filePath("drone.ini");
        QVERIFY(writeFile(path, "[Engines]\nMoonGen\\Path=" FAKE_ENGINE
                                "\nMoonGen\\Ports=0,3\n"));
        QSettings settings(path, QSettings::IniFormat);
        const QList<ScriptPort> ports =
            createMoonGenPorts(settings, templatePath, 3, &problem);
        const auto cleanup = qScopeGuard([&ports] {
            for (const ScriptPort &port : ports) {
                delete port.backend;
                delete port.port;
            }
        });
        QCOMPARE(problem, QString());
        QCOMPARE(ports.size(), 2);
        for (int i = 0; i < 2; i++) {
            QCOMPARE(ports.at(i).port->id(), 3 + i);
            QCOMPARE(ports.at(i).port->name(),
                     i ? "moongen:3" : "moongen:0");
            QCOMPARE(ports.at(i).backend->capabilities().engineId, "moongen");
        }

        // moongen:3 sends on the DPDK port 3
        qputenv("FAKE_MOONGEN_MODE", "endless");
        QFile::remove(seenFile());
        auto *stream = new StreamBase(4);
        stream->protoDataCopyFrom(packets(0, 1, 10));
        stream->setId(1);
        ports.at(1).port->addStream(stream);
        QVERIFY(ports.at(1).backend->prepare().ok);
        QVERIFY(ports.at(1).backend->start().ok);
        QTRY_VERIFY_WITH_TIMEOUT(!ports.at(1).backend->isStarting(), 20000);
        QVERIFY(readFile(seen()).contains("local DEVICE = 3\n"));
        QVERIFY(ports.at(1).backend->stop().ok);
    }

    void badSettings_data()
    {
        QTest::addColumn<QString>("path");      // null: no such key
        QTest::addColumn<QString>("ports");     // null: no such key
        QTest::addColumn<QString>("templatePath");
        QTest::addColumn<QString>("problem");   // how it begins

        const QString file = QStringLiteral(FAKE_ENGINE);
        const QString templ = QStringLiteral(OST_MOONGEN_TEMPLATE);
        const QString path = "Engines/MoonGen/Path ";
        const QString ports = "Engines/MoonGen/Ports ";
        const auto row = [&](const char *name, const QString &program,
                             const QString &list, const QString &problem) {
            QTest::newRow(name) << program << list << templ << problem;
        };
        row("relative path", "MoonGen", "0", path);
        row("empty path", "", "0", path);
        row("path that does not exist", dir_.filePath("none"), "0", path);
        row("path that is a folder", dir_.path(), "0", path);
        row("ports only", QString(), "0", path);
        row("path only", file, QString(), ports);
        row("no ports", file, "", ports);
        row("port 256", file, "0,256", ports);
        row("port below 0", file, "-1", ports);
        row("port twice", file, "1,1", ports);
        row("not a number", file, "a", ports);
        QTest::newRow("no template") << file << "0"
            << dir_.filePath("none") << "the MoonGen script of drone is missing";
    }

    void badSettings()
    {
        QFETCH(QString, path);
        QFETCH(QString, ports);
        QFETCH(QString, templatePath);
        QFETCH(QString, problem);

        QSettings settings(dir_.filePath("bad.ini"), QSettings::IniFormat);
        settings.clear();
        if (!path.isNull())
            settings.setValue(kMoonGenPathKey, path);
        if (!ports.isNull())
            settings.setValue(kMoonGenPortsKey, ports);
        // the caller prints it: a warning of Qt is lost in a Release drone
        QTest::failOnWarning();
        QString why;
        QVERIFY(createMoonGenPorts(settings, templatePath, 3, &why).isEmpty());
        QVERIFY2(why.startsWith(problem), qPrintable(why));
    }
};

QTEST_GUILESS_MAIN(TestMoonGen)
#include "tst_moongen.moc"
