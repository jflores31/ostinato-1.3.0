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

// The capability manifest of an engine, the validation of streams against it
// (common/enginecapabilities.*) and the life cycle of a job
// (server/trafficbackend.h): ADR-0005

#include "enginecapabilities.h"
#include "trafficbackend.h"

#include <google/protobuf/text_format.h>

#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <QTest>

namespace {

// Every field with a value that is not its default, maxPorts unknown
EngineCapabilities otherCapabilities()
{
    EngineCapabilities c;
    c.engineId = "test";
    c.engineVersion = "9.9";
    c.platforms = {"linux-x86_64"};
    c.tx = c.rx = c.statelessStreams = c.statefulTcp = c.programmable = true;
    c.hardwareTimestamps = "per-nic-capability";
    c.features = {"seed"};
    c.rateUnits = {"pps"};
    c.transmitModes = {"interleaved"};
    c.lengthModes = {"fixed"};
    c.fieldModifiers = {"random"};
    c.signatures = {"guid"};
    c.protocols = {100, 999};
    c.minFrameBytes = 60;
    c.maxFrameBytes = 9000;
    c.timestampSource = "nic-hardware";
    c.timestampResolutionNs = 8;
    c.timestampAccuracyKnown = true;
    return c;
}

QByteArray manifest(const EngineCapabilities &caps)
{
    return QJsonDocument(caps.toJson()).toJson(QJsonDocument::Compact);
}

// 'doc' with 'value' at 'key' ("limits.max_ports"); Undefined removes it
QJsonObject withValue(QJsonObject doc, const QString &key,
                      const QJsonValue &value)
{
    const qsizetype dot = key.indexOf('.');
    if (dot >= 0) {
        const QString head = key.left(dot);
        doc.insert(head, withValue(doc.value(head).toObject(),
                                   key.mid(dot + 1), value));
    } else if (value.isUndefined()) {
        doc.remove(key);
    } else {
        doc.insert(key, value);
    }
    return doc;
}

// Adds a stream written in the text format of protobuf
void addStream(OstProto::StreamConfigList &list, const QString &text)
{
    OstProto::Stream *stream = list.add_stream();
    stream->mutable_stream_id()->set_id(quint32(list.stream_size()));
    QVERIFY2(google::protobuf::TextFormat::MergeFromString(
                 text.toStdString(), stream),
             qPrintable(text));
}

} // namespace

class TestEngineCapabilities : public QObject
{
    Q_OBJECT

private slots:
    void jsonRoundTrip_data()
    {
        QTest::addColumn<int>("which");
        QTest::newRow("1.3.0") << 0;
        QTest::newRow("every field") << 1;
        QTest::newRow("null limits") << 2;
    }

    void jsonRoundTrip()
    {
        QFETCH(int, which);
        EngineCapabilities caps =
            which == 0 ? legacyCapabilities() : otherCapabilities();
        if (which == 2) {
            caps.minFrameBytes = caps.maxFrameBytes = 0;
            caps.maxPorts = 8;
            caps.timestampResolutionNs.reset();
        }

        // Through text, as it travels
        QString error;
        const auto back = EngineCapabilities::fromJson(
            QJsonDocument::fromJson(manifest(caps)).object(), &error);
        QVERIFY2(back.has_value(), qPrintable(error));
        QVERIFY(*back == caps);
        const QJsonObject limits = caps.toJson().value("limits").toObject();
        QCOMPARE(limits.size(), 3);
        QVERIFY(which != 2 || limits.value("max_frame_bytes").isNull());
    }

