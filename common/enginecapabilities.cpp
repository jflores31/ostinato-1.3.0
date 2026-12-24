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

#include "enginecapabilities.h"

#include "sign.pb.h"
#include "streamrandom.h"

#include <QJsonArray>
#include <QJsonDocument>

#include <limits>

namespace {

// The value at the last part of 'path' ("limits.max_ports")
QJsonValue member(const QJsonObject &object, const char *path)
{
    const QString key = QString::fromLatin1(path);
    return object.value(key.mid(key.lastIndexOf('.') + 1));
}

// Only the first key that fails is named
void reject(QString *error, const char *path, const char *problem)
{
    if (error->isEmpty())
        *error = QStringLiteral("%1: %2").arg(QLatin1String(path),
                                              QLatin1String(problem));
}

QJsonValue member(const QJsonObject &object, const char *path,
                  QJsonValue::Type type, QString *error)
{
    const QJsonValue value = member(object, path);
    if (value.type() != type)
        reject(error, path, value.isUndefined() ? "missing" : "wrong type");
    return value;
}

QStringList strings(const QJsonObject &object, const char *path,
                    QString *error)
{
    QStringList list;
    const QJsonArray array =
        member(object, path, QJsonValue::Array, error).toArray();
    for (const QJsonValue &value : array) {
        if (!value.isString())
            reject(error, path, "wrong type");
        list.append(value.toString());
    }
    return list;
}

// A whole number above 0 up to 'max', or null, which gives 0
qint64 limit(const QJsonObject &object, const char *path, qint64 max,
             QString *error)
{
    const QJsonValue value = member(object, path);
    if (value.isNull())
        return 0;
    const qint64 number = value.toInteger(0); // 0: no integer at all
    if (number <= 0 || number > max) {
        reject(error, path, "not a positive integer in range, nor null");
        return 0;
    }
    return number;
}

QJsonValue limitValue(qint64 limit)
{
    return limit > 0 ? QJsonValue(limit) : QJsonValue(QJsonValue::Null);
}

} // namespace

QJsonObject EngineCapabilities::toJson() const
{
    QJsonObject flags{{"tx", tx},
                      {"rx", rx},
                      {"stateless_streams", statelessStreams},
                      {"stateful_tcp", statefulTcp},
                      {"programmable", programmable},
                      {"hardware_timestamps", hardwareTimestamps}};
    for (const QString &feature : features)
        flags.insert(feature, true);
    QJsonArray numbers;
    for (int protocol : protocols)
        numbers.append(protocol);

    return {
        {"engine_id", engineId},
        {"engine_version", engineVersion},
        {"platforms", QJsonArray::fromStringList(platforms)},
        {"features", flags},
        {"rate_units", QJsonArray::fromStringList(rateUnits)},
        {"transmit_modes", QJsonArray::fromStringList(transmitModes)},
        {"length_modes", QJsonArray::fromStringList(lengthModes)},
        {"field_modifiers", QJsonArray::fromStringList(fieldModifiers)},
        {"signatures", QJsonArray::fromStringList(signatures)},
        {"protocols", numbers},
        {"limits", QJsonObject{{"min_frame_bytes", limitValue(minFrameBytes)},
                               {"max_frame_bytes", limitValue(maxFrameBytes)},
                               {"max_ports", limitValue(maxPorts)}}},
        {"timestamp",
         QJsonObject{{"source", timestampSource},
                     {"resolution_ns",
                      limitValue(timestampResolutionNs.value_or(0))},
                     {"accuracy_known", timestampAccuracyKnown}}}};
}

