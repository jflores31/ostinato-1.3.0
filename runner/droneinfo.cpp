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

#include "droneinfo.h"

#include "enginecapabilities.h"
#include "rpcframe.h"
#include "scenariorunner.h"

#include <QHash>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>

namespace {

const size_t kMaxAgentBytes = 256 * 1024;   // of agent_json

} // namespace

bool tokenMayGoTo(const QString &host, const DroneAuth &auth)
{
    return (auth.tls && !auth.pinnedSha256.isEmpty()) || host == "localhost"
        || QHostAddress(host).isLoopback();
}

std::optional<QByteArray> pinFromText(const QString &text)
{
    static const QRegularExpression hex(
        QRegularExpression::anchoredPattern("[0-9a-fA-F]{64}"));
    QString digits = text;
    digits.remove(':');
    if (!hex.match(digits).hasMatch())
        return std::nullopt;
    return QByteArray::fromHex(digits.toLatin1()).toHex(':').toUpper();
}

bool describePorts(DroneClient &client, QJsonObject &doc, QString *error,
                   int timeoutMs, int maxPorts)
{
    OstProto::PortConfigList ports;
    bool cut = false;
    if (!readPorts(client, &ports, error, timeoutMs, maxPorts, &cut))
        return false;
    if (cut)
        addWarning(doc, QStringLiteral("drone has more than %1 ports: the "
                                       "rest are left out").arg(maxPorts));
    OstProto::PortIdList ids;
    for (const OstProto::Port &port : ports.port())
        *ids.add_port_id() = port.port_id();
    OstProto::PortStatsList stats; // for the link state
    if (!client.call(&OstProto::OstService::Stub::getStats, ids, &stats,
                     error, timeoutMs))
        return false;
    const bool manifests = client.grantedFeature(kRpcFeatureCapabilities);
    OstProto::PortCapabilitiesList capabilities;
    if (manifests
            && !client.call(&OstProto::OstService::Stub::getCapabilities, ids,
                            &capabilities, error, timeoutMs))
        return false;

    // Each reply is read once: a drone may send millions of entries, and a
    // search of all of them for each port would not end
    QHash<quint32, const OstProto::PortStats *> leases, links;
    for (const OstProto::PortStats &s : stats.port_stats()) {
        if (s.state().has_lease_owner())
            leases.insert(s.port_id().id(), &s);
        if (s.state().link_state() == OstProto::LinkStateUp
                || s.state().link_state() == OstProto::LinkStateDown)
            links.insert(s.port_id().id(), &s);
    }
    QHash<quint32, int> manifestOf;     // the first one of each port
    for (int i = 0; i < capabilities.port_capabilities_size(); ++i) {
        const quint32 id = capabilities.port_capabilities(i).port_id().id();
        if (!manifestOf.contains(id))
            manifestOf.insert(id, i);
    }

    QJsonArray list;
    for (const OstProto::Port &port : ports.port()) {
        const quint32 id = port.port_id().id();
        QString link = "unknown";
        if (const OstProto::PortStats *s = links.value(id))
            link = s->state().link_state() == OstProto::LinkStateUp ? "up"
                                                                    : "down";
        QJsonValue lease(QJsonValue::Null);
        if (const OstProto::PortStats *s = leases.value(id))
            lease = QJsonObject{
                {"owner", QString::fromStdString(s->state().lease_owner())},
                {"ttl_ms", qint64(s->state().lease_ttl_ms())}};
        QString warning;
        EngineCapabilities engine = legacyCapabilities();
        if (manifests) {
            // portCapabilities() searches a list: it gets this port's only,
            // moved there and back
            OstProto::PortCapabilitiesList one;
            const int at = manifestOf.value(id, -1);
            if (at >= 0)
                one.add_port_capabilities()->Swap(
                    capabilities.mutable_port_capabilities(at));
            engine = portCapabilities(one, id, &warning);
            if (at >= 0)
                one.mutable_port_capabilities(0)->Swap(
                    capabilities.mutable_port_capabilities(at));
        }
        if (!warning.isEmpty())
            addWarning(doc, QStringLiteral("port %1: %2")
                                .arg(id).arg(warning));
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
    return true;
}

bool describeAgent(DroneClient &client, QJsonObject &doc, QString *error,
                   int timeoutMs)
{
    OstProto::PortCapabilitiesList reply;
    if (client.grantedFeature(kRpcFeatureCapabilities)
            && !client.call(&OstProto::OstService::Stub::getCapabilities,
                            OstProto::PortIdList(), &reply, error, timeoutMs))
        return false;

    doc["agent"] = QJsonValue::Null;
    if (!reply.has_agent_json()) {
        addWarning(doc, "drone is too old to say what it is");
        return true;
    }
    // from the network: nothing of it is trusted
    const std::string &text = reply.agent_json();
    if (text.size() > kMaxAgentBytes) {
        addWarning(doc, "what drone says of itself is over 256 KiB");
        return true;
    }
    const QJsonDocument agent =
        QJsonDocument::fromJson(QByteArray::fromStdString(text));
    if (agent.isObject())
        doc["agent"] = agent.object();
    else
        addWarning(doc, "what drone says of itself is not a JSON object");
    return true;
}