    void fromJsonRejectsBadDocuments_data()
    {
        QTest::addColumn<QString>("key");
        QTest::addColumn<QJsonValue>("value");

        const QJsonValue removed(QJsonValue::Undefined);
        const auto rows = [&](const char *key, const QJsonValue &wrong) {
            QTest::addRow("%s missing", key) << QString(key) << removed;
            QTest::addRow("%s wrong type", key) << QString(key) << wrong;
        };
        for (const char *key : {"engine_id", "engine_version",
                                "features.hardware_timestamps",
                                "timestamp.source"})
            rows(key, 1);
        for (const char *key : {"platforms", "rate_units", "transmit_modes",
                                "length_modes", "field_modifiers",
                                "signatures", "protocols"})
            rows(key, "x");
        for (const char *key : {"features.tx", "features.rx",
                                "features.stateless_streams",
                                "features.stateful_tcp",
                                "features.programmable",
                                "timestamp.accuracy_known"})
            rows(key, "yes");
        for (const char *key : {"features", "limits", "timestamp"})
            rows(key, 1);
        for (const char *key : {"limits.min_frame_bytes",
                                "limits.max_frame_bytes", "limits.max_ports",
                                "timestamp.resolution_ns"}) {
            rows(key, "5");
            QTest::addRow("%s negative", key) << QString(key) << QJsonValue(-1);
            QTest::addRow("%s zero", key) << QString(key) << QJsonValue(0);
            QTest::addRow("%s decimals", key) << QString(key) << QJsonValue(1.5);
        }
        // An int does not hold it; resolution_ns is 64 bits, so there a larger one
        for (const char *key : {"limits.min_frame_bytes",
                                "limits.max_frame_bytes", "limits.max_ports"})
            QTest::addRow("%s 2^40", key)
                << QString(key) << QJsonValue(qint64(1) << 40);
        QTest::newRow("timestamp.resolution_ns 1e300")
            << "timestamp.resolution_ns" << QJsonValue(1e300);
        QTest::newRow("platforms element")
            << "platforms" << QJsonValue(QJsonArray{1});
        QTest::newRow("protocols element")
            << "protocols" << QJsonValue(QJsonArray{100, "101"});
        QTest::newRow("protocols decimals")
            << "protocols" << QJsonValue(QJsonArray{1.5});
        QTest::newRow("protocols negative")
            << "protocols" << QJsonValue(QJsonArray{-1});
    }

    void fromJsonRejectsBadDocuments()
    {
        QFETCH(QString, key);
        QFETCH(QJsonValue, value);
        const QJsonObject doc =
            withValue(legacyCapabilities().toJson(), key, value);

        QString error;
        QVERIFY(!EngineCapabilities::fromJson(doc, &error).has_value());
        QVERIFY2(error.contains(key), qPrintable(error));
    }

    void unknownKeysAreIgnored()
    {
        QJsonObject doc = legacyCapabilities().toJson();
        doc = withValue(doc, "agent", QJsonObject{{"a", 1}});
        doc = withValue(doc, "features.pause", false);
        doc = withValue(doc, "features.scheduler", "fifo");
        doc = withValue(doc, "limits.max_streams", "many");

        QString error;
        const auto caps = EngineCapabilities::fromJson(doc, &error);
        QVERIFY2(caps.has_value(), qPrintable(error));
        QVERIFY(*caps == legacyCapabilities());
    }

    void legacyMatches130()
    {
        const EngineCapabilities c = legacyCapabilities();
        QCOMPARE(c.engineId, "pcap");
        QCOMPARE(c.engineVersion, "1.3.0");
        QCOMPARE(c.platforms, QStringList()); // it does not say where it runs
        QVERIFY(c.tx);
        QVERIFY(c.rx);
        QVERIFY(c.statelessStreams);
        QVERIFY(!c.statefulTcp);
        QVERIFY(c.programmable);
        QCOMPARE(c.hardwareTimestamps, "none");
        QVERIFY(c.features.isEmpty());
        QCOMPARE(c.rateUnits, QStringList({"pps", "bursts_per_sec"}));
        QCOMPARE(c.transmitModes, QStringList({"sequential", "interleaved"}));
        QCOMPARE(c.lengthModes, QStringList({"fixed", "increment", "decrement",
                                             "random", "imix"}));
        QCOMPARE(c.fieldModifiers,
                 QStringList({"increment", "decrement", "random"}));
        QCOMPARE(c.signatures, QStringList({"guid", "ttag"}));
        QCOMPARE(c.protocols.size(), 30);
        QCOMPARE(QSet<int>(c.protocols.begin(), c.protocols.end()).size(), 30);
        for (int protocol : c.protocols)
            QVERIFY2(OstProto::Protocol::k_IsValid(protocol),
                     qPrintable(QString::number(protocol)));
        QCOMPARE(c.minFrameBytes, 5);
        QCOMPARE(c.maxFrameBytes, 16388);
        QCOMPARE(c.maxPorts, 0);
        QCOMPARE(c.timestampSource, "software");
        QVERIFY(c.timestampResolutionNs == 1000);
        QVERIFY(!c.timestampAccuracyKnown);
    }