std::optional<EngineCapabilities> EngineCapabilities::fromJson(
    const QJsonObject &doc, QString *error)
{
    using Type = QJsonValue::Type;
    constexpr qint64 kMaxInt = std::numeric_limits<int>::max();
    EngineCapabilities c;
    error->clear();

    c.engineId = member(doc, "engine_id", Type::String, error).toString();
    c.engineVersion =
        member(doc, "engine_version", Type::String, error).toString();
    c.platforms = strings(doc, "platforms", error);

    const QJsonObject flags =
        member(doc, "features", Type::Object, error).toObject();
    const auto flag = [&](const char *path) {
        return member(flags, path, Type::Bool, error).toBool();
    };
    c.tx = flag("features.tx");
    c.rx = flag("features.rx");
    c.statelessStreams = flag("features.stateless_streams");
    c.statefulTcp = flag("features.stateful_tcp");
    c.programmable = flag("features.programmable");
    c.hardwareTimestamps = member(flags, "features.hardware_timestamps",
                                  Type::String, error).toString();
    for (auto it = flags.begin(); it != flags.end(); ++it) {
        const QString key = it.key();
        if (it.value().toBool() && key != "tx" && key != "rx"
                && key != "stateless_streams" && key != "stateful_tcp"
                && key != "programmable")
            c.features.append(key);
    }

    c.rateUnits = strings(doc, "rate_units", error);
    c.transmitModes = strings(doc, "transmit_modes", error);
    c.lengthModes = strings(doc, "length_modes", error);
    c.fieldModifiers = strings(doc, "field_modifiers", error);
    c.signatures = strings(doc, "signatures", error);
    const QJsonArray numbers =
        member(doc, "protocols", Type::Array, error).toArray();
    for (const QJsonValue &value : numbers) {
        const qint64 number = value.toInteger(0);
        if (number <= 0 || number > kMaxInt)
            reject(error, "protocols", "not a protocol number");
        else
            c.protocols.append(int(number));
    }

    const QJsonObject limits =
        member(doc, "limits", Type::Object, error).toObject();
    c.minFrameBytes =
        int(limit(limits, "limits.min_frame_bytes", kMaxInt, error));
    c.maxFrameBytes =
        int(limit(limits, "limits.max_frame_bytes", kMaxInt, error));
    c.maxPorts = int(limit(limits, "limits.max_ports", kMaxInt, error));

    const QJsonObject timestamp =
        member(doc, "timestamp", Type::Object, error).toObject();
    c.timestampSource =
        member(timestamp, "timestamp.source", Type::String, error).toString();
    const qint64 resolution =
        limit(timestamp, "timestamp.resolution_ns",
              std::numeric_limits<qint64>::max(), error);
    if (resolution > 0)
        c.timestampResolutionNs = resolution;
    c.timestampAccuracyKnown =
        member(timestamp, "timestamp.accuracy_known", Type::Bool, error)
            .toBool();

    if (!error->isEmpty())
        return std::nullopt;
    return c;
}

// Written out, not taken from the enums of today: it must not grow with them
EngineCapabilities legacyCapabilities()
{
    EngineCapabilities c;
    c.engineId = "pcap";
    c.engineVersion = "1.3.0";
    // No platforms: such a drone does not say where it runs
    c.tx = c.rx = c.statelessStreams = c.programmable = true;
    c.hardwareTimestamps = "none";
    c.rateUnits = {"pps", "bursts_per_sec"};
    c.transmitModes = {"sequential", "interleaved"};
    c.lengthModes = {"fixed", "increment", "decrement", "random", "imix"};
    c.fieldModifiers = {"increment", "decrement", "random"};
    c.signatures = {"guid", "ttag"};
    c.protocols = {100, 101, 102, 103, 104, 105,
                   200, 201, 202, 203, 204, 205, 206, 207, 208, 209,
                   300, 301, 302, 303, 304, 305, 306,
                   400, 401, 402, 403, 404, 405,
                   500};
    c.minFrameBytes = 5;     // 1 byte and the FCS
    c.maxFrameBytes = 16388; // 16384 bytes and the FCS
    c.timestampSource = "software";
    c.timestampResolutionNs = 1000;
    return c;
}

EngineCapabilities pcapCapabilities()
{
    EngineCapabilities c = legacyCapabilities();
    c.lengthModes.append("list");
    c.fieldModifiers.append("list");
    // as fromJson() reads them: sorted
    c.features = {"exact_interleaved_rates", "repeat", "seed"};
    c.signatures.append("sequence");
    return c;
}

