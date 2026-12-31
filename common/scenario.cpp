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

#include "scenario.h"

#include "astfprofile.h"
#include "packet.h"
#include "streamrandom.h"

#include <google/protobuf/util/json_util.h>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <limits>

namespace {

const char kFormat[] = "ostinato-scenario";
const qsizetype kMaxIssueText = 200; // nothing of the document goes whole
// In the order of ScenarioRate::Unit and of OstProto::TransmitMode
const char *const kUnits[] = {"pps", "bps_l1", "bps_l2", "line_percent"};
const char *const kModes[] = {"sequential", "interleaved"};

void add(QList<ValidationIssue> *issues, const char *code,
         const QString &field, const QString &reason,
         const QString &recommendation)
{
    if (issues->size() < kMaxValidationIssues)
        issues->append({code, field.left(kMaxIssueText),
                        reason.left(kMaxIssueText), recommendation});
}

// 'at' is the path of the object, empty or with its '.'
void checkKeys(const QJsonObject &object, const QString &at,
               const QStringList &known, QList<ValidationIssue> *issues)
{
    for (auto it = object.begin(); it != object.end(); ++it)
        if (!known.contains(it.key()))
            add(issues, "unknown_key", at + it.key(),
                "the format has no such key", "remove it");
}

// The member if it is of the type, undefined otherwise
QJsonValue member(const QJsonObject &object, const QString &at,
                  const char *key, QJsonValue::Type type, bool required,
                  QList<ValidationIssue> *issues)
{
    const QJsonValue value = object.value(QLatin1String(key));
    if (value.type() == type)
        return value;
    if (!value.isUndefined())
        add(issues, "invalid_value", at + key, "a value of another type",
            "see the format of the document");
    else if (required)
        add(issues, "missing_field", at + key, "the field is required",
            "add it");
    return QJsonValue(QJsonValue::Undefined);
}

// A required list with something in it, and at most 'max' elements
QJsonArray list(const QJsonObject &object, const QString &at, const char *key,
                int max, QList<ValidationIssue> *issues)
{
    const QJsonValue value =
        member(object, at, key, QJsonValue::Array, true, issues);
    const QJsonArray array = value.toArray();
    if (value.isArray() && array.isEmpty())
        add(issues, "missing_field", at + key, "the list is empty",
            "add an element");
    if (array.size() <= max)
        return array;
    add(issues, "too_large", at + key,
        QStringLiteral("more than %1 elements").arg(max), "split the list");
    return QJsonArray();
}

// QJsonDocument rounds the integers from 2^63 on
bool hasRoundedInteger(const QJsonValue &value)
{
    if (value.isDouble())
        return std::abs(value.toDouble()) >= 9223372036854775807.0;
    if (value.isArray()) {
        for (const QJsonValue &element : value.toArray())
            if (hasRoundedInteger(element))
                return true;
    }
    const QJsonObject object = value.toObject();
    for (auto it = object.begin(); it != object.end(); ++it)
        if (hasRoundedInteger(it.value()))
            return true;
    return false;
}

// The JSON of protobuf of a message; 'code' and 'see' are what one that cannot
// be read gets
bool readMessage(const QJsonObject &object, const QString &at,
                 const char *code, const char *see,
                 google::protobuf::Message *message,
                 QList<ValidationIssue> *issues)
{
    if (hasRoundedInteger(object)) {
        add(issues, "invalid_value", at, "an integer of 2^63 or more",
            "write it as a text, between quotes");
        return false;
    }
    const auto status = google::protobuf::util::JsonStringToMessage(
        QJsonDocument(object).toJson(QJsonDocument::Compact).toStdString(),
        message);
    if (!status.ok()) {
        // The positions are in the piece given to protobuf, not in the file.
        // simplified(): protobuf varies the spaces of its messages on purpose
        static const QRegularExpression position(
            ",? near \\d+:\\d+| \\(offset \\d+\\)");
        add(issues, code, at,
            QString::fromUtf8(status.message().data(),
                              qsizetype(status.message().size()))
                .simplified()
                .remove(position),
            see);
        return false;
    }
    return true;
}

void readStream(const QJsonObject &object, const QString &at,
                OstProto::Stream *stream, QList<ValidationIssue> *issues)
{
    if (!readMessage(object, at, "invalid_stream",
                     "see the fields of OstProto::Stream", stream, issues))
        return;
    if (!stream->IsInitialized()) { // protobuf lets a required field pass
        const QString missing =
            QString::fromStdString(stream->InitializationErrorString())
                .section(',', 0, 0);
        add(issues, "missing_field", at + '.' + missing,
            "the field is required", "add it");
        return;
    }
    // An unknown enum number is put aside, the field left at its default
    OstProto::Stream known(*stream);
    known.DiscardUnknownFields();
    if (known.ByteSizeLong() != stream->ByteSizeLong())
        add(issues, "invalid_stream", at, "a value protobuf does not know",
            "see the fields of OstProto::Stream");
}

ScenarioStream readEntry(const QJsonObject &object, const QString &at,
                         QList<ValidationIssue> *issues)
{
    ScenarioStream entry;
    checkKeys(object, at, {"stream", "rate", "duration_sec"}, issues);
    const QJsonValue stream = member(object, at, "stream", QJsonValue::Object,
                                     true, issues);
    if (stream.isObject())
        readStream(stream.toObject(), at + "stream", &entry.stream, issues);

    const QJsonValue rate = member(object, at, "rate", QJsonValue::Object,
                                   false, issues);
    if (rate.isObject()) {
        const QString in = at + "rate.";
        const QJsonObject members = rate.toObject();
        checkKeys(members, in, {"value", "unit"}, issues);
        const QJsonValue value = member(members, in, "value",
                                        QJsonValue::Double, true, issues);
        const QJsonValue unit = member(members, in, "unit",
                                       QJsonValue::String, true, issues);
        int u = 0;
        while (u < 4 && unit.toString() != QLatin1String(kUnits[u]))
            u++;
        if (unit.isString() && u == 4)
            add(issues, "invalid_value", in + "unit", "not a rate unit",
                "use pps, bps_l1, bps_l2 or line_percent");
        else
            entry.rate = ScenarioRate{value.toDouble(),
                                      ScenarioRate::Unit(u % 4)};
    }

    const QJsonValue duration = member(object, at, "duration_sec",
                                       QJsonValue::Double, false, issues);
    if (duration.isDouble())
        entry.durationSec = duration.toDouble();
    return entry;
}

ScenarioPort readPort(const QJsonObject &object, const QString &at,
                      QList<ValidationIssue> *issues)
{
    ScenarioPort port;
    // With it the port has no streams, nor anything that is of them
    const bool astf = object.contains("astf");
    checkKeys(object, at,
              astf ? QStringList{"agent", "port", "astf"}
                   : QStringList{"agent", "port", "transmit_mode",
                                 "exact_rates", "streams", "stream_stats"},
              issues);
    const QJsonValue agent = member(object, at, "agent", QJsonValue::String,
                                    true, issues);
    port.agent = normalizedAgent(agent.toString());
    if (agent.isString() && port.agent.isEmpty())
        add(issues, "invalid_value", at + "agent", "not an address",
            "use host or host:port");
    const QJsonValue name = member(object, at, "port", QJsonValue::String,
                                   true, issues);
    port.port = name.toString();
    if (name.isString() && port.port.isEmpty())
        add(issues, "invalid_value", at + "port", "an empty text",
            "use the id or the name of the port");
    if (astf) {
        const QJsonValue profile = member(object, at, "astf",
                                          QJsonValue::Object, true, issues);
        port.astf.emplace();
        if (profile.isObject())
            readMessage(profile.toObject(), at + "astf", "invalid_value",
                        "see the fields of OstProto::AstfProfile", &*port.astf,
                        issues);
        return port;
    }
    const QJsonValue mode = member(object, at, "transmit_mode",
                                   QJsonValue::String, false, issues);
    if (mode.toString() == QLatin1String(kModes[1]))
        port.mode = OstProto::kInterleavedTransmit;
    else if (mode.isString() && mode.toString() != QLatin1String(kModes[0]))
        add(issues, "invalid_value", at + "transmit_mode",
            "not a transmit mode", "use sequential or interleaved");
    port.exactRates = member(object, at, "exact_rates", QJsonValue::Bool,
                             false, issues).toBool();
    if (object.contains("exact_rates")
            && port.mode != OstProto::kInterleavedTransmit)
        add(issues, "invalid_value", at + "exact_rates",
            "only an interleaved port has it", "remove it");

    port.streamStats = member(object, at, "stream_stats", QJsonValue::Bool,
                              false, issues).toBool();
    // A port that only receives has no streams, or an empty list of them
    const QJsonValue given = object.value("streams");
    const bool receives = port.streamStats
        && (given.isUndefined()
            || (given.isArray() && given.toArray().isEmpty()));
    if (receives && object.contains("transmit_mode"))
        add(issues, "invalid_value", at + "transmit_mode",
            "the port sends nothing", "remove it");
    const QJsonArray streams = receives
        ? QJsonArray()
        : list(object, at, "streams", kMaxScenarioStreams, issues);
    for (qsizetype i = 0; i < streams.size(); i++) {
        const QString in = at + QStringLiteral("streams[%1]").arg(i);
        if (streams.at(i).isObject())
            port.streams.append(
                readEntry(streams.at(i).toObject(), in + '.', issues));
        else
            add(issues, "invalid_value", in, "not an object",
                "see the format of the document");
    }
    return port;
}

// An integer from 0 to 2^63-1, or a decimal text up to 2^64-1
std::optional<quint64> readSeed(const QJsonValue &value)
{
    if (value.isDouble()) {
        const qint64 number = value.toInteger(-1); // -1 also if not exact
        if (number >= 0)
            return quint64(number);
    } else if (value.isString()) {
        // toULongLong() alone takes spaces and a sign
        static const QRegularExpression digits("\\A[0-9]+\\z");
        bool ok = false;
        const quint64 number = value.toString().toULongLong(&ok);
        if (ok && digits.match(value.toString()).hasMatch())
            return number;
    }
    return std::nullopt;
}

// Applies 'rate' and 'duration_sec' to the stream. Without a speed (a check of
// the document alone) a line_percent rate is only checked, not applied
void applyEntry(const ScenarioStream &entry, bool interleaved,
                std::optional<double> speedMbps, const QString &at,
                OstProto::Stream *stream, QList<ValidationIssue> *issues)
{
    const OstProto::StreamControl &control = stream->control();
    const bool bursts = control.unit() == OstProto::StreamControl::e_su_bursts;
    const auto notARate = [&](const char *field, double value) {
        if (value >= 0 && std::isfinite(value))
            return false;
        add(issues, "invalid_value", at + "stream.control." + field,
            "not a rate", "use 0 (top speed) or more");
        return true;
    };
    if (notARate("packets_per_sec", control.packets_per_sec())
            || notARate("bursts_per_sec", control.bursts_per_sec()))
        return;

    if (entry.durationSec) {
        const QString field = at + "duration_sec";
        if (!(*entry.durationSec > 0) || !std::isfinite(*entry.durationSec)) {
            add(issues, "invalid_value", field, "not a duration",
                "use more than 0 seconds");
            return;
        }
        if (control.mode() == OstProto::StreamControl::e_sm_continuous) {
            add(issues, "invalid_value", field,
                "a continuous stream has no count",
                "remove the duration, or use the mode e_sm_fixed");
            return;
        }
        if (interleaved) {
            add(issues, "unsupported_feature", field,
                "an interleaved port does not stop at a count",
                "remove the duration, or use the sequential mode");
            return;
        }
    }

    if (entry.rate) {
        const QString field = at + "rate.value";
        const double value = entry.rate->value;
        const bool line = entry.rate->unit == ScenarioRate::LinePercent;
        if (!(value > 0) || !std::isfinite(value) || (line && value > 100)) {
            add(issues, "invalid_value", field, "not a rate",
                "use more than 0, and at most 100 for line_percent");
            return;
        }
        if (line && !speedMbps)
            return;
        if (line && !(*speedMbps > 0)) {
            add(issues, "out_of_range", field,
                "the speed of the port is not known",
                "use pps, bps_l1 or bps_l2");
            return;
        }
        const double bytes = averageFrameLen(stream->core());
        double pps = value;
        if (entry.rate->unit == ScenarioRate::BpsL2)
            pps = value / (8 * bytes);
        else if (entry.rate->unit == ScenarioRate::BpsL1)
            pps = value / (8 * (bytes + Packet::kEthOverhead));
        else if (line)
            pps = value / 100 * *speedMbps * 1e6
                / (8 * (bytes + Packet::kEthOverhead));
        if (!(pps > 0) || !std::isfinite(pps)) {
            add(issues, "out_of_range", field,
                "no packet rate comes out of it", "check the frame length");
            return;
        }
        if (!bursts) {
            stream->mutable_control()->set_packets_per_sec(pps);
        } else if (control.packets_per_burst()) {
            const double perBurst = control.packets_per_burst();
            stream->mutable_control()->set_bursts_per_sec(pps / perBurst);
        } else {
            add(issues, "invalid_value",
                at + "stream.control.packets_per_burst", "bursts of no packet",
                "use 1 or more");
            return;
        }
    }

    if (!entry.durationSec)
        return;
    const double rate = bursts ? stream->control().bursts_per_sec()
                               : stream->control().packets_per_sec();
    const QString field = at + "duration_sec";
    if (rate == 0) {
        add(issues, "invalid_value", field, "at top speed there is no count",
            "give the stream a rate");
        return;
    }
    const double count = std::round(rate * *entry.durationSec);
    if (!(count >= 1 && count <= 4294967295.0)) {
        add(issues, "out_of_range", field,
            "rate and duration do not give a count from 1 to 2^32 - 1",
            "change the duration or the rate");
        return;
    }
    if (bursts)
        stream->mutable_control()->set_num_bursts(quint32(count));
    else
        stream->mutable_control()->set_num_packets(quint32(count));
}

} // namespace