    void portCapabilities_data()
    {
        QTest::addColumn<QList<quint32>>("ids");
        QTest::addColumn<QByteArrayList>("manifests"); // null: none
        QTest::addColumn<bool>("read");

        const QByteArray other = manifest(otherCapabilities());
        const QByteArray legacy = manifest(legacyCapabilities());
        const QByteArray padding(kMaxManifestBytes - other.size(), ' ');

        QTest::newRow("present")
            << QList<quint32>{2, 3} << QByteArrayList{legacy, other} << true;
        QTest::newRow("absent")
            << QList<quint32>{2} << QByteArrayList{other} << false;
        QTest::newRow("no manifest")
            << QList<quint32>{3} << QByteArrayList{QByteArray()} << false;
        QTest::newRow("broken JSON")
            << QList<quint32>{3} << QByteArrayList{"{\"engine_id\":"} << false;
        QTest::newRow("not an object")
            << QList<quint32>{3} << QByteArrayList{"[1]"} << false;
        QTest::newRow("a key missing")
            << QList<quint32>{3} << QByteArrayList{"{}"} << false;
        QTest::newRow("64 KiB")
            << QList<quint32>{3} << QByteArrayList{other + padding} << true;
        QTest::newRow("over 64 KiB")
            << QList<quint32>{3} << QByteArrayList{other + padding + ' '}
            << false;
        QTest::newRow("twice: the first one")
            << QList<quint32>{3, 3} << QByteArrayList{other, legacy} << true;
    }

    void portCapabilities()
    {
        QFETCH(QList<quint32>, ids);
        QFETCH(QByteArrayList, manifests);
        QFETCH(bool, read);
        OstProto::PortCapabilitiesList list;
        for (int i = 0; i < ids.size(); i++) {
            OstProto::PortCapabilities *port = list.add_port_capabilities();
            port->mutable_port_id()->set_id(ids.at(i));
            if (!manifests.at(i).isNull())
                port->set_manifest_json(manifests.at(i).toStdString());
        }

        QString warning = "of before";
        const EngineCapabilities caps = ::portCapabilities(list, 3, &warning);

        QVERIFY(caps == (read ? otherCapabilities() : legacyCapabilities()));
        QVERIFY2(warning.isEmpty() == read, qPrintable(warning));
    }

    void validateAcceptsWhat130Does()
    {
        const EngineCapabilities caps = legacyCapabilities();
        OstProto::StreamConfigList list;
        list.mutable_port_id()->set_id(0);
        for (const char *mode : {"e_fl_fixed", "e_fl_inc", "e_fl_dec",
                                 "e_fl_random", "e_fl_imix"})
            addStream(list, QString("core { is_enabled: true len_mode: %1 }")
                                .arg(mode));
        for (const char *mode : {"kIncrement", "kDecrement", "kRandom"})
            addStream(list, QString("core { is_enabled: true } protocol { "
                                    "protocol_id { id: 100 } "
                                    "variable_field { mode: %1 } }")
                                .arg(mode));
        QString all = "core { is_enabled: true } "
                      "control { next: e_nw_goto_id }";
        for (int protocol : caps.protocols) // the signature among them
            all += QString(" protocol { protocol_id { id: %1 } }")
                       .arg(protocol);
        addStream(list, all);
        addStream(list, "core { is_enabled: true frame_len: 46 }");
        addStream(list, "protocol { protocol_id { id: 105 } "
                        "[OstProto.sign] { sequence_numbers: false } }");

        QCOMPARE(validateStreams(caps, list).size(), 0);
    }

