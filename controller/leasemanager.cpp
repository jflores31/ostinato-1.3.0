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

#include "leasemanager.h"

#include "agentregistry.h"
#include "auditlog.h"
#include "droneclient.h"
#include "rpcframe.h"
#include "scenario.h"
#include "scenariorunner.h"

#include <QDateTime>
#include <QJsonArray>
#include <QRegularExpression>
#include <QThread>
#include <QUuid>

#include <algorithm>
#include <cstdio>
#include <exception>

namespace {

constexpr int kTtlSec = 60, kMinTtlSec = 5, kMaxTtlSec = 300;
// Of a lease as it is first asked: if its answer is lost, nobody can release it
constexpr int kFirstTermSec = 30;
constexpr int kEverySecondMs = 1000;
constexpr int kMinuteMs = 60000;
constexpr int kLookAgainMs = 10;    // while it closes
const char *const kStates[] = {"pending", "active", "releasing", "failed",
                               "lost"};      // as Lease::State
const QString kExpired = QStringLiteral("lease_expired");

void complain(const QString &what)
{
    fprintf(stderr, "ostinato-controller: %s\n", qPrintable(what));
    fflush(stderr);
}

ApiReply noSuchPort()
{
    return apiError(404, "not_found", "there is no such port");
}

ApiReply portReserved()
{
    return apiError(409, "port_reserved", "another key has a lease of the port");
}

ApiReply tooMany(const char *message, int retryAfterSec = 1)
{
    ApiReply reply = apiError(429, "too_many_leases", message);
    reply.retryAfterSec = retryAfterSec;
    return reply;
}

// Nothing: it is not ttl_sec alone, from 5 to 300
std::optional<int> ttlOf(const QUrlQuery &query)
{
    static const QRegularExpression digits(
        QRegularExpression::anchoredPattern("[0-9]{1,3}"));
    const auto items = query.queryItems(QUrl::FullyDecoded);
    if (items.isEmpty())
        return kTtlSec;
    const auto &[name, value] = items.first();
    const int ttl = value.toInt();
    if (items.size() != 1 || name != "ttl_sec"
            || !digits.match(value).hasMatch() || ttl < kMinTtlSec
            || ttl > kMaxTtlSec)
        return std::nullopt;
    return ttl;
}

} // namespace

struct LeaseManager::Lease
{
    enum State { Pending, Active, Releasing, Failed, Lost };
    enum What { Nothing, Acquire, Renew, Release };

    QString id;
    QString agent;          // its id
    quint32 port = 0;
    QString by;             // the key that asked for it
    QString releasedBy;     // and who asked to release it
    State state = Pending;
    What next = Acquire;    // what waits to be asked
    int ttlSec = 0;
    QByteArray secret;      // the lease_id of drone: it leaves the Controller
                            // for drone only
    QDeadlineTimer expires; // never later than drone ends it
    QDeadlineTimer gone;    // failed or lost: out of sight then
    QString code, message;  // why it is not as it was asked
    QString job;            // the one it is lent to, which renews it
    std::unique_ptr<Request> request;   // the one in progress

    QString portId() const { return agent + ':' + QString::number(port); }
    // It holds its port
    bool live() const { return state != Failed && state != Lost; }
    QJsonObject json() const;
};

QJsonObject LeaseManager::Lease::json() const
{
    // Without a secret drone has granted nothing yet; of a lent one, the term
    // the job gives it is not known here
    const bool held = (state == Active || state == Releasing)
        && !secret.isEmpty() && job.isEmpty();
    QJsonObject object{
        {"id", id},
        {"port", portId()},
        {"by", by},
        {"state", kStates[state]},
        {"ttl_sec", ttlSec},
        {"expires", held ? QJsonValue(QDateTime::currentDateTimeUtc()
                               .addMSecs(expires.remainingTime())
                               .toString(Qt::ISODate))
                         : QJsonValue(QJsonValue::Null)},
        {"error", code.isEmpty()
             ? QJsonValue(QJsonValue::Null)
             : QJsonValue(QJsonObject{{"code", code},
                                      {"message", message}})}};
    if (!job.isEmpty())
        object["job"] = job;
    return object;
}

// One request to a drone, in its own connection
class LeaseManager::Request : public QThread
{
public:
    // quit() ends the call in flight, and those made later return at once
    ~Request() override
    {
        quit();
        wait();
    }

    // Set before it starts
    Lease::What what = Lease::Nothing;
    DroneAddress address;
    DroneAuth auth;
    quint32 port = 0;
    QString owner;
    int ttlSec = 0;
    int connectMs = 0, callMs = 0;
    QByteArray secret;      // Acquire: what drone gives