// FCS included. Not StreamBase::frameLenAvg(): it rounds to an integer
double averageFrameLen(const OstProto::StreamCore &core)
{
    switch (core.len_mode()) {
    case OstProto::StreamCore::e_fl_fixed:
        return core.frame_len();
    case OstProto::StreamCore::e_fl_imix: // 64, 594 and 1518 as 7:4:1
        return (7 * 64 + 4 * 594 + 1518) / 12.0;
    case OstProto::StreamCore::e_fl_list: {
        if (!lengthListProblem(core).isEmpty())
            return 64; // as StreamBase::frameLen() with such a list
        double bytes = 0, weights = 0;
        for (const OstProto::LengthEntry &entry : core.length_list()) {
            bytes += double(entry.length()) * entry.weight();
            weights += entry.weight();
        }
        return bytes / weights;
    }
    default:
        if (core.frame_len_min() > core.frame_len_max())
            return core.frame_len_min();
        return (double(core.frame_len_min()) + core.frame_len_max()) / 2;
    }
}

// As AbstractPort::updatePacketListSequential() and ...Interleaved()
std::optional<double> targetPps(const OstProto::StreamConfigList &streams,
                                OstProto::TransmitMode mode)
{
    const bool interleaved = mode == OstProto::kInterleavedTransmit;
    double sum = 0, packets = 0, seconds = 0;
    for (const OstProto::Stream &stream : streams.stream()) {
        if (!stream.core().is_enabled())
            continue;
        const OstProto::StreamControl &control = stream.control();
        const bool bursts =
            control.unit() == OstProto::StreamControl::e_su_bursts;
        const double perBurst = bursts ? control.packets_per_burst() : 1;
        const double pps = perBurst * (bursts ? control.bursts_per_sec()
                                              : control.packets_per_sec());
        if (!(pps > 0)) // top speed
            return std::nullopt;
        sum += pps;
        if (interleaved)
            continue;
        const double count = perBurst * (bursts ? control.num_bursts()
                                                : control.num_packets());
        packets += count;
        seconds += count / pps;
        // A stop, or back to the first one: the rate of one turn
        if (control.next() != OstProto::StreamControl::e_nw_goto_next)
            break;
    }
    if (interleaved)
        return sum > 0 ? std::optional<double>(sum) : std::nullopt;
    return seconds > 0 ? std::optional<double>(packets / seconds)
                       : std::nullopt;
}