    void validateFlags_data()
    {
        QTest::addColumn<QString>("lacks");
        QTest::addColumn<QString>("stream");
        QTest::addColumn<QString>("code");  // empty: no issue
        QTest::addColumn<QString>("field");

        const QString unsupported = "unsupported_feature";
        const QString range = "out_of_range";
        const QString on = "core { is_enabled: true ";

        QTest::newRow("length mode")
            << "length imix" << on + "len_mode: e_fl_imix }" << unsupported
            << "stream[0].core.len_mode";
        QTest::newRow("modifier")
            << "modifier random"
            << on + "} protocol { protocol_id { id: 100 } "
                    "variable_field { mode: kRandom } }"
            << unsupported << "stream[0].protocol[0].variable_field[0].mode";
        QTest::newRow("signature")
            << "signature guid"
            << on + "} protocol { protocol_id { id: 100 } } "
                    "protocol { protocol_id { id: 105 } }"
            << unsupported << "stream[0].protocol[1].protocol_id";
        QTest::newRow("protocol")
            << "protocol 500"
            << on + "} protocol { protocol_id { id: 100 } } "
                    "protocol { protocol_id { id: 500 } }"
            << unsupported << "stream[0].protocol[1].protocol_id";
        QTest::newRow("16388") << "" << on + "frame_len: 16388 }" << "" << "";
        QTest::newRow("16389")
            << "" << on + "frame_len: 16389 }" << range
            << "stream[0].core.frame_len";
        QTest::newRow("5") << "" << on + "frame_len: 5 }" << "" << "";
        QTest::newRow("4")
            << "" << on + "frame_len: 4 }" << range
            << "stream[0].core.frame_len";
        QTest::newRow("largest uint32")
            << "" << on + "frame_len: 4294967295 }" << range
            << "stream[0].core.frame_len";
        QTest::newRow("maximum of a variable mode")
            << "" << on + "len_mode: e_fl_inc frame_len_max: 16389 }" << range
            << "stream[0].core.frame_len_max";
        QTest::newRow("minimum of a variable mode")
            << "" << on + "len_mode: e_fl_dec frame_len_min: 4 }" << range
            << "stream[0].core.frame_len_min";
        QTest::newRow("frame_len in a variable mode")
            << "" << on + "len_mode: e_fl_random frame_len: 4 }" << "" << "";
        QTest::newRow("imix over the maximum")
            << "maximum 1000" << on + "len_mode: e_fl_imix }" << range
            << "stream[0].core.len_mode";
        QTest::newRow("unknown limits")
            << "limits" << on + "frame_len: 20000 }" << "" << "";
        QTest::newRow("disabled: range")
            << "" << "core { frame_len: 20000 }" << "" << "";
        QTest::newRow("disabled: unsupported")
            << "length imix" << "core { len_mode: e_fl_imix }" << unsupported
            << "stream[0].core.len_mode";
    }

    void validateFlags()
    {
        QFETCH(QString, lacks);
        QFETCH(QString, stream);
        QFETCH(QString, code);
        QFETCH(QString, field);

        EngineCapabilities caps = legacyCapabilities();
        const QString what = lacks.section(' ', 0, 0);
        const QString name = lacks.section(' ', 1);
        if (what == "length")
            QCOMPARE(caps.lengthModes.removeAll(name), 1);
        else if (what == "modifier")
            QCOMPARE(caps.fieldModifiers.removeAll(name), 1);
        else if (what == "signature")
            QCOMPARE(caps.signatures.removeAll(name), 1);
        else if (what == "protocol")
            QCOMPARE(caps.protocols.removeAll(name.toInt()), 1);
        else if (what == "maximum")
            caps.maxFrameBytes = name.toInt();
        else if (what == "limits")
            caps.minFrameBytes = caps.maxFrameBytes = 0;

        OstProto::StreamConfigList list;
        list.mutable_port_id()->set_id(0);
        addStream(list, stream);
        const QList<ValidationIssue> issues = validateStreams(caps, list);

        if (code.isEmpty()) {
            QCOMPARE(issues.size(), 0);
            return;
        }
        QCOMPARE(issues.size(), 1);
        QCOMPARE(issues.at(0).code, code);
        QCOMPARE(issues.at(0).field, field);
        QVERIFY(!issues.at(0).reason.isEmpty());
        QVERIFY(!issues.at(0).recommendation.isEmpty());
    }

