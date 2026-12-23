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

// The scenario documents (common/scenario.h): what is read, what is refused and
// how rates and durations become the fields of a stream

#include "scenario.h"

#include "streamrandom.h"
#include "hexdump.pb.h"
#include "mac.pb.h"
#include "protocolmanager.h"

#include <QDir>
#include <QFile>
#include <QTest>

extern ProtocolManager *OstProtocolManager;

// moc does not read raw string literals: everything that has one stays here
#ifndef Q_MOC_RUN
namespace {

QByteArray document(const QByteArray &ports)
{
    return R"({"format":"ostinato-scenario","version":1,"ports":[)" + ports
        + "]}";
}

QByteArray port(const QByteArray &streams,
                const QByteArray &members =
                    R"("agent":"127.0.0.1","port":"1")")
{
    return "{" + members + R"(,"streams":[)" + streams + "]}";
}

// A stream entry; 'members' are those beside "stream"
QByteArray entry(const QByteArray &members = QByteArray(),
                 const QByteArray &control = "{}",
                 const QByteArray &core = R"({"is_enabled":true})",
                 int id = 1)
{
    return R"({"stream":{"stream_id":{"id":)" + QByteArray::number(id)
        + R"(},"core":)" + core + R"(,"control":)" + control + "}"
        + (members.isEmpty() ? QByteArray() : "," + members) + "}";
}

QString codes(const QList<ValidationIssue> &issues)
{
    QStringList list;
    for (const ValidationIssue &issue : issues)
        list << issue.code + " " + issue.field;
    return list.join(", ");
}

void addRejectRows()
{
    QTest::addColumn<QByteArray>("json");
    QTest::addColumn<QString>("expected"); // "code field"

    const QByteArray good = port(entry());
    const QByteArray head = R"({"format":"ostinato-scenario",)";
    const auto row = [](const char *name, const QByteArray &json,
                        const char *expected) {
        QTest::newRow(name) << json << QString(expected);
    };
    const auto withControl = [](const QByteArray &control) {
        return document(port(entry({}, control)));
    };

    row("not JSON", "not json", "invalid_json ");
    row("not an object", "[1]", "invalid_json ");
    row("newer version, new keys",
        head + R"("version":2,"seed":1,"ports":[]})",
        "unsupported_version version");
    row("another format, new keys",
        R"({"format":"other","version":1,"seed":1})",
        "invalid_value format");
    row("no format", R"({"version":1,"ports":[]})", "missing_field format");
    const auto withSeed = [&](const char *seed) {
        return head + R"("version":1,"seed":)" + seed + R"(,"ports":[)" + good
            + "]}";
    };
    const struct { const char *name, *seed; } badSeeds[] = {
        {"seed decimal", "1.5"}, {"seed huge", "1e30"},
        {"seed negative", "-1"}, {"seed bool", "true"},
        {"seed 2^63 as a number", "9223372036854775808"},
        {"seed empty text", R"("")"}, {"seed with a space", R"(" 7")"},
        {"seed with a sign", R"("+7")"}, {"seed in hex", R"("0x10")"},
        {"seed 2^64", R"("18446744073709551616")"}};
    for (const auto &bad : badSeeds)
        row(bad.name, withSeed(bad.seed), "invalid_value seed");
    const auto withCore = [](const QByteArray &core) {
        return document(port(entry({}, "{}", core)));
    };
    row("bad length list",
        withCore(R"({"is_enabled":true,"len_mode":"e_fl_list"})"),
        "invalid_value ports[0].streams[0].stream.core.length_list");
    row("list modifier without values",
        document(port(R"({"stream":{"stream_id":{"id":1},)"
                      R"("core":{"is_enabled":true},)"
                      R"("protocol":[{"protocol_id":{"id":101},)"
                      R"("[OstProto.payload]":{},)"
                      R"("variable_field":[{"mode":"kList"}]}]}})")),
        "invalid_value "
        "ports[0].streams[0].stream.protocol[0].variable_field[0].list_values");
    row("key of a port",
        document(port(entry(),
                      R"("agent":"a","port":"1","speed":1)")),
        "unknown_key ports[0].speed");
    row("key of a stream entry", document(port(entry(R"("repeat":1)"))),
        "unknown_key ports[0].streams[0].repeat");
    row("key of a rate",
        document(port(entry(
            R"("rate":{"value":1,"unit":"pps","burst":1})"))),
        "unknown_key ports[0].streams[0].rate.burst");
    row("no ports", document(""), "missing_field ports");
    row("no agent", document(port(entry(), R"("port":"1")")),
        "missing_field ports[0].agent");
    row("no streams", document(port("")),
        "missing_field ports[0].streams");
    row("no stream", document(port("{}")),
        "missing_field ports[0].streams[0].stream");
    row("no stream_id",
        document(port(R"({"stream":{"core":{"is_enabled":true}}})")),
        "missing_field ports[0].streams[0].stream.stream_id");
    row("rate without unit",
        document(port(entry(R"("rate":{"value":1})"))),
        "missing_field ports[0].streams[0].rate.unit");
    row("number for a text",
        document(port(entry(), R"("agent":"a","port":1)")),
        "invalid_value ports[0].port");
    row("bad agent",
        document(port(entry(), R"("agent":"a:0","port":"1")")),
        "invalid_value ports[0].agent");
    row("bad mode",
        document(port(entry(),
                      R"("agent":"a","port":"1","transmit_mode":"x")")),
        "invalid_value ports[0].transmit_mode");
    row("bad unit",
        document(port(entry(R"("rate":{"value":1,"unit":"mbps"})"))),
        "invalid_value ports[0].streams[0].rate.unit");
    row("NaN rate", withControl(R"({"packets_per_sec":"NaN"})"),
        "invalid_value ports[0].streams[0].stream.control.packets_per_sec");
    row("negative rate", withControl(R"({"bursts_per_sec":-1})"),
        "invalid_value ports[0].streams[0].stream.control.bursts_per_sec");
    row("integer a double cannot hold",
        withControl(R"({"num_packets":18338657682652659712})"),
        "invalid_value ports[0].streams[0].stream");
    row("negative duration",
        document(port(entry(R"("duration_sec":-1)"))),
        "invalid_value ports[0].streams[0].duration_sec");
    row("nothing enabled", document(port(entry({}, "{}", "{}"))),
        "invalid_value ports[0].streams");
    row("goto_stream_id", withControl(R"({"goto_stream_id":1})"),
        "invalid_stream ports[0].streams[0].stream");
    row("unknown enum number", withControl(R"({"unit":7})"),
        "invalid_stream ports[0].streams[0].stream");
    row("same stream id",
        document(port(entry() + "," + entry())),
        "duplicate_stream_id ports[0].streams[1].stream.stream_id");
    row("same port",
        document(good + ","
                 + port(entry(),
                        R"("agent":"127.0.0.1:7878","port":"01")")),
        "duplicate_port ports[1].port");
    row("duration rounds to 0",
        document(port(entry(R"("duration_sec":0.1)"))),
        "out_of_range ports[0].streams[0].duration_sec");
    row("duration when interleaved",
        document(port(entry(R"("duration_sec":10)"),
                      R"("agent":"a","port":"1",)"
                      R"("transmit_mode":"interleaved")")),
        "unsupported_feature ports[0].streams[0].duration_sec");
}

// 1000 keys that a scenario does not have
QByteArray manyKeys()
{
    QByteArray keys;
    for (int i = 0; i < 1000; i++)
        keys += ",\"k" + QByteArray::number(i) + "\":1";
    return R"({"format":"ostinato-scenario","version":1,"ports":[])" + keys
        + "}";
}

QByteArray seeded(const QByteArray &seed)
{
    return R"({"format":"ostinato-scenario","version":1,"seed":)" + seed
        + R"(,"ports":[)" + port(entry()) + "]}";
}

// An IPv6 link-local agent, with its interface
QByteArray linkLocalAgent()
{
    return document(port(entry(), R"("agent":"[FE80::1%Eth0]","port":"1")"));
}

// A key of 1 MiB, in the document and in a stream
QList<QByteArray> hugeKeys()
{
    const QByteArray huge(1024 * 1024, 'x');
    return {R"({"format":"ostinato-scenario","version":1,")" + huge + R"(":1})",
            document(port(R"({"stream":{"stream_id":{"id":1},")" + huge
                          + R"(":1}})"))};
}

} // namespace
#endif

