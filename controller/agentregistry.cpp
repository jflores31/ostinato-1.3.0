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

#include "agentregistry.h"

#include "auditlog.h"
#include "droneinfo.h"
#include "rpctoken.h"
#include "scenario.h"
#include "scenariorunner.h"
#include "store.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutex>
#include <QRegularExpression>
#include <QSqlError>
#include <QSqlQuery>
#include <QThread>
#include <QTimer>
#include <QUuid>
#include <QVariant>

#include <algorithm>
#include <cstdio>

namespace {

constexpr int kMaxAgents = 64;
constexpr int kMaxPorts = 256;
constexpr int kMaxWarnings = 32;
constexpr int kFailuresToOffline = 3;
// Of all that one agent is served with, as it is written
constexpr qsizetype kMaxAgentBytes = 512 * 1024;
// The most the warnings take, which are written in both answers
constexpr qsizetype kWarningBytes = 2 * kMaxWarnings * (kMaxText + 3);

const char kSilentWarning[] =
    "drone did not answer about its ports, or with over 1 MiB: what is shown "
    "is the last it told";

struct Config
{
    QString id;
    QString address;    // normalizedAgent()
    QByteArray token;   // empty: the drone takes none
    QByteArray pin;     // empty: no TLS
};

// What a drone told last
struct Known
{
    const char *state = "connecting";
    QString error;          // its code; empty: none
    QDateTime checked;      // when it last answered, UTC
    QJsonArray ports;
    QJsonArray capabilities;
    QJsonValue agent{QJsonValue::Null};
    QStringList warnings;
    bool silent = false;    // the last question about its ports got no answer
    bool described = false; // it has told of its ports at least once
    bool partial = false;   // a port may be left out, or be without its name
};

DroneAuth authOf(const Config &config)
{
    return {config.token, !config.pin.isEmpty(), config.pin};
}

qsizetype sizeOf(const QJsonObject &object)
{
    return QJsonDocument(object).toJson(QJsonDocument::Compact).size();
}

// What a drone says comes from the network: this puts in 'known' no more of it
// than an answer of the API can hold
void keep(const QJsonObject &told, const QString &agentId, Known *known)
{
    bool cutTexts = false;
    const auto cut = [&cutTexts](const QJsonValue &value) {
        const QString text = value.toString();
        cutTexts = cutTexts || text.size() > kMaxText;
        return cutText(text);
    };

    // Each port whole, and without its texts: the least it takes
    struct Port { QJsonObject whole, bare; QJsonValue manifest; };
    QList<Port> ports;
    // "null": what drone says of itself, at least
    qsizetype left = kMaxAgentBytes - kWarningBytes - 4;
    const QJsonArray list = told.value("ports").toArray();
    for (const QJsonValue &value : list) {
        Port port;
        port.whole = value.toObject();
        port.manifest = port.whole.take("capabilities");
        const QString id = agentId + ':'
            + QString::number(port.whole.value("id").toInteger());
        port.whole["id"] = id;
        port.bare = port.whole;
        port.whole["name"] = cut(port.whole.value("name"));
        port.whole["description"] = cut(port.whole.value("description"));
        port.bare["name"] = QJsonValue::Null;
        port.bare["description"] = QJsonValue::Null;
        if (port.whole.value("lease").isObject()) {
            QJsonObject lease = port.whole.value("lease").toObject();
            lease["owner"] = cut(lease.value("owner"));
            port.whole["lease"] = lease;
            lease["owner"] = QJsonValue::Null;
            port.bare["lease"] = lease;
        }
        // In each list, with its comma
        left -= sizeOf(port.bare) + 1
            + sizeOf({{"id", id}, {"capabilities", QJsonValue::Null}}) + 1;
        ports.append(port);
    }

    // First the data of each port, then what drone says of itself, then the
    // manifests
    QStringList warnings;
    int noTexts = 0;
    known->ports = {};
    for (const Port &port : std::as_const(ports)) {
        const qsizetype more = sizeOf(port.whole) - sizeOf(port.bare);
        if (more <= left) {
            left -= more;
            known->ports.append(port.whole);
        } else {
            ++noTexts;
            known->ports.append(port.bare);
        }
    }
    known->agent = QJsonValue::Null;
    if (told.value("agent").isObject()) {
        const qsizetype more = sizeOf(told.value("agent").toObject()) - 4;
        if (more <= left) {
            left -= more;
            known->agent = told.value("agent");
        } else {
            warnings << "what drone says of itself is left out: too large";
        }
    }
    int noManifest = 0;
    known->capabilities = {};
    for (const Port &port : std::as_const(ports)) {
        const QJsonValue id = port.whole.value("id");
        QJsonObject entry{{"id", id}, {"capabilities", QJsonValue::Null}};
        const qsizetype bare = sizeOf(entry);
        entry["capabilities"] = port.manifest;
        const qsizetype more = sizeOf(entry) - bare;
        if (more <= left) {
            left -= more;
        } else {
            ++noManifest;
            entry["capabilities"] = QJsonValue::Null;
        }
        known->capabilities.append(entry);
    }

    // With as many as are asked about, drone may have more
    known->partial = noTexts || cutTexts || list.size() >= kMaxPorts;

    // Before those of drone, which may be too many to be all kept
    if (cutTexts)
        warnings << QString("texts over %1 characters are cut").arg(kMaxText);
    if (noTexts)
        warnings << QString("the names of %1 ports are left out: too large")
                        .arg(noTexts);
    if (noManifest)
        warnings << QString("the manifests of %1 ports are left out: too large")
                        .arg(noManifest);
    known->warnings = warnings
        + told.value("warnings").toString().split('\n', Qt::SkipEmptyParts);
}

// At most kMaxWarnings: the last one then says how many more there are
QJsonArray warningsOf(const Known &known)
{
    QStringList list = known.warnings;
    if (known.silent)
        list.prepend(kSilentWarning);
    if (list.size() > kMaxWarnings) {
        const qsizetype more = list.size() - (kMaxWarnings - 1);
        list.resize(kMaxWarnings - 1);
        list.append(QString("%1 more warnings are left out").arg(more));
    }
    for (QString &warning : list)
        warning.truncate(kMaxText);
    return QJsonArray::fromStringList(list);
}

QJsonValue checkedAt(const Known &known)
{
    return known.checked.isValid()
        ? QJsonValue(known.checked.toString(Qt::ISODate))
        : QJsonValue(QJsonValue::Null);
}

// Never its token nor its pin
QJsonObject agentJson(const Config &config, const Known &known)
{
    return {{"id", config.id},
            {"address", config.address},
            {"tls", !config.pin.isEmpty()},
            {"has_token", !config.token.isEmpty()},
            {"state", known.state},
            {"checked_at", checkedAt(known)},
            {"error", known.error.isEmpty()
                          ? QJsonValue(QJsonValue::Null)
                          : QJsonValue(QJsonObject{{"code", known.error}})}};
}

// The members of a body: all of them among 'names', and each one a text, or
// null if 'nulls'
std::optional<QJsonObject> membersOf(const QByteArray &body,
                                     const QStringList &names, bool nulls)
{
    QJsonParseError parse;
    const QJsonDocument doc = QJsonDocument::fromJson(body, &parse);
    if (parse.error != QJsonParseError::NoError || !doc.isObject())
        return std::nullopt;
    const QJsonObject object = doc.object();
    for (auto it = object.begin(); it != object.end(); ++it)
        if (!names.contains(it.key())
                || !(it.value().isString() || (nulls && it.value().isNull())))
            return std::nullopt;
    return object;
}

// A host name, or an address
bool isHost(const QString &host)
{
    static const QRegularExpression name(
        QRegularExpression::anchoredPattern("[A-Za-z0-9._-]{1,253}"));
    static const QRegularExpression ipv6(QRegularExpression::anchoredPattern(
        "[0-9A-Fa-f:.]{2,45}(%[A-Za-z0-9._-]{1,64})?"));
    return name.match(host).hasMatch()
        || (ipv6.match(host).hasMatch() && !QHostAddress(host).isNull());
}

// The token and the pin that 'members' names go to *config (null: removed).
// Nothing, or why the result cannot be
std::optional<ApiReply> takeSecrets(const QJsonObject &members, Config *config)
{
    if (members.contains("token")) {
        const QJsonValue value = members.value("token");
        config->token.clear();
        QString problem;
        if (!value.isNull()
                && (!rpcTokenFromSetting(value.toString(), &config->token,
                                         &problem)
                    || config->token.isEmpty()))
            return apiError(422, "bad_token", "that cannot be a token");
    }
    if (members.contains("tls_pin")) {
        const QJsonValue value = members.value("tls_pin");
        config->pin.clear();
        if (!value.isNull()) {
            const auto pin = pinFromText(value.toString());
            if (!pin)
                return apiError(422, "bad_pin", "that is not a SHA-256");
            config->pin = *pin;
        }
    }
    QString host;
    quint16 port = 7878;
    parseAgentAddress(config->address, &host, &port);
    if (!config->token.isEmpty()
            && !tokenMayGoTo(host, {config->token, !config->pin.isEmpty(),
                                    config->pin}))
        return apiError(422, "token_needs_tls",
                        "a token goes to another computer only with tls_pin");
    return std::nullopt;
}

// Never NULL in the database: an empty one is an empty text
QString stored(const QByteArray &bytes)
{
    return QString::fromUtf8(bytes.constData(), bytes.size());
}

ApiReply noSuchAgent()
{
    return apiError(404, "not_found", "there is no such agent");
}

} // namespace