    void legacyAgentRejectsNewFeatures_data()
    {
        QTest::addColumn<QString>("stream");
        QTest::addColumn<QString>("field");

        const QString on = "core { is_enabled: true ";
        const QString vf = on + "} protocol { protocol_id { id: 100 } "
                                "variable_field { ";
        QTest::newRow("length list")
            << on + "len_mode: e_fl_list length_list { length: 64 } }"
            << "stream[0].core.len_mode";
        QTest::newRow("value list")
            << vf + "mode: kList list_values: 1 } }"
            << "stream[0].protocol[0].variable_field[0].mode";
        QTest::newRow("repeat")
            << vf + "repeat: 2 } }"
            << "stream[0].protocol[0].variable_field[0].repeat";
        QTest::newRow("seed 0")
            << on + "random_seed: 0 }" << "stream[0].core.random_seed";
        QTest::newRow("sequence numbers")
            << on + "} protocol { protocol_id { id: 100 } } "
                    "protocol { protocol_id { id: 105 } [OstProto.sign] { "
                    "sequence_numbers: true } }"
            << "stream[0].protocol[1].sequence_numbers";
    }

    void legacyAgentRejectsNewFeatures()
    {
        QFETCH(QString, stream);
        QFETCH(QString, field);
        OstProto::StreamConfigList list;
        list.mutable_port_id()->set_id(0);
        addStream(list, stream);

        const EngineCapabilities legacy = legacyCapabilities();
        const QList<ValidationIssue> issues = validateStreams(legacy, list);
        QCOMPARE(issues.size(), 1);
        QCOMPARE(issues.at(0).code, "unsupported_feature");
        QCOMPARE(issues.at(0).field, field);
        QCOMPARE(refusedStreams(legacy, list).size(), 1);
        QCOMPARE(validateStreams(pcapCapabilities(), list).size(), 0);
    }

    void unknownAlgorithmIsRefused()
    {
        OstProto::StreamConfigList list;
        list.mutable_port_id()->set_id(0);
        addStream(list, "core { random_seed: 1 random_algorithm: 2 }");

        const QList<ValidationIssue> issues =
            refusedStreams(pcapCapabilities(), list);

        QCOMPARE(issues.size(), 1);
        QCOMPARE(issues.at(0).code, "unsupported_feature");
        QCOMPARE(issues.at(0).field, "stream[0].core.random_algorithm");
    }

    void badNewFeaturesAreInvalid()
    {
        OstProto::StreamConfigList list;
        list.mutable_port_id()->set_id(0);
        addStream(list, "core { len_mode: e_fl_list }");
        addStream(list, "protocol { protocol_id { id: 100 } "
                        "variable_field { mode: kList } }");

        const QList<ValidationIssue> issues =
            refusedStreams(pcapCapabilities(), list);

        QCOMPARE(issues.size(), 2);
        QCOMPARE(issues.at(0).code, "invalid_value");
        QCOMPARE(issues.at(0).field, "stream[0].core.length_list");
        QCOMPARE(issues.at(1).code, "invalid_value");
        QCOMPARE(issues.at(1).field,
                 "stream[1].protocol[0].variable_field[0].list_values");
    }

    void listLengthsOutOfRange()
    {
        OstProto::StreamConfigList list;
        list.mutable_port_id()->set_id(0);
        addStream(list, "core { is_enabled: true len_mode: e_fl_list "
                        "length_list { length: 4 } length_list { length: 64 } "
                        "length_list { length: 20000 } }");

        const QList<ValidationIssue> issues =
            validateStreams(pcapCapabilities(), list);

        QCOMPARE(issues.size(), 2);
        QCOMPARE(issues.at(0).code, "out_of_range");
        QCOMPARE(issues.at(0).field, "stream[0].core.length_list[0].length");
        QCOMPARE(issues.at(1).field, "stream[0].core.length_list[2].length");
        QCOMPARE(refusedStreams(pcapCapabilities(), list).size(), 0);
    }