QString lengthListProblem(const OstProto::StreamCore &core)
{
    constexpr int kMaxEntries = 256;
    constexpr quint64 kMaxTotalWeight = 4096; // the period of the sequence

    const int entries = core.length_list_size();
    if (entries < 1 || entries > kMaxEntries)
        return QStringLiteral("the length list has %1 entries, not 1 to %2")
            .arg(entries).arg(kMaxEntries);

    quint64 total = 0;
    for (const OstProto::LengthEntry &entry : core.length_list()) {
        if (entry.weight() == 0)
            return QStringLiteral("a weight of the length list is 0");
        total += entry.weight();
    }
    if (total > kMaxTotalWeight)
        return QStringLiteral("the weights of the length list add up to %1, "
                              "over %2").arg(total).arg(kMaxTotalWeight);

    return QString();
}

EngineCapabilities portCapabilities(
    const OstProto::PortCapabilitiesList &list, quint32 portId,
    QString *warning)
{
    QString problem = "drone sent no capability manifest";
    for (const OstProto::PortCapabilities &port : list.port_capabilities()) {
        if (port.port_id().id() != portId)
            continue;
        if (!port.has_manifest_json())
            break;
        const std::string &text = port.manifest_json();
        if (text.size() > size_t(kMaxManifestBytes)) {
            problem = "the capability manifest is over 64 KiB";
            break;
        }
        const QJsonDocument doc =
            QJsonDocument::fromJson(QByteArray::fromStdString(text));
        if (!doc.isObject()) {
            problem = "the capability manifest is not a JSON object";
            break;
        }
        QString error;
        if (const auto caps = EngineCapabilities::fromJson(doc.object(),
                                                           &error)) {
            warning->clear();
            return *caps;
        }
        problem = "the capability manifest cannot be read (" + error + ")";
        break;
    }
    *warning = problem + ": assuming those of drone 1.3.0";
    return legacyCapabilities();
}