QString cutText(const QString &text)
{
    if (text.size() <= kMaxText)
        return text;
    // Not in the middle of a surrogate pair
    return text.left(text.at(kMaxText - 1).isHighSurrogate() ? kMaxText - 1
                                                              : kMaxText);
}

std::optional<ApiReply> logAndRun(AuditLog &log, const QString &event,
                                  const QJsonObject &fields, QSqlQuery &query)
{
    if (!log.append(event, fields))
        return apiError(503, "audit_unavailable",
                        "the audit log cannot be written");
    if (!query.exec()) {
        fprintf(stderr, "controller.db: %s\n",
                qPrintable(query.lastError().text()));
        fflush(stderr);
        return apiError(500, "internal", "the request could not be served");
    }
    return std::nullopt;
}

// The thread of one agent: a connection for each beat, and between beats none
class AgentRegistry::Agent : public QThread
{
public:
    Agent(const Config &config, const AgentTimes &times,
          const Known &known = {})
        : config(config), times_(times), known_(known)
    {
    }

    ~Agent() override
    {
        stop();
        wait();
    }

    // quit() ends also the event loops of the call in flight, and those that
    // are started afterwards return at once: nothing waits for a deadline
    void stop()
    {
        requestInterruption();
        quit();
    }

    Known known() const
    {
        QMutexLocker lock(&mutex_);
        return known_;
    }