    // Lengths out of range do not count, nor do they hide what comes after
    // the first kMaxValidationIssues of them
    void refusedStreamsLeavesLengthsOut()
    {
        OstProto::StreamConfigList list;
        list.mutable_port_id()->set_id(0);
        for (int i = 0; i < kMaxValidationIssues + 1; i++)
            addStream(list, "core { is_enabled: true frame_len: 20000 }");
        addStream(list, "core { is_enabled: true random_seed: 1 }");

        const QList<ValidationIssue> issues =
            refusedStreams(legacyCapabilities(), list);

        QCOMPARE(issues.size(), 1);
        QCOMPARE(issues.at(0).field,
                 QString("stream[%1].core.random_seed")
                     .arg(kMaxValidationIssues + 1));
    }

    void pcapManifestHasTheNewNames()
    {
        const EngineCapabilities pcap = pcapCapabilities();
        QVERIFY(pcap.lengthModes.contains("list"));
        QVERIFY(pcap.fieldModifiers.contains("list"));
        QCOMPARE(pcap.features,
                 QStringList({"exact_interleaved_rates", "repeat", "seed"}));
        QVERIFY(!legacyCapabilities().features.contains(
            "exact_interleaved_rates"));
        QCOMPARE(pcap.signatures,
                 QStringList({"guid", "ttag", "sequence"}));
        QVERIFY(!legacyCapabilities().lengthModes.contains("list"));

        QString error;
        const auto read = EngineCapabilities::fromJson(pcap.toJson(), &error);
        QVERIFY2(read, qPrintable(error));
        QVERIFY(*read == pcap);
    }

    void issuesAreBounded()
    {
        OstProto::StreamConfigList list;
        list.mutable_port_id()->set_id(0);
        for (int i = 0; i < 1000; i++)
            addStream(list, "protocol { protocol_id { id: 9999 } }");

        const QList<ValidationIssue> issues =
            validateStreams(legacyCapabilities(), list);

        QCOMPARE(issues.size(), kMaxValidationIssues);
        QCOMPARE(issues.at(3).field, "stream[3].protocol[0].protocol_id");
    }

    void lifecycle_data()
    {
        QTest::addColumn<int>("from");
        QTest::addColumn<int>("to");
        QTest::addColumn<bool>("legal");

        const char *names[] = {"Draft", "Validating", "Preparing", "Running",
                               "Stopping", "Completed", "Failed", "Cancelled"};
        // The table of ADR-0005, decision 7
        const QStringList table[] = {
            {"Validating", "Cancelled"},
            {"Preparing", "Failed", "Cancelled"},
            {"Running", "Failed", "Cancelled"},
            {"Stopping", "Completed", "Failed", "Cancelled"},
            {"Completed", "Failed", "Cancelled"},
            {}, {}, {}};
        for (int from = 0; from < 8; from++)
            for (int to = 0; to < 8; to++)
                QTest::addRow("%s to %s", names[from], names[to])
                    << from << to << table[from].contains(names[to]);
    }

    void lifecycle()
    {
        QFETCH(int, from);
        QFETCH(int, to);
        QFETCH(bool, legal);
        using S = JobState;
        const QList<S> paths[] = {
            {},
            {S::Validating},
            {S::Validating, S::Preparing},
            {S::Validating, S::Preparing, S::Running},
            {S::Validating, S::Preparing, S::Running, S::Stopping},
            {S::Validating, S::Preparing, S::Running, S::Completed},
            {S::Validating, S::Failed},
            {S::Cancelled}};

        JobLifecycle job;
        QCOMPARE(int(job.state()), int(S::Draft));
        for (S step : paths[from])
            QVERIFY(job.moveTo(step, "before"));
        QCOMPARE(int(job.state()), from);
        const QString reason = job.reason();

        QCOMPARE(job.moveTo(S(to), "cause"), legal);

        QCOMPARE(int(job.state()), legal ? to : from);
        QCOMPARE(job.reason(), legal ? QString("cause") : reason);
    }
};

QTEST_GUILESS_MAIN(TestEngineCapabilities)
#include "tst_enginecapabilities.moc"