    // Read once it has ended
    QString code = QStringLiteral("internal");  // empty: done
    QString message = QStringLiteral("drone could not be asked");
    QDeadlineTimer granted; // Acquire: the end of the first term
    // The end of the term that was asked for, once it was asked: that of drone
    // if it took it
    std::optional<QDeadlineTimer> renewed;

protected:
    void run() override
    {
        try {
            ask();
        } catch (const std::exception &exception) {
            complain(QString("a request of a lease failed: %1")
                         .arg(exception.what()));
        }
    }

private:
    void ask();
    // acquireLease() for 'sec' seconds; *until: the end of that term, answered
    // or not. false: why in code and message
    bool acquireFor(DroneClient &client, OstProto::LeaseRequest &request,
                    int sec, OstProto::LeaseReply *reply,
                    QDeadlineTimer *until);
    void failed(const QString &why, const QString &text)
    {
        code = why;
        message = cutText(text);
    }
    void refused(const std::string &why, const std::string &notes)
    {
        const QString known = DroneClient::leaseCode(why);
        failed(known.isEmpty() ? QStringLiteral("drone_refused") : known,
               QString::fromStdString(notes));
    }
};

bool LeaseManager::Request::acquireFor(DroneClient &client,
                                       OstProto::LeaseRequest &request,
                                       int sec, OstProto::LeaseReply *reply,
                                       QDeadlineTimer *until)
{
    const quint32 asked = quint32(sec) * 1000;
    request.set_ttl_ms(asked);
    const QDeadlineTimer before = QDeadlineTimer::current();
    QString error;
    const bool answered = client.call(&OstProto::OstService::Stub::acquireLease,
                                      request, reply, &error, callMs);
    const bool granted = answered && !reply->has_error_code();
    // Never more than was asked, whatever drone says
    *until = before + qint64(granted ? qMin(reply->ttl_ms(), asked) : asked);
    if (!answered)
        failed(client.errorCode(), error);
    else if (!granted)
        refused(reply->error_code(), reply->notes());
    return granted;
}

void LeaseManager::Request::ask()
{
    DroneClient client;     // it disconnects with it
    QString error;
    if (!client.connectTo(address, auth, connectMs, &error, callMs,
                          kMaxAnswerOfDrone))
        return failed(client.errorCode(), error);
    if (!client.grantedFeature(kRpcFeatureLeases))
        return failed("leases_unsupported", "drone has no port leases");

    OstProto::LeaseRequest request;
    OstProto::LeaseReply reply;
    if (what == Lease::Release) {
        request.set_lease_id(secret.toStdString());
        OstProto::Ack ack;
        if (!client.call(&OstProto::OstService::Stub::releaseLease, request,
                         &ack, &error, callMs))
            return failed(client.errorCode(), error);
        if (ack.status() != OstProto::Ack::kRpcSuccess)
            return refused(ack.error_code(), ack.notes());
        code.clear();
        return;
    }
    if (what == Lease::Acquire) {
        request.add_port_id()->set_id(port);
        request.set_owner(owner.toStdString());
        if (!acquireFor(client, request, kFirstTermSec, &reply, &granted)) {
            if (code == "connection_lost")
                message += QString("; if drone granted it, it holds the port "
                                   "for up to %1 s").arg(kFirstTermSec);
            return;
        }
        secret = QByteArray::fromStdString(reply.lease_id());
        if (secret.isEmpty())
            return failed("drone_refused", "drone gave no lease");
        request.Clear();
    }
    // In the same connection, the term that was asked for
    request.set_lease_id(secret.toStdString());
    QDeadlineTimer until;
    if (acquireFor(client, request, ttlSec, &reply, &until))
        code.clear();
    renewed = until;
}

LeaseManager::LeaseManager(AuditLog &log, const AgentRegistry &agents,
                           const LeaseCaps &caps)
    : log_(log), agents_(agents), caps_(caps)
{
    everySecond_.setInterval(kEverySecondMs);
    QObject::connect(&everySecond_, &QTimer::timeout, &context_, [this] {
        sweep();
        pump();
    });
}

LeaseManager::~LeaseManager()
{
    if (!closing_)
        close(caps_.closeMs);
}