    const Config config;

protected:
    void run() override;

private:
    // What comes after stop() is of a configuration that is no more
    template <class Change> void publish(Change change)
    {
        if (isInterruptionRequested())
            return;
        QMutexLocker lock(&mutex_);
        change(known_);
    }

    const AgentTimes times_;
    mutable QMutex mutex_;
    Known known_;
};

void AgentRegistry::Agent::run()
{
    DroneAddress address;
    parseAgentAddress(config.address, &address.host, &address.port);
    const DroneAuth auth = authOf(config);

    QElapsedTimer clock;
    clock.start();
    qint64 portsFrom = 0;   // no question about the ports before this
    int failures = 0;
    while (!isInterruptionRequested()) {
        int waitMs = times_.beatMs;
        {
            DroneClient client;     // it disconnects with it
            QString error;
            if (client.connectTo(address, auth, times_.connectMs, &error,
                                 times_.callMs, kMaxAnswerOfDrone)) {
                failures = 0;
                publish([](Known &known) {
                    known.state = "online";
                    known.error.clear();
                    known.checked = QDateTime::currentDateTimeUtc();
                });
                if (clock.elapsed() >= portsFrom) {
                    QJsonObject told;
                    if (describePorts(client, told, &error, times_.callMs,
                                      kMaxPorts)
                            && describeAgent(client, told, &error,
                                             times_.callMs)) {
                        Known fresh;
                        keep(told, config.id, &fresh);
                        publish([&fresh](Known &known) {
                            known.ports = fresh.ports;
                            known.capabilities = fresh.capabilities;
                            known.agent = fresh.agent;
                            known.warnings = fresh.warnings;
                            known.partial = fresh.partial;
                            known.described = true;
                            known.silent = false;
                        });
                    } else {
                        // Busy, not down. Each call that is cut leaves drone a
                        // connection that waits: not so often
                        portsFrom = clock.elapsed() + times_.portRetryMs;
                        publish([](Known &known) { known.silent = true; });
                    }
                }
            } else if (client.errorCode() == "auth_failed"
                       && client.retryAfterSec()) {
                // A pause somebody else caused: the token was not compared
                waitMs = int(qBound(1u, *client.retryAfterSec(), 60u)) * 1000;
                publish([](Known &known) { known.error = "auth_paused"; });
            } else {
                const QString code = client.errorCode();
                const bool rejected = code == "auth_failed";
                const bool at_once = rejected || code == "tls_pin_mismatch"
                    || code == "incompatible";
                const bool offline = ++failures >= kFailuresToOffline
                    || at_once;
                publish([&code, offline](Known &known) {
                    if (offline)
                        known.state = "offline";
                    known.error = code;
                });
                // Each wrong token makes drone pause everybody at this address:
                // no more attempts until a change
                if (rejected)
                    return;
            }
        }
        if (isInterruptionRequested())
            return;
        QEventLoop loop;    // stop() ends it
        QTimer::singleShot(waitMs, &loop, &QEventLoop::quit);
        loop.exec();
    }
}