bool parseAgentAddress(const QString &text, QString *host, quint16 *port)
{
    static const QRegularExpression pattern(QRegularExpression::anchoredPattern(
        "(?:\\[([^\\[\\]]+)\\]|([^\\[\\]:/]+))(?::([0-9]{1,5}))?"));
    const QRegularExpressionMatch match = pattern.match(text);
    if (!match.hasMatch())
        return false;
    *host = match.captured(1) + match.captured(2);
    if (match.hasCaptured(3)) {
        const uint number = match.captured(3).toUInt();
        if (number == 0 || number > 65535)
            return false;
        *port = quint16(number);
    }
    return true;
}

QString normalizedAgent(const QString &text)
{
    QString host;
    quint16 port = 7878;
    if (!parseAgentAddress(text, &host, &port))
        return QString();
    const qsizetype scope = host.indexOf('%');
    host = host.left(scope).toLower() + (scope < 0 ? "" : host.mid(scope));
    if (host.contains(':'))
        host = '[' + host + ']';
    return host + ':' + QString::number(port);
}

std::optional<Scenario> scenarioFromJson(const QByteArray &json,
                                         QList<ValidationIssue> *issues)
{
    if (json.size() > kMaxScenarioBytes) {
        add(issues, "too_large", QString(), "the document is over 16 MiB",
            "split it");
        return std::nullopt;
    }
    QJsonParseError parse;
    const QJsonDocument doc = QJsonDocument::fromJson(json, &parse);
    if (!doc.isObject()) {
        add(issues, "invalid_json", QString(),
            parse.error == QJsonParseError::NoError
                ? QStringLiteral("the document is not a JSON object")
                : QStringLiteral("%1 at byte %2")
                      .arg(parse.errorString()).arg(parse.offset),
            "give a JSON object");
        return std::nullopt;
    }
    const QJsonObject root = doc.object();

    // Another format or a newer version: its keys are not looked at
    const QJsonValue format = member(root, QString(), "format",
                                     QJsonValue::String, true, issues);
    if (format.isString() && format.toString() != QLatin1String(kFormat))
        add(issues, "invalid_value", "format", "another format",
            QStringLiteral("use %1").arg(QLatin1String(kFormat)));
    if (!issues->isEmpty())
        return std::nullopt;
    const QJsonValue version = member(root, QString(), "version",
                                      QJsonValue::Double, true, issues);
    if (version.toInteger(0) > 1)
        add(issues, "unsupported_version", "version",
            "only version 1 is supported", "use a newer Ostinato");
    else if (version.isDouble() && version.toInteger(0) != 1)
        add(issues, "invalid_value", "version", "not a version", "use 1");
    if (!issues->isEmpty())
        return std::nullopt;

    checkKeys(root, QString(), {"format", "version", "seed", "ports"}, issues);
    Scenario scenario;
    if (root.contains("seed")) {
        scenario.seed = readSeed(root.value("seed"));
        if (!scenario.seed)
            add(issues, "invalid_value", "seed", "not a seed",
                "use an integer from 0 to 2^63-1, or a decimal text up to "
                "2^64-1");
    }
    const QJsonArray ports =
        list(root, QString(), "ports", kMaxScenarioPorts, issues);
    for (qsizetype p = 0; p < ports.size(); p++) {
        const QString at = QStringLiteral("ports[%1]").arg(p);
        if (ports.at(p).isObject())
            scenario.ports.append(
                readPort(ports.at(p).toObject(), at + '.', issues));
        else
            add(issues, "invalid_value", at, "not an object",
                "see the format of the document");
    }
    // Only of a document that was read whole: the indexes are its own
    if (issues->isEmpty())
        *issues = validateScenario(scenario);
    if (!issues->isEmpty())
        return std::nullopt;
    return scenario;
}