void LeaseManager::close(int ms)
{
    sweep();    // what had expired is not lost for closing
    closing_ = true;
    everySecond_.stop();
    for (const auto &lease : leases_) {
        if (!lease->live())
            continue;
        lease->state = Lease::Releasing;
        if (!lease->request || lease->request->what != Lease::Release)
            lease->next = Lease::Release;
    }
    const QDeadlineTimer deadline(ms);
    for (;;) {
        pump();
        QStringList busy;
        for (const auto &lease : leases_)
            if (lease->request)
                busy << lease->id;
        if (busy.isEmpty() || deadline.hasExpired())
            break;
        // Any of them can end first: a mute drone does not keep the others
        find(busy.first())->request->wait(kLookAgainMs);
        for (const QString &id : std::as_const(busy))
            take(id);
    }
    for (const auto &lease : leases_)
        if (lease->request)
            lease->request->quit();     // all are told before any is waited for
    for (const auto &lease : leases_)
        if (lease->live())
            logEnd(*lease, "lost", "closing");  // drone lets it expire
    leases_.clear();
}

void LeaseManager::sweep()
{
    for (auto it = leases_.begin(); it != leases_.end();) {
        Lease &lease = **it;
        // With a request in progress, its answer says what became of it; with
        // a job, the job does
        if (!lease.request && lease.job.isEmpty()) {
            if (lease.state == Lease::Active && lease.expires.hasExpired()) {
                end(lease, true, kExpired, "the lease expired");
            } else if (lease.state == Lease::Releasing
                       && lease.expires.hasExpired()) {
                logEnd(lease, "lost",
                       lease.code.isEmpty() ? kExpired : lease.code);
                it = leases_.erase(it);
                continue;
            } else if (!lease.live() && lease.gone.hasExpired()) {
                it = leases_.erase(it);
                continue;
            }
        }
        ++it;
    }
    if (leases_.empty())
        everySecond_.stop();
}

int LeaseManager::requests(const QString &agent) const
{
    return int(std::count_if(leases_.begin(), leases_.end(),
        [&agent](const auto &lease) {
            return lease->request && (agent.isEmpty() || lease->agent == agent);
        }));
}

std::optional<ApiReply> LeaseManager::noTurn(const QString &agent) const
{
    if (requests(agent) >= caps_.perDrone)
        return tooMany("too many requests wait for that drone");
    if (requests() >= caps_.requests)
        return tooMany("too many drones are being asked");
    return std::nullopt;
}

LeaseManager::Lease *LeaseManager::find(const QString &id) const
{
    for (const auto &lease : leases_)
        if (lease->id == id)
            return lease.get();
    return nullptr;
}

void LeaseManager::erase(const Lease &lease)
{
    leases_.erase(std::find_if(leases_.begin(), leases_.end(),
        [&lease](const auto &other) { return other.get() == &lease; }));
}

void LeaseManager::pump()
{
    // send() leaves the table as it is
    for (const Lease::What what : {Lease::Release, Lease::Renew})
        for (const auto &lease : leases_) {
            if (requests() >= caps_.requests)
                return;
            if (!lease->request && lease->next == what
                    && requests(lease->agent) < caps_.perDrone)
                send(*lease);
        }
}

void LeaseManager::send(Lease &lease)
{
    const Lease::What what = std::exchange(lease.next, Lease::Nothing);
    // Its token and pin are those the agent has now
    const auto link = agents_.linkOf(lease.agent);
    if (!link || link->refused) {   // a refused token would make drone pause
        lease.code = link ? QStringLiteral("agent_refused_token")
                          : QStringLiteral("unknown_agent");
        lease.message = link ? QStringLiteral("drone refused the token of the "
                                              "agent: change it")
                             : QStringLiteral("the agent is not registered");
        return;
    }
    auto request = std::make_unique<Request>();
    request->what = what;
    parseAgentAddress(link->address, &request->address.host,
                      &request->address.port);
    request->auth = link->auth;
    request->port = lease.port;
    request->owner = "controller lease " + lease.id.left(8);
    request->ttlSec = lease.ttlSec;
    request->connectMs = caps_.connectMs;
    request->callMs = caps_.callMs;
    request->secret = lease.secret;

    Request *thread = request.get();
    lease.request = std::move(request);
    QObject::connect(thread, &QThread::finished, &context_,
                     [this, id = lease.id] {
                         take(id);
                         pump();
                     }, Qt::QueuedConnection);
    thread->start();
    if (!thread->isRunning() && !thread->isFinished())
        take(lease.id);     // the system gave no thread
}