AgentRegistry::AgentRegistry(const Store &store, AuditLog &log,
                             const AgentTimes &times)
    : store_(store), log_(log), times_(times)
{
}

AgentRegistry::~AgentRegistry()
{
    for (const auto &agent : agents_)
        agent->stop();      // all are told before any is waited for
}

bool AgentRegistry::load(QString *error)
{
    QSqlQuery query(store_.database());
    if (!query.exec("SELECT id, address, token, pin FROM agents "
                    "ORDER BY created, rowid")) {
        *error = "controller.db: " + query.lastError().text();
        return false;
    }
    while (query.next())
        agents_.push_back(std::make_unique<Agent>(
            Config{query.value(0).toString(), query.value(1).toString(),
                   query.value(2).toString().toUtf8(),
                   query.value(3).toString().toLatin1()},
            times_));
    if (times_.beats)
        for (const auto &agent : agents_)
            agent->start();
    return true;
}

int AgentRegistry::indexOf(const QString &id) const
{
    for (size_t i = 0; i < agents_.size(); ++i)
        if (agents_[i]->config.id == id)
            return int(i);
    return -1;
}

std::optional<AgentRegistry::Link> AgentRegistry::link(
    const QString &address) const
{
    for (const auto &agent : agents_)
        if (agent->config.address == address)
            return Link{agent->config.id, authOf(agent->config),
                        agent->known().error == "auth_failed", address};
    return std::nullopt;
}

std::optional<AgentRegistry::Link> AgentRegistry::linkOf(
    const QString &id) const
{
    const int at = indexOf(id);
    if (at < 0)
        return std::nullopt;
    return link(agents_[at]->config.address);
}

AgentRegistry::PortCopy AgentRegistry::portCopy(const QString &address,
                                                const QString &wanted) const
{
    for (const auto &agent : agents_) {
        if (agent->config.address != address)
            continue;
        const Known known = agent->known();
        if (!known.described)
            break;
        for (qsizetype i = 0; i < known.ports.size(); ++i) {
            const QJsonObject port = known.ports.at(i).toObject();
            const quint32 number =
                port.value("id").toString().section(':', -1).toUInt();
            if (!isWantedPort(number, port.value("name").toString(), wanted))
                continue;
            PortCopy copy{PortCopy::Found, number,
                          port.value("speed_mbps").toDouble(), std::nullopt};
            // keep() writes both lists port by port
            const QJsonValue manifest =
                known.capabilities.at(i).toObject().value("capabilities");
            QString problem;
            if (manifest.isObject())
                copy.engine = EngineCapabilities::fromJson(manifest.toObject(),
                                                           &problem);
            return copy;
        }
        return {known.partial ? PortCopy::Unknown : PortCopy::Absent};
    }
    return {};
}

ApiReply AgentRegistry::list() const
{
    QJsonArray agents;
    for (const auto &agent : agents_)
        agents.append(agentJson(agent->config, agent->known()));
    return {200, {{"agents", agents}}};
}