// The texts are ours: nothing of the manifest goes into them but its numbers.
// Without 'ranges' the out_of_range issues are not looked for: left out after,
// they would have taken the place of others among the kMaxValidationIssues
static QList<ValidationIssue> streamIssues(
    const EngineCapabilities &caps,
    const OstProto::StreamConfigList &streams, bool ranges)
{
    // In the order of FrameLengthMode and of VariableField::Mode
    static const char *const kLengthModes[] = {"fixed", "increment",
                                               "decrement", "random", "imix",
                                               "list"};
    static const char *const kModifiers[] = {"increment", "decrement",
                                             "random", "list"};
    QList<ValidationIssue> issues;
    const auto add = [&](const char *code, const QString &field,
                         const QString &reason,
                         const QString &recommendation) {
        if (issues.size() < kMaxValidationIssues)
            issues.append({code, field, reason, recommendation});
    };
    const auto unsupported = [&](const QString &field, const QString &what) {
        add("unsupported_feature", field,
            "the engine of the port does not support " + what,
            "remove it from the stream, or use a port whose engine has it");
    };
    const auto checkLength = [&](const QString &field, quint32 bytes) {
        const QString reason =
            QStringLiteral("frames of %1 bytes (FCS included) are %2 the "
                           "%3 of the engine, %4").arg(bytes);
        if (caps.maxFrameBytes > 0 && bytes > quint32(caps.maxFrameBytes))
            add("out_of_range", field,
                reason.arg("over", "maximum").arg(caps.maxFrameBytes),
                QStringLiteral("use %1 bytes or fewer")
                    .arg(caps.maxFrameBytes));
        else if (caps.minFrameBytes > 0
                 && bytes < quint32(caps.minFrameBytes))
            add("out_of_range", field,
                reason.arg("under", "minimum").arg(caps.minFrameBytes),
                QStringLiteral("use %1 bytes or more")
                    .arg(caps.minFrameBytes));
    };

    for (int i = 0; i < streams.stream_size()
                    && issues.size() < kMaxValidationIssues; i++) {
        const OstProto::Stream &stream = streams.stream(i);
        const OstProto::StreamCore &core = stream.core();
        const QString at = QStringLiteral("stream[%1].").arg(i);

        const QString lengthMode = kLengthModes[core.len_mode()];
        if (!caps.lengthModes.contains(lengthMode))
            unsupported(at + "core.len_mode",
                        "the frame length mode " + lengthMode);

        QString listProblem;
        if (core.len_mode() == OstProto::StreamCore::e_fl_list) {
            listProblem = lengthListProblem(core);
            if (!listProblem.isEmpty())
                add("invalid_value", at + "core.length_list", listProblem,
                    "give 1 to 256 lengths with weights of 1 or more that "
                    "add up to 4096 at most");
        }
        if (core.has_random_seed() && !caps.features.contains("seed"))
            unsupported(at + "core.random_seed", "a random seed");
        if (core.random_algorithm() != kStreamRandomAlgorithm)
            unsupported(at + "core.random_algorithm",
                        QStringLiteral("the random algorithm %1")
                            .arg(core.random_algorithm()));

        for (int j = 0; j < stream.protocol_size(); j++) {
            const OstProto::Protocol &protocol = stream.protocol(j);
            const QString in = at + QStringLiteral("protocol[%1].").arg(j);
            const quint32 id = protocol.protocol_id().id();
            if (!caps.protocols.contains(int(id)))
                unsupported(in + "protocol_id",
                            QStringLiteral("protocol %1").arg(id));
            else if (id == OstProto::Protocol::kSignFieldNumber) {
                if (!caps.signatures.contains("guid"))
                    unsupported(in + "protocol_id", "the stream signature");
                if (protocol.GetExtension(OstProto::sign).sequence_numbers()
                        && !caps.signatures.contains("sequence"))
                    unsupported(in + "sequence_numbers", "sequence numbers");
            }

            for (int k = 0; k < protocol.variable_field_size(); k++) {
                const OstProto::VariableField &vf = protocol.variable_field(k);
                const QString field =
                    in + QStringLiteral("variable_field[%1].").arg(k);
                const QString mode = kModifiers[vf.mode()];
                if (!caps.fieldModifiers.contains(mode))
                    unsupported(field + "mode", "the field modifier " + mode);
                if (vf.mode() == OstProto::VariableField::kList
                        && vf.list_values_size() == 0)
                    add("invalid_value", field + "list_values",
                        "the list of values of the modifier is empty",
                        "give at least one value");
                if (vf.repeat() > 1 && !caps.features.contains("repeat"))
                    unsupported(field + "repeat",
                                "the repetition of a modifier value");
            }
        }

        if (!ranges || !core.is_enabled())
            continue;
        switch (core.len_mode()) {
        case OstProto::StreamCore::e_fl_fixed:
            checkLength(at + "core.frame_len", core.frame_len());
            break;
        case OstProto::StreamCore::e_fl_imix: // the ends of its pattern
            checkLength(at + "core.len_mode", 64);
            checkLength(at + "core.len_mode", 1518);
            break;
        case OstProto::StreamCore::e_fl_list:
            // A list that cannot be used is not gone through
            for (int j = 0; listProblem.isEmpty()
                            && j < core.length_list_size(); j++)
                checkLength(
                    at + QStringLiteral("core.length_list[%1].length").arg(j),
                    core.length_list(j).length());
            break;
        default:
            checkLength(at + "core.frame_len_min", core.frame_len_min());
            checkLength(at + "core.frame_len_max", core.frame_len_max());
        }
    }
    return issues;
}

QList<ValidationIssue> validateStreams(
    const EngineCapabilities &caps,
    const OstProto::StreamConfigList &streams)
{
    return streamIssues(caps, streams, true);
}

QList<ValidationIssue> refusedStreams(
    const EngineCapabilities &caps,
    const OstProto::StreamConfigList &streams)
{
    return streamIssues(caps, streams, false);
}