void LeaseManager::take(const QString &id)
{
    Lease *lease = find(id);
    // Told by a request that close() took already: nothing, or another one runs
    if (!lease || !lease->request || lease->request->isRunning())
        return;
    lease->request->wait();
    const std::unique_ptr<Request> done = std::move(lease->request);
    const bool releasing = lease->state == Lease::Releasing;

    if (done->what == Lease::Acquire) {
        if (done->secret.isEmpty()) {       // drone gave nothing, or did not say
            if (!releasing || done->code == "connection_lost")
                return end(*lease, false, done->code, done->message);
            logEnd(*lease, "failed", done->code);
            return erase(*lease);
        }
        lease->secret = done->secret;
        lease->expires = done->granted;
        if (!releasing)
            lease->state = Lease::Active;
    }
    if (done->code.isEmpty()) {
        if (done->what == Lease::Release) {
            logEnd(*lease, "released", {});
            return erase(*lease);
        }
        lease->expires = *done->renewed;
        lease->message.clear();
    } else if (done->code == kExpired) {    // drone has it no more
        if (!releasing)
            return end(*lease, true, done->code, done->message);
        logEnd(*lease, "lost", done->code);
        return erase(*lease);
    } else {
        // A renewal with no answer may have got there: whichever ends first
        if (done->renewed)
            lease->expires = std::min(lease->expires, *done->renewed);
        lease->message = done->message;
    }
    lease->code = done->code;
}

void LeaseManager::logEnd(const Lease &lease, const char *reason,
                          const QString &code)
{
    QJsonObject fields{{"by", lease.by}, {"lease", lease.id},
                       {"port", lease.portId()}, {"reason", reason}};
    if (!code.isEmpty())
        fields["code"] = code;
    if (!lease.releasedBy.isEmpty())
        fields["released_by"] = lease.releasedBy;
    if (!log_.append("lease_ended", fields))
        complain("the end of lease " + lease.id + " cannot be logged");
}

void LeaseManager::end(Lease &lease, bool lost, const QString &code,
                       const QString &message)
{
    logEnd(lease, lost ? "lost" : "failed", code);
    lease.state = lost ? Lease::Lost : Lease::Failed;
    lease.next = Lease::Nothing;
    lease.secret.clear();
    lease.code = code;
    lease.message = message;
    lease.gone = QDeadlineTimer(caps_.keptMs);
}

ApiReply LeaseManager::acquire(const QString &portId, const QUrlQuery &query,
                               const ApiKey &by)
{
    if (closing_)
        return apiError(503, "closing", "the Controller is closing");
    sweep();    // what has expired holds its port no more

    // <agent>:<number>, as GET /ports gives it
    static const QRegularExpression digits(
        QRegularExpression::anchoredPattern("0|[1-9][0-9]{0,9}"));
    const qsizetype colon = portId.lastIndexOf(':');
    const QString number = portId.mid(colon + 1);
    bool ok = false;
    const quint32 port = number.toUInt(&ok);
    if (colon < 1 || !ok || !digits.match(number).hasMatch())
        return noSuchPort();
    const auto ttl = ttlOf(query);
    if (!ttl)
        return apiError(400, "bad_request", "ttl_sec is 5 to 300");
    const auto link = agents_.linkOf(portId.left(colon));
    if (!link)
        return noSuchPort();
    const auto copy = agents_.portCopy(link->address, number);
    if (copy.answer == AgentRegistry::PortCopy::Absent)
        return noSuchPort();
    if (link->refused)
        return apiError(409, "agent_refused_token",
                        "drone refused the token of the agent: change it");
    if (copy.answer != AgentRegistry::PortCopy::Found)
        return apiError(409, "agent_not_ready",
                        "which port is meant is not known: see the agent");

    const auto samePort = [&](const Lease &lease) {
        return lease.agent == link->id && lease.port == port;
    };
    const auto held = std::find_if(leases_.begin(), leases_.end(),
        [&](const auto &lease) { return lease->live() && samePort(*lease); });
    if (held != leases_.end()) {
        Lease &lease = **held;
        if (lease.by != by.id)
            return portReserved();
        if (!lease.job.isEmpty())
            return {202, lease.json()};     // the job renews it
        if (lease.state == Lease::Releasing)
            return apiError(409, "lease_not_ready",
                            "the lease is being released");
        if (!lease.request)
            if (const auto refused = noTurn(lease.agent))
                return *refused;
        lease.ttlSec = *ttl;
        lease.next = Lease::Renew;  // after the request in progress, if any
        if (!lease.request)
            send(lease);
        return {202, lease.json()};
    }

    // The ended one of this key gives way; with no room, the oldest ended one
    auto drop = std::find_if(leases_.begin(), leases_.end(),
        [&](const auto &lease) {
            return !lease->live() && lease->by == by.id && samePort(*lease);
        });
    const bool full = int(leases_.size()) >= caps_.leases;
    if (drop == leases_.end() && full) {
        drop = std::find_if(leases_.begin(), leases_.end(),
            [](const auto &lease) { return !lease->live(); });
        if (drop == leases_.end())
            return tooMany("there are too many leases");
    }
    QList<QDeadlineTimer> &recent = asked_[by.id];
    while (!recent.isEmpty() && recent.first().hasExpired())
        recent.removeFirst();
    if (recent.size() >= caps_.perMinute)
        return tooMany("the key has asked for too many leases",
                       int((recent.first().remainingTime() + 999) / 1000));
    if (const auto refused = noTurn(link->id))
        return *refused;

    auto made = std::make_unique<Lease>();
    made->id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    made->agent = link->id;
    made->port = port;
    made->by = by.id;
    made->ttlSec = *ttl;
    if (!log_.append("lease_requested",
                     {{"by", by.id}, {"lease", made->id},
                      {"port", made->portId()}, {"ttl_sec", *ttl}}))
        return apiError(503, "audit_unavailable",
                        "the audit log cannot be written");
    if (drop != leases_.end())
        leases_.erase(drop);
    recent.append(QDeadlineTimer(kMinuteMs));
    Lease &lease = *made;
    leases_.push_back(std::move(made));
    if (!everySecond_.isActive())
        everySecond_.start();
    send(lease);
    return {202, lease.json()};
}