ApiReply AgentRegistry::add(const QByteArray &body, const QString &by)
{
    const auto members =
        membersOf(body, {"address", "token", "tls_pin"}, false);
    if (!members || !members->contains("address"))
        return apiError(400, "bad_request",
                        "a JSON object is needed, with address and, if wanted, "
                        "token and tls_pin, all of them texts");
    const QString text = members->value("address").toString();
    QString host;
    quint16 port = 7878;
    if (!parseAgentAddress(text, &host, &port) || !isHost(host))
        return apiError(422, "bad_address", "use host or host:port");

    Config config;
    config.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    config.address = normalizedAgent(text);
    if (const auto refused = takeSecrets(*members, &config))
        return *refused;
    for (const auto &agent : agents_)
        if (agent->config.address == config.address)
            return apiError(409, "agent_exists", "that address is there");
    if (agents_.size() >= kMaxAgents)
        return apiError(422, "too_many_agents", "there are 64 agents already");

    QSqlQuery query(store_.database());
    query.prepare("INSERT INTO agents (id, address, token, pin, created) "
                  "VALUES (:id, :address, :token, :pin, :created)");
    query.bindValue(":id", config.id);
    query.bindValue(":address", config.address);
    query.bindValue(":token", stored(config.token));
    query.bindValue(":pin", stored(config.pin));
    query.bindValue(":created", QDateTime::currentSecsSinceEpoch());
    if (const auto failed = logAndRun(
            log_, "agent_add",
            {{"by", by}, {"agent", config.id}, {"address", config.address},
             {"token", !config.token.isEmpty()},
             {"tls_pin", !config.pin.isEmpty()}},
            query))
        return *failed;

    agents_.push_back(std::make_unique<Agent>(config, times_));
    const QJsonObject made = agentJson(config, {});
    if (times_.beats)
        agents_.back()->start();
    return {201, made};
}

ApiReply AgentRegistry::change(const QString &id, const QByteArray &body,
                               const QString &by)
{
    const int at = indexOf(id);
    if (at < 0)
        return noSuchAgent();
    const auto members = membersOf(body, {"token", "tls_pin"}, true);
    if (!members || members->isEmpty())
        return apiError(400, "bad_request",
                        "a JSON object is needed, with token or tls_pin: a "
                        "text, or null to remove it");
    Config config = agents_[at]->config;
    if (const auto refused = takeSecrets(*members, &config))
        return *refused;

    QSqlQuery query(store_.database());
    query.prepare("UPDATE agents SET token = :token, pin = :pin "
                  "WHERE id = :id");
    query.bindValue(":token", stored(config.token));
    query.bindValue(":pin", stored(config.pin));
    query.bindValue(":id", id);
    // Which ones, set or removed; never their value
    QJsonObject fields{{"by", by}, {"agent", id}};
    for (const QString &name : members->keys())
        fields.insert(name, !members->value(name).isNull());
    if (const auto failed = logAndRun(log_, "agent_change", fields, query))
        return *failed;

    // Another object: the old one ends before, and says nothing more
    agents_[at]->stop();
    agents_[at]->wait();
    Known known = agents_[at]->known();
    known.state = "connecting";
    known.error.clear();
    known.silent = false;
    agents_[at] = std::make_unique<Agent>(config, times_, known);
    if (times_.beats)
        agents_[at]->start();
    return {200, agentJson(config, known)};
}

ApiReply AgentRegistry::remove(const QString &id, const QString &by)
{
    const int at = indexOf(id);
    if (at < 0)
        return noSuchAgent();
    QSqlQuery query(store_.database());
    query.prepare("DELETE FROM agents WHERE id = :id");
    query.bindValue(":id", id);
    if (const auto failed = logAndRun(
            log_, "agent_remove",
            {{"by", by}, {"agent", id},
             {"address", agents_[at]->config.address}},
            query))
        return *failed;
    agents_.erase(agents_.begin() + at);    // its destructor stops it
    return {204, {}};
}

ApiReply AgentRegistry::ports(const QString &id) const
{
    const int at = indexOf(id);
    if (at < 0)
        return noSuchAgent();
    const Known known = agents_[at]->known();
    return {200, {{"agent_id", id},
                  {"checked_at", checkedAt(known)},
                  {"ports", known.ports},
                  {"warnings", warningsOf(known)}}};
}

ApiReply AgentRegistry::capabilities(const QString &id) const
{
    const int at = indexOf(id);
    if (at < 0)
        return noSuchAgent();
    const Known known = agents_[at]->known();
    return {200, {{"agent_id", id},
                  {"checked_at", checkedAt(known)},
                  {"agent", known.agent},
                  {"ports", known.capabilities},
                  {"warnings", warningsOf(known)}}};
}