class TestScenario : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        // Links every protocol, so that the JSON of protobuf knows them
        OstProtocolManager = new ProtocolManager();
    }

    void roundTripKeepsEverything()
    {
        ScenarioStream stream;
        stream.stream.mutable_stream_id()->set_id(3);
        stream.stream.mutable_core()->set_is_enabled(true);
        stream.stream.mutable_core()->set_name("one");
        OstProto::Protocol *mac = stream.stream.add_protocol();
        mac->mutable_protocol_id()->set_id(OstProto::Protocol::kMacFieldNumber);
        mac->MutableExtension(OstProto::mac)->set_dst_mac(0xffeeddccbbaaULL);
        OstProto::Protocol *hex = stream.stream.add_protocol();
        hex->mutable_protocol_id()->set_id(
            OstProto::Protocol::kHexDumpFieldNumber);
        hex->MutableExtension(OstProto::hexDump)
            ->set_content(std::string("\x00\xff\x00", 3));
        stream.rate = ScenarioRate{12.5, ScenarioRate::LinePercent};
        stream.durationSec = 0.25;

        Scenario scenario;
        scenario.ports.append({"127.0.0.1:7878", "eth1",
                               OstProto::kSequentialTransmit, {stream}});
        stream.rate.reset();
        stream.durationSec.reset();
        scenario.ports.append({"[::1]:9000", "2",
                               OstProto::kInterleavedTransmit, {stream}});

        QList<ValidationIssue> issues;
        const auto back = scenarioFromJson(scenarioToJson(scenario), &issues);
        QCOMPARE(codes(issues), QString());
        QVERIFY(back);
        QCOMPARE(back->version, 1);
        QVERIFY(!back->seed);
        QCOMPARE(back->ports.size(), 2);
        for (int p = 0; p < 2; p++) {
            const ScenarioPort &a = scenario.ports.at(p);
            const ScenarioPort &b = back->ports.at(p);
            QCOMPARE(b.agent, a.agent);
            QCOMPARE(b.port, a.port);
            QCOMPARE(b.mode, a.mode);
            QCOMPARE(b.streams.size(), 1);
            QCOMPARE(b.streams.at(0).stream.SerializeAsString(),
                     a.streams.at(0).stream.SerializeAsString());
            QCOMPARE(b.streams.at(0).durationSec, a.streams.at(0).durationSec);
            QCOMPARE(b.streams.at(0).rate.has_value(),
                     a.streams.at(0).rate.has_value());
        }
        QCOMPARE(back->ports.at(0).streams.at(0).rate->value, 12.5);
        QCOMPARE(back->ports.at(0).streams.at(0).rate->unit,
                 ScenarioRate::LinePercent);
    }

    void exampleFilesAreValid()
    {
        const QDir dir(QStringLiteral(OST_SCENARIO_DIR));
        const QStringList files = dir.entryList({"*.json"}, QDir::Files);
        QVERIFY(!files.isEmpty());
        for (const QString &name : files) {
            QFile file(dir.filePath(name));
            QVERIFY(file.open(QIODevice::ReadOnly));
            QList<ValidationIssue> issues;
            const auto scenario = scenarioFromJson(file.readAll(), &issues);
            QCOMPARE(codes(issues), QString());
            QVERIFY(scenario);
            for (const ScenarioPort &p : scenario->ports) {
                const auto streams = scenarioStreams(p, 1000, &issues);
                QCOMPARE(codes(issues), QString());
                QCOMPARE(codes(validateStreams(pcapCapabilities(), streams)),
                         QString());
            }
        }
    }

    void seedIsRead_data()
    {
        QTest::addColumn<QByteArray>("json");
        QTest::addColumn<quint64>("expected");

        QTest::newRow("0") << QByteArray("0") << quint64(0);
        QTest::newRow("42") << QByteArray("42") << quint64(42);
        QTest::newRow("text") << QByteArray("\"42\"") << quint64(42);
        QTest::newRow("2^63-1") << QByteArray("9223372036854775807")
                                << quint64(9223372036854775807ull);
        QTest::newRow("2^64-1") << QByteArray("\"18446744073709551615\"")
                                << quint64(18446744073709551615ull);
    }

    void seedIsRead()
    {
        QFETCH(QByteArray, json);
        QFETCH(quint64, expected);
        QList<ValidationIssue> issues;
        const auto scenario = scenarioFromJson(seeded(json), &issues);
        QCOMPARE(codes(issues), QString());
        QVERIFY(scenario && scenario->seed);
        QCOMPARE(*scenario->seed, expected);
        const auto back = scenarioFromJson(scenarioToJson(*scenario), &issues);
        QCOMPARE(codes(issues), QString());
        QVERIFY(back && back->seed);
        QCOMPARE(*back->seed, expected);
    }

    // By the stream_id of the document; its own seed, also 0, wins
    void streamsGetTheirSeeds()
    {
        ScenarioStream unseeded;
        unseeded.stream.mutable_stream_id()->set_id(5);
        ScenarioStream own = unseeded;
        own.stream.mutable_stream_id()->set_id(9);
        own.stream.mutable_core()->set_random_seed(0);
        ScenarioPort port;
        port.streams = {unseeded, own};

        QList<ValidationIssue> issues;
        const auto list = scenarioStreams(port, 1000, &issues, 1234);
        QCOMPARE(quint64(list.stream(0).core().random_seed()),
                 streamSeed(1234, 5));
        QVERIFY(list.stream(1).core().has_random_seed());
        QCOMPARE(quint64(list.stream(1).core().random_seed()), quint64(0));
        QVERIFY(!scenarioStreams(port, 1000, &issues)
                     .stream(0).core().has_random_seed());
    }

    void lengthListAverage()
    {
        ScenarioStream stream;
        OstProto::StreamCore *core = stream.stream.mutable_core();
        core->set_len_mode(OstProto::StreamCore::e_fl_list);
        for (const auto &[length, weight] :
             {std::pair(64, 7), std::pair(570, 4), std::pair(1518, 1)}) {
            OstProto::LengthEntry *e = core->add_length_list();
            e->set_length(length);
            e->set_weight(weight);
        }
        stream.rate = ScenarioRate{1e9, ScenarioRate::BpsL2};
        ScenarioPort port;
        port.streams.append(stream);
        const auto pps = [&] {
            QList<ValidationIssue> issues;
            return scenarioStreams(port, 1000, &issues)
                .stream(0).control().packets_per_sec();
        };
        QVERIFY2(qAbs(pps() - 353273.67) < 0.01,
                 qPrintable(QString::number(pps(), 'f', 3)));
        // A list that cannot be used: 64 bytes, as the frames would be
        OstProto::StreamCore *bad =
            port.streams[0].stream.mutable_core();
        bad->mutable_length_list(0)->set_weight(0);
        QCOMPARE(pps(), 1953125.0);
        bad->clear_length_list();
        QCOMPARE(pps(), 1953125.0);
    }

    void rejects_data() { addRejectRows(); }

    void rejects()
    {
        QFETCH(QByteArray, json);
        QFETCH(QString, expected);
        QList<ValidationIssue> issues;
        QVERIFY(!scenarioFromJson(json, &issues));
        QCOMPARE(codes(issues), expected);
        QVERIFY(!issues.at(0).reason.isEmpty());
        // Positions of the piece given to protobuf, not of the file
        QVERIFY2(!issues.at(0).reason.contains("offset")
                     && !issues.at(0).reason.contains("near "),
                 qPrintable(issues.at(0).reason));
    }

    void badJsonSaysWhere()
    {
        QList<ValidationIssue> issues;
        QVERIFY(!scenarioFromJson("{\"format\": oops}", &issues));
        QCOMPARE(codes(issues), "invalid_json ");
        QVERIFY2(issues.at(0).reason.endsWith("at byte 11"),
                 qPrintable(issues.at(0).reason));
    }

    // Interface names have case on Linux; the address does not
    void agentKeepsItsInterface()
    {
        QList<ValidationIssue> issues;
        const auto scenario = scenarioFromJson(linkLocalAgent(), &issues);
        QCOMPARE(codes(issues), QString());
        QCOMPARE(scenario->ports.at(0).agent, "[fe80::1%Eth0]:7878");
    }

    void limits()
    {
        QList<ValidationIssue> issues;
        QVERIFY(!scenarioFromJson(QByteArray(kMaxScenarioBytes + 1, ' '),
                                  &issues));
        QCOMPARE(codes(issues), "too_large ");

        QByteArray ports = port(entry());
        for (int i = 2; i <= kMaxScenarioPorts + 1; i++)
            ports += "," + port(entry(), "\"agent\":\"a\",\"port\":\""
                                             + QByteArray::number(i) + "\"");
        issues.clear();
        QVERIFY(!scenarioFromJson(document(ports), &issues));
        QCOMPARE(codes(issues), "too_large ports");

        QByteArray streams = "{}";
        streams += QByteArray(",{}").repeated(kMaxScenarioStreams);
        issues.clear();
        QVERIFY(!scenarioFromJson(document(port(streams)), &issues));
        QCOMPARE(codes(issues), "too_large ports[0].streams");
    }

    void issuesAreCapped()
    {
        QList<ValidationIssue> issues;
        QVERIFY(!scenarioFromJson(manyKeys(), &issues));
        QCOMPARE(issues.size(), qsizetype(kMaxValidationIssues));

        for (const QByteArray &json : hugeKeys()) {
            issues.clear();
            QVERIFY(!scenarioFromJson(json, &issues));
            QVERIFY(!issues.isEmpty());
            for (const ValidationIssue &issue : issues) {
                QVERIFY(issue.field.size() <= 200);
                QVERIFY(issue.reason.size() <= 200);
            }
        }
    }

    void rateUnits_data()
    {
        using Core = OstProto::StreamCore;
        QTest::addColumn<int>("unit");
        QTest::addColumn<double>("value");
        QTest::addColumn<int>("lenMode");
        QTest::addColumn<int>("len");
        QTest::addColumn<int>("min");
        QTest::addColumn<int>("max");
        QTest::addColumn<double>("speed");
        QTest::addColumn<int>("burst"); // packets per burst; 0: packets
        QTest::addColumn<double>("expected");
        QTest::addColumn<QString>("code");

        const auto row = [](const char *name, ScenarioRate::Unit unit,
                            double value, double expected, int len = 64,
                            double speed = 1000, int burst = 0,
                            const char *code = "",
                            int mode = Core::e_fl_fixed, int min = 64,
                            int max = 1518) {
            QTest::newRow(name) << int(unit) << value << mode << len << min
                                << max << speed << burst << expected
                                << QString(code);
        };
        const auto pps = ScenarioRate::Pps;
        const auto l1 = ScenarioRate::BpsL1;
        const auto l2 = ScenarioRate::BpsL2;
        const auto line = ScenarioRate::LinePercent;
        row("pps", pps, 1234.5, 1234.5);
        row("1 Gb/s L1", l1, 1e9, 1488095.24);
        row("1 Gb/s L2", l2, 1e9, 1953125);
        row("10% of 1000 Mb/s", line, 10, 8127.44, 1518);
        row("100%", line, 100, 1488095.24);
        row("IMIX", l2, 1e9, 345462.92, 64, 1000, 0, "", Core::e_fl_imix);
        row("odd interval", l2, 1e9, 1937984.50, 9000, 1000, 0, "",
            Core::e_fl_random, 64, 65);
        row("min over max", l2, 8e5, 1000, 9000, 1000, 0, "",
            Core::e_fl_inc, 100, 64);
        row("bursts", pps, 1000, 100, 64, 1000, 10);
        row("line without speed", line, 10, 0, 64, 0, 0, "out_of_range");
        row("0", pps, 0, 0, 64, 1000, 0, "invalid_value");
        row("101%", line, 101, 0, 64, 1000, 0, "invalid_value");
    }

    void rateUnits()
    {
        QFETCH(int, unit);
        QFETCH(double, value);
        QFETCH(int, lenMode);
        QFETCH(int, len);
        QFETCH(int, min);
        QFETCH(int, max);
        QFETCH(double, speed);
        QFETCH(int, burst);
        QFETCH(double, expected);
        QFETCH(QString, code);

        ScenarioStream stream;
        OstProto::StreamCore *core = stream.stream.mutable_core();
        core->set_len_mode(OstProto::StreamCore::FrameLengthMode(lenMode));
        core->set_frame_len(len);
        core->set_frame_len_min(min);
        core->set_frame_len_max(max);
        if (burst) {
            auto *control = stream.stream.mutable_control();
            control->set_unit(OstProto::StreamControl::e_su_bursts);
            control->set_packets_per_burst(burst);
        }
        stream.rate = ScenarioRate{value, ScenarioRate::Unit(unit)};
        ScenarioPort port;
        port.streams.append(stream);

        QList<ValidationIssue> issues;
        const auto list = scenarioStreams(port, speed, &issues);
        if (!code.isEmpty()) {
            QCOMPARE(codes(issues), code + " streams[0].rate.value");
            return;
        }
        QCOMPARE(codes(issues), QString());
        QCOMPARE(list.stream_size(), 1);
        const auto &control = list.stream(0).control();
        const double got = burst ? control.bursts_per_sec()
                                 : control.packets_per_sec();
        QVERIFY2(qAbs(got - expected) < 0.01,
                 qPrintable(QString::number(got, 'f', 3)));
    }

    void durationToCount_data()
    {
        QTest::addColumn<double>("rate");
        QTest::addColumn<double>("duration");
        QTest::addColumn<bool>("bursts");
        QTest::addColumn<bool>("continuous");
        QTest::addColumn<bool>("interleaved");
        QTest::addColumn<quint32>("count");
        QTest::addColumn<QString>("code");

        const auto row = [](const char *name, double rate, double duration,
                            quint32 count, const char *code = "",
                            bool bursts = false, bool continuous = false,
                            bool interleaved = false) {
            QTest::newRow(name) << rate << duration << bursts << continuous
                                << interleaved << count << QString(code);
        };
        row("packets", 10000, 2.5, 25000);
        row("bursts", 100, 2.5, 250, "", true);
        row("the largest", 4294967295.0, 1, 4294967295u);
        row("rounds to 0", 1, 0.4, 0, "out_of_range");
        row("over 2^32-1", 1e9, 10, 0, "out_of_range");
        row("continuous", 10, 1, 0, "invalid_value", false, true);
        row("top speed", 0, 1, 0, "invalid_value");
        row("duration 0", 10, 0, 0, "invalid_value");
        row("interleaved", 10, 1, 0, "unsupported_feature", false, false,
            true);
    }

    void durationToCount()
    {
        QFETCH(double, rate);
        QFETCH(double, duration);
        QFETCH(bool, bursts);
        QFETCH(bool, continuous);
        QFETCH(bool, interleaved);
        QFETCH(quint32, count);
        QFETCH(QString, code);

        ScenarioStream stream;
        auto *control = stream.stream.mutable_control();
        if (bursts) {
            control->set_unit(OstProto::StreamControl::e_su_bursts);
            control->set_bursts_per_sec(rate);
        } else {
            control->set_packets_per_sec(rate);
        }
        if (continuous)
            control->set_mode(OstProto::StreamControl::e_sm_continuous);
        stream.durationSec = duration;
        ScenarioPort port;
        if (interleaved)
            port.mode = OstProto::kInterleavedTransmit;
        port.streams.append(stream);

        QList<ValidationIssue> issues;
        const auto list = scenarioStreams(port, 1000, &issues);
        if (!code.isEmpty()) {
            QCOMPARE(codes(issues), code + " streams[0].duration_sec");
            return;
        }
        QCOMPARE(codes(issues), QString());
        QCOMPARE(bursts ? list.stream(0).control().num_bursts()
                        : list.stream(0).control().num_packets(), count);
    }
};

QTEST_GUILESS_MAIN(TestScenario)
#include "tst_scenario.moc"