ApiReply LeaseManager::list()
{
    sweep();
    QJsonArray array;
    for (const auto &lease : leases_)
        array.append(lease->json());
    return {200, {{"leases", array}}};
}

ApiReply LeaseManager::release(const QString &id, const ApiKey &by)
{
    sweep();
    Lease *lease = find(id);
    if (!lease)
        return apiError(404, "not_found", "there is no such lease");
    if (lease->by != by.id && by.role != Role::Admin)
        return apiError(403, "forbidden",
                        "only who asked for a lease, or an admin, releases it");
    if (!lease->job.isEmpty()) {
        ApiReply reply =
            apiError(409, "lease_in_use", "a job uses it: stop it first");
        QJsonObject error = reply.body.value("error").toObject();
        error["job"] = lease->job;
        reply.body["error"] = error;
        return reply;
    }
    if (!lease->live()) {   // nothing to let go: out of sight
        const QJsonObject last = lease->json();
        erase(*lease);
        return {202, last};
    }
    lease->releasedBy = by.id;
    lease->state = Lease::Releasing;
    // One release in progress is enough
    if (!lease->request || lease->request->what != Lease::Release) {
        lease->next = Lease::Release;
        pump();
    }
    return {202, lease->json()};
}

std::optional<ApiReply> LeaseManager::borrow(
    const QHash<std::pair<QString, quint32>, QString> &ports,
    const QString &by, QList<BorrowedLease> *borrowed, QStringList *ids)
{
    sweep();    // what has expired is as if there were none
    std::vector<const Lease *> own;
    for (const auto &lease : leases_) {
        if (!lease->live() || !ports.contains({lease->agent, lease->port}))
            continue;
        if (lease->by != by)
            return portReserved();
        if (lease->state != Lease::Active || lease->request
                || lease->next != Lease::Nothing)
            return apiError(409, "lease_not_ready",
                            "a lease of one of its ports is being asked for "
                            "or released");
        own.push_back(lease.get());
    }
    // The runner renews them in this order, before it looks at any port
    std::stable_sort(own.begin(), own.end(),
        [](const Lease *a, const Lease *b) { return a->expires < b->expires; });
    for (const Lease *lease : own) {
        borrowed->append({ports.value({lease->agent, lease->port}),
                          lease->port, lease->secret, lease->ttlSec});
        *ids << lease->id;
    }
    return std::nullopt;
}

void LeaseManager::lend(const QStringList &ids, const QString &job)
{
    for (const QString &id : ids)
        if (Lease *lease = find(id))
            lease->job = job;
}

void LeaseManager::giveBack(const QString &id,
                            const std::optional<QDeadlineTimer> &returned,
                            bool asked)
{
    Lease *lease = find(id);
    if (!lease)
        return;
    lease->job.clear();
    if (returned) {
        lease->expires = *returned;
        lease->code.clear();
        lease->message.clear();
    } else if (asked) {
        end(*lease, true, QStringLiteral("not_returned"),
            QStringLiteral("the job did not give it back: drone lets it go "
                           "within 30 s at most"));
    }
}

bool LeaseManager::usesAgent(const QString &agentId)
{
    sweep();
    return std::any_of(leases_.begin(), leases_.end(),
        [&agentId](const auto &lease) {
            return lease->agent == agentId
                && (lease->state == Lease::Pending
                    || lease->state == Lease::Active);
        });
}