QByteArray scenarioToJson(const Scenario &scenario)
{
    google::protobuf::util::JsonPrintOptions options;
    options.preserve_proto_field_names = true;
    const auto toJson = [&options](const google::protobuf::Message &message)
        -> std::optional<QJsonObject> {
        std::string text;
        if (!google::protobuf::util::MessageToJsonString(message, &text,
                                                         options).ok())
            return std::nullopt;
        return QJsonDocument::fromJson(QByteArray::fromStdString(text))
            .object();
    };
    QJsonArray ports;
    for (const ScenarioPort &port : scenario.ports) {
        if (port.astf) {
            const auto profile = toJson(*port.astf);
            if (!profile)
                return QByteArray();
            ports.append(QJsonObject{{"agent", port.agent},
                                     {"port", port.port},
                                     {"astf", *profile}});
            continue;
        }
        QJsonArray streams;
        for (const ScenarioStream &entry : port.streams) {
            const auto stream = toJson(entry.stream);
            if (!stream)
                return QByteArray();
            QJsonObject object{{"stream", *stream}};
            if (entry.rate)
                object["rate"] = QJsonObject{
                    {"value", entry.rate->value},
                    {"unit", QLatin1String(kUnits[entry.rate->unit])}};
            if (entry.durationSec)
                object["duration_sec"] = *entry.durationSec;
            streams.append(object);
        }
        QJsonObject object{{"agent", port.agent}, {"port", port.port}};
        if (port.streamStats)
            object["stream_stats"] = true;
        if (!port.receiveOnly()) {
            object["transmit_mode"] = QLatin1String(kModes[port.mode]);
            if (port.exactRates)
                object["exact_rates"] = true;
            object["streams"] = streams;
        }
        ports.append(object);
    }
    QJsonObject root{{"format", QLatin1String(kFormat)},
                     {"version", scenario.version},
                     {"ports", ports}};
    if (scenario.seed) // a JSON integer of 2^63 or more would be rounded
        root["seed"] =
            *scenario.seed <= quint64(std::numeric_limits<qint64>::max())
                ? QJsonValue(qint64(*scenario.seed))
                : QJsonValue(QString::number(*scenario.seed));
    return QJsonDocument(root).toJson();
}

QList<ValidationIssue> validateScenario(const Scenario &scenario)
{
    QList<ValidationIssue> issues;
    QSet<QString> ports;
    const EngineCapabilities engine = pcapCapabilities();
    for (qsizetype p = 0; p < scenario.ports.size(); p++) {
        const ScenarioPort &port = scenario.ports.at(p);
        const QString at = QStringLiteral("ports[%1].").arg(p);
        bool isId = false;
        const uint id = port.port.toUInt(&isId);
        const QString key = normalizedAgent(port.agent) + ' '
            + (isId ? '#' + QString::number(id) : port.port);
        if (ports.contains(key))
            add(&issues, "duplicate_port", at + "port",
                "the port is in the document twice", "join its streams");
        ports.insert(key);
        if (port.astf) {
            for (const ValidationIssue &issue : validateAstf(*port.astf))
                add(&issues, "out_of_range", at + "astf." + issue.field,
                    issue.reason, "see the fields of OstProto::AstfProfile");
            continue;
        }

        QSet<quint32> ids;
        bool enabled = false;
        for (qsizetype i = 0; i < port.streams.size(); i++) {
            const ScenarioStream &entry = port.streams.at(i);
            const QString in = at + QStringLiteral("streams[%1].").arg(i);
            const quint32 streamId = entry.stream.stream_id().id();
            if (ids.contains(streamId))
                add(&issues, "duplicate_stream_id",
                    in + "stream.stream_id",
                    "another stream of the port has the id", "change it");
            ids.insert(streamId);
            enabled = enabled || entry.stream.core().is_enabled();
            OstProto::Stream stream = entry.stream;
            applyEntry(entry, port.mode == OstProto::kInterleavedTransmit,
                       std::nullopt, in, &stream, &issues);
            // What no engine can use. One stream at a time: the others of
            // refusedStreams() depend on the drone and would fill its limit
            OstProto::StreamConfigList one;
            *one.add_stream() = entry.stream;
            for (const ValidationIssue &issue : refusedStreams(engine, one))
                if (issue.code == "invalid_value")
                    add(&issues, "invalid_value",
                        in + "stream." + issue.field.section('.', 1),
                        issue.reason, issue.recommendation);
        }
        // is_enabled is false when missing: nobody must think it was sent
        if (!enabled && !port.receiveOnly())
            add(&issues, "invalid_value", at + "streams",
                "no stream of the port is enabled",
                "set core.is_enabled to true");
    }
    if (std::all_of(scenario.ports.cbegin(), scenario.ports.cend(),
                    [](const ScenarioPort &p) { return p.receiveOnly(); }))
        add(&issues, "invalid_value", "ports", "no port of the scenario sends",
            "give a port streams");
    return issues;
}

OstProto::StreamConfigList scenarioStreams(const ScenarioPort &port,
                                           double portSpeedMbps,
                                           QList<ValidationIssue> *issues,
                                           std::optional<quint64> portSeed)
{
    OstProto::StreamConfigList streams;
    for (qsizetype i = 0; i < port.streams.size(); i++) {
        OstProto::Stream *stream = streams.add_stream();
        *stream = port.streams.at(i).stream;
        if (portSeed && !stream->core().has_random_seed())
            stream->mutable_core()->set_random_seed(
                streamSeed(*portSeed, stream->stream_id().id()));
        applyEntry(port.streams.at(i),
                   port.mode == OstProto::kInterleavedTransmit, portSpeedMbps,
                   QStringLiteral("streams[%1].").arg(i), stream, issues);
    }
    return streams;
}
