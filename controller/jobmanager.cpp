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

#include "jobmanager.h"

#include "agentregistry.h"
#include "auditlog.h"
#include "leasemanager.h"
#include "scenario.h"
#include "scenariorunner.h"
#include "store.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QMutex>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QSqlError>
#include <QSqlQuery>
#include <QSqlRecord>
#include <QThread>
#include <QTimeZone>
#include <QUuid>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <limits>
#include <stdexcept>

namespace {

constexpr int kCallMs = 5000;       // the wait for a drone while it sends
constexpr int kTimeoutSec = 300;    // of a job that does not say, as the CLI
constexpr int kMaxTimeoutSec = 1000000;     // its milliseconds fit the runner
constexpr int kMaxWarnings = 32;
constexpr int kPageSize = 100;
// Of a port name in the log, of which an entry takes no more than 64 KiB
constexpr int kMaxLogName = 64;
const char *const kFiles[] = {"scenario.json", "report.json", "summary.json"};
const char *const kPhases[] = {"validating", "reserving", "preparing",
                               "running", "stopping"};    // as RunPhase

// What a thread leaves of its run
struct JobEnd
{
    struct File
    {
        const char *name;
        QByteArray data;
        QByteArray sha256;
    };
    QString state = QStringLiteral("failed");
    QJsonObject error{{"code", "internal"},
                      {"message", "the job could not be run"}};
    QJsonArray issues;
    QStringList warnings;
    QList<File> files;
    // Of the leases lent to it. No 'asked': it said nothing (cut, or an
    // exception), and drone may have been asked for them all
    QList<ReturnedLease> returned;
    std::optional<qsizetype> asked;
};

void complain(const QString &what)
{
    fprintf(stderr, "ostinato-controller: %s\n", qPrintable(what));
    fflush(stderr);
}

// A route that cannot read the database answers 500
void run(QSqlQuery &query)
{
    if (!query.exec())
        throw std::runtime_error(
            ("controller.db: " + query.lastError().text()).toStdString());
}

// false, and said on stderr: the database could not be written
bool write(QSqlQuery &query)
{
    if (query.exec())
        return true;
    complain("controller.db: " + query.lastError().text());
    return false;
}

QByteArray compact(const QJsonObject &object)
{
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

QString compact(const QJsonArray &array)
{
    return QString::fromUtf8(
        QJsonDocument(array).toJson(QJsonDocument::Compact));
}

QJsonObject objectIn(const QVariant &column)
{
    return QJsonDocument::fromJson(column.toString().toUtf8()).object();
}

QJsonArray arrayIn(const QVariant &column)
{
    return QJsonDocument::fromJson(column.toString().toUtf8()).array();
}

QString hashOf(const QByteArray &data)
{
    return QString::fromLatin1(
        QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
}

QJsonObject fileJson(const char *name, qsizetype bytes, const QString &sha256)
{
    return {{"name", name}, {"bytes", bytes}, {"sha256", sha256}};
}

qint64 bytesOf(const QJsonArray &files)
{
    qint64 bytes = 0;
    for (const QJsonValue &file : files)
        bytes += file.toObject().value("bytes").toInteger();
    return bytes;
}

// What a drone says comes from the network: no text of it goes whole
QJsonValue cutJson(const QJsonValue &value)
{
    if (value.isString())
        return cutText(value.toString());
    if (value.isArray()) {
        QJsonArray array;
        const QJsonArray from = value.toArray();
        for (const QJsonValue &item : from)
            array.append(cutJson(item));
        return array;
    }
    if (value.isObject()) {
        QJsonObject object = value.toObject();
        for (auto it = object.begin(); it != object.end(); ++it)
            it.value() = cutJson(it.value());
        return object;
    }
    return value;
}

QJsonArray issuesJson(const QList<ValidationIssue> &issues)
{
    QJsonArray list;
    for (const ValidationIssue &issue : issues)
        list.append(QJsonObject{
            {"code", cutText(issue.code)},
            {"field", cutText(issue.field)},
            {"reason", cutText(issue.reason)},
            {"recommendation", cutText(issue.recommendation)}});
    return list;
}

// 422 with all of them, under their code if it is one of the API for all
ApiReply refusedBy(const QList<ValidationIssue> &issues)
{
    QString code = issues.first().code;
    const bool one = std::all_of(issues.cbegin(), issues.cend(),
        [&code](const ValidationIssue &issue) { return issue.code == code; });
    if (!one || !QStringList{"unknown_agent", "port_not_found",
                             "rate_over_limit", "duration_over_limit"}
                     .contains(code))
        code = QStringLiteral("invalid_scenario");
    return apiError(422, code.toLatin1().constData(),
                    "the job cannot be run: see issues", issuesJson(issues));
}

ValidationIssue unknownAgent(qsizetype port)
{
    return {"unknown_agent", QStringLiteral("ports[%1].agent").arg(port),
            "the agent is not registered", "register it, or use one that is"};
}

ValidationIssue overDuration(int maxSec)
{
    return {"duration_over_limit", "timeout_sec",
            QStringLiteral("over %1 s").arg(maxSec), "ask for less time"};
}

ApiReply noSuchJob()
{
    return apiError(404, "not_found", "there is no such job");
}

ApiReply internalError()
{
    return apiError(500, "internal", "the request could not be served");
}

ApiReply storageFull()
{
    return apiError(507, "storage_full",
                    "there is no room for more jobs: delete some");
}

ApiReply badOptions()
{
    return apiError(400, "bad_request",
                    "the options are timeout_sec (1 to 1000000), "
                    "replace_streams and override_limits (true or false)");
}

ApiReply overrideForbidden()
{
    return apiError(403, "forbidden", "only an admin may override the limits");
}

// Nothing: one is not known, is twice or is not well written
std::optional<JobOptions> optionsOf(const QUrlQuery &query)
{
    static const QRegularExpression digits(
        QRegularExpression::anchoredPattern("[0-9]{1,7}"));
    JobOptions options;
    QStringList seen;
    const auto items = query.queryItems(QUrl::FullyDecoded);
    for (const auto &[name, value] : items) {
        if (seen.contains(name))
            return std::nullopt;
        seen << name;
        if (name == "timeout_sec") {
            options.timeoutSec = value.toInt();
            if (!digits.match(value).hasMatch() || options.timeoutSec < 1
                    || options.timeoutSec > kMaxTimeoutSec)
                return std::nullopt;
        } else if ((name == "replace_streams" || name == "override_limits")
                   && (value == "true" || value == "false")) {
            (name == "replace_streams" ? options.replaceStreams
                                       : options.overrideLimits) =
                value == "true";
        } else {
            return std::nullopt;
        }
    }
    return options;
}

int timeoutOf(const JobOptions &options, const JobLimits &limits)
{
    if (options.timeoutSec)
        return options.timeoutSec;
    return limits.maxDurationSec ? qMin(kTimeoutSec, limits.maxDurationSec)
                                 : kTimeoutSec;
}

double maxBitsPerSec(bool override, const JobLimits &limits)
{
    return override ? 0 : limits.maxRateMbps * 1e6;
}

// What each event of a job says
QJsonObject logFields(const QString &by, const QString &id,
                      const QString &sha256, const QJsonArray &targets,
                      bool override)
{
    return {{"by", by}, {"job", id}, {"sha256", sha256}, {"ports", targets},
            {"override_limits", override}};
}

QJsonObject logFields(const QSqlRecord &row, const QString &by)
{
    return logFields(by, row.value("id").toString(),
                     row.value("sha256").toString(),
                     arrayIn(row.value("targets")),
                     objectIn(row.value("options")).value("override_limits")
                         .toBool());
}

// The report is serialized and hashed here, in the thread of the job
JobEnd endOf(const RunResult &result, qint64 reportBytes)
{
    JobEnd end;
    end.returned = result.returned;
    end.asked = result.borrowedAsked;
    end.state = result.code == RunCode::Ok ? "completed"
        : result.code == RunCode::Cancelled ? "cancelled" : "failed";
    end.error = {};
    if (result.code != RunCode::Ok) {
        QJsonObject error = result.error.details;
        error.remove("pinned");     // never a fingerprint
        error.remove("presented");
        error["code"] = result.error.code;
        error["message"] = result.error.message;
        end.error = cutJson(error).toObject();
    }
    end.issues = cutJson(result.issues).toArray();
    const QStringList lines = result.report.value("warnings").toString()
                                  .split('\n', Qt::SkipEmptyParts);
    for (const QString &line : lines)
        end.warnings << cutText(line);
    if (!result.report.contains("ports"))
        return end;     // nothing was sent: there is no report

    const auto add = [&end](const char *name, const QJsonObject &report) {
        const QByteArray data = compact(report);
        end.files.append({name, data, hashOf(data).toLatin1()});
    };
    QJsonObject report{{"ports", cutJson(result.report.value("ports"))}};
    if (!end.warnings.isEmpty())
        report["warnings"] = end.warnings.join('\n');
    add("report.json", report);
    const qsizetype bytes = end.files.first().data.size();
    if (bytes <= kMaxAnswerBytes)
        return end;
    if (bytes > reportBytes)
        end.files.clear();

    QJsonArray ports = report.value("ports").toArray();
    for (qsizetype i = 0; i < ports.size(); ++i) {
        QJsonObject port = ports.at(i).toObject();
        port.remove("stream_stats");
        ports[i] = port;
    }
    report["ports"] = ports;
    report["warnings"] = (end.warnings.mid(0, kMaxWarnings - 1)
        << "the statistics of each stream are left out: the report is too "
           "large").join('\n');
    add("summary.json", report);
    return end;
}

} // namespace

// The thread of one job. It touches neither the database, the log nor the
// registry
class JobManager::Job : public QThread
{
public:
    ~Job() override
    {
        cancel = true;
        quit();
        wait();
    }

    // Set before it starts
    Scenario scenario;
    QHash<QString, DroneAuth> agents;
    RunOptions options;
    qint64 reportBytes = 0;
    // Queues a word for the main thread: the phase or the counters are new
    std::function<void(bool counters)> tell;

    // Of the main thread
    QSet<std::pair<QString, quint32>> ports;    // id of the agent, and number
    QStringList lent;       // ids of the leases, as options.borrowed
    QJsonObject log;        // what its events say
    QJsonArray files;       // those it has
    bool stopAsked = false;
    bool cut = false;       // it did not stop in time when closing

    std::atomic_bool cancel{false};
    JobEnd end;             // read once the thread has ended

    QString phase() const
    {
        QMutexLocker lock(&mutex_);
        return phase_;
    }
    // And when they came from drone
    std::pair<QJsonValue, QDateTime> counters() const
    {
        QMutexLocker lock(&mutex_);
        return {counters_, countedAt_};
    }

protected:
    // quit() ends the call in flight, and those made later return at once
    void run() override
    {
        try {
            RunOptions with = options;
            with.isCancelled = [this] { return cancel.load(); };
            with.phase = [this](RunPhase phase) {
                {
                    QMutexLocker lock(&mutex_);
                    phase_ = QString::fromLatin1(kPhases[int(phase)]);
                }
                tell(false);
            };
            with.progress = [this](const QJsonObject &progress) {
                const QJsonValue counters = cutJson(progress.value("ports"));
                {
                    QMutexLocker lock(&mutex_);
                    counters_ = counters;
                    countedAt_ = QDateTime::currentDateTimeUtc();
                }
                tell(true);
            };
            end = endOf(ScenarioRunner(agents, kMaxAnswerOfDrone)
                            .run(scenario, with), reportBytes);
        } catch (const std::exception &exception) {
            // Its connections are gone: drone stops at the end of the lease
            complain(QString("a job failed: %1").arg(exception.what()));
        }
    }

private:
    mutable QMutex mutex_;
    QString phase_ = QStringLiteral("validating");
    QJsonValue counters_{QJsonValue::Null};
    QDateTime countedAt_;
};

struct JobManager::Checked
{
    QList<ValidationIssue> issues;
    QStringList warnings;
    QJsonArray targets;     // the ports, as the log has them
};

JobManager::JobManager(const Store &store, AuditLog &log,
                       const AgentRegistry &agents, LeaseManager &leases,
                       const JobLimits &limits, const JobCaps &caps)
    : store_(store), log_(log), agents_(agents), leases_(leases),
      limits_(limits), caps_(caps), events_(store, caps.events)
{
}

JobManager::~JobManager()
{
    close();
}

bool JobManager::load(QString *error)
{
    QSqlQuery query(store_.database());
    if (!query.exec("SELECT * FROM jobs WHERE state = 'running'")) {
        *error = "controller.db: " + query.lastError().text();
        return false;
    }
    QList<QSqlRecord> left;
    while (query.next())
        left << query.record();
    query.finish();
    for (const QSqlRecord &row : std::as_const(left)) {
        // Before the database: a job is not marked without its job_ended
        QJsonObject fields = logFields(row, row.value("started_by").toString());
        fields["result"] = "lost";
        // It may have one already: the database could not be written then
        fields["code"] = "found_at_start";
        QString why;
        if (!log_.append("job_ended", fields, &why)) {
            *error = "the audit log cannot be written: " + why;
            return false;
        }
        QSqlQuery update(store_.database());
        update.prepare("UPDATE jobs SET state = 'lost', ended = :at "
                       "WHERE id = :id");
        update.bindValue(":at", QDateTime::currentSecsSinceEpoch());
        update.bindValue(":id", row.value("id"));
        if (!update.exec()) {
            *error = "controller.db: " + update.lastError().text();
            return false;
        }
    }
    return true;
}

void JobManager::close()
{
    closing_ = true;
    for (const auto &[id, job] : running_)
        job->cancel = true;     // all are told before any is waited for
    const QDeadlineTimer deadline(caps_.closeMs);
    for (const auto &[id, job] : running_)
        job->wait(deadline);
    for (const auto &[id, job] : running_) {
        if (job->isFinished())
            continue;
        job->cut = true;
        job->quit();    // its lease is left to expire
    }
    while (!running_.empty())
        ended(QString(running_.begin()->first));
    events_.closeAll();     // once each has been told how it ended
}

JobManager::Checked JobManager::check(const QByteArray &body,
                                      const JobOptions &options) const
{
    Checked checked;
    const auto add = [&checked](const ValidationIssue &issue) {
        if (checked.issues.size() < kMaxValidationIssues)
            checked.issues.append(issue);
    };
    // It sets the list: nothing is added before it
    const auto scenario = scenarioFromJson(body, &checked.issues);
    if (!options.overrideLimits && limits_.maxDurationSec
            && timeoutOf(options, limits_) > limits_.maxDurationSec)
        add(overDuration(limits_.maxDurationSec));
    if (!scenario)
        return checked;

    for (qsizetype p = 0; p < scenario->ports.size(); ++p) {
        const ScenarioPort &port = scenario->ports.at(p);
        const QString at = QStringLiteral("ports[%1].port").arg(p);
        checked.targets.append(QJsonObject{
            {"agent", port.agent}, {"port", port.port.left(kMaxLogName)}});
        if (!agents_.link(port.agent)) {
            add(unknownAgent(p));
            continue;
        }
        const AgentRegistry::PortCopy copy =
            agents_.portCopy(port.agent, port.port);
        if (copy.answer == AgentRegistry::PortCopy::Absent) {
            add({"port_not_found", at, "drone has no such port",
                 "use the name or the id of one it has"});
            continue;
        }
        if (!copy.engine && checked.warnings.size() < kMaxWarnings)
            checked.warnings << at + ": what drone has there is not known: it "
                                     "is checked when the job starts";
        const PortFit fit = checkFit(port, p, scenario->seed, copy.speedMbps,
            copy.engine.value_or(legacyCapabilities()),
            maxBitsPerSec(options.overrideLimits, limits_));
        for (const ValidationIssue &issue : fit.issues)
            // A rate over the limit is so whatever the port is
            if (copy.engine || issue.code == "rate_over_limit")
                add(issue);
    }
    return checked;
}

std::optional<QSqlRecord> JobManager::rowOf(const QString &id) const
{
    QSqlQuery query(store_.database());
    query.prepare("SELECT * FROM jobs WHERE id = :id");
    query.bindValue(":id", id);
    run(query);
    if (!query.next())
        return std::nullopt;
    return query.record();
}

QString JobManager::folderOf(const QString &id) const
{
    return store_.folder() + "/jobs/" + id;
}

// Its files by name, and the folder if nothing else is in it
void JobManager::removeFiles(const QString &id) const
{
    for (const char *name : kFiles)
        QFile::remove(folderOf(id) + '/' + name);
    QDir().rmdir(folderOf(id));
}

std::pair<int, qint64> JobManager::stored() const
{
    QSqlQuery query(store_.database());
    query.prepare("SELECT count(*), coalesce(sum(bytes), 0) FROM jobs");
    run(query);
    query.next();   // always one row
    return {query.value(0).toInt(), query.value(1).toLongLong()};
}

QJsonObject JobManager::jobJson(const QSqlRecord &row, bool whole) const
{
    const auto time = [&row](const char *column) {
        return row.isNull(column)
            ? QJsonValue(QJsonValue::Null)
            : QJsonValue(QDateTime::fromSecsSinceEpoch(
                             row.value(column).toLongLong(), QTimeZone::UTC)
                             .toString(Qt::ISODate));
    };
    const QString id = row.value("id").toString();
    QString state = row.value("state").toString();
    bool stopAsked = row.value("stop_requested").toBool();
    const auto live = running_.find(id);
    if (live != running_.end()) {
        state = live->second->phase();
        stopAsked = stopAsked || live->second->stopAsked;
    } else if (state == "running") {
        state = QStringLiteral("lost");     // its end could not be written
    }
    QJsonObject job{
        {"id", id},
        {"state", state},
        {"created_at", time("created")},
        {"created_by", row.value("created_by").toString()},
        {"started_at", time("started")},
        {"ended_at", time("ended")},
        {"scenario_sha256", row.value("sha256").toString()},
        {"options", objectIn(row.value("options"))},
        {"stop_requested", stopAsked},
        {"error", row.isNull("error")
                      ? QJsonValue(QJsonValue::Null)
                      : QJsonValue(objectIn(row.value("error")))}};
    if (whole) {
        job["issues"] = arrayIn(row.value("issues"));
        job["warnings"] = arrayIn(row.value("warnings"));
    }
    return job;
}

ApiReply JobManager::validate(const ApiRequest &request) const
{
    const auto options = optionsOf(request.query);
    if (!options)
        return badOptions();
    if (options->overrideLimits && request.key.role != Role::Admin)
        return overrideForbidden();
    const Checked checked = check(request.body, *options);
    if (!checked.issues.isEmpty())
        return refusedBy(checked.issues);
    return {200, {{"warnings",
                   QJsonArray::fromStringList(checked.warnings)}}};
}

ApiReply JobManager::create(const ApiRequest &request)
{
    const auto options = optionsOf(request.query);
    if (!options)
        return badOptions();
    if (options->overrideLimits && request.key.role != Role::Admin)
        return overrideForbidden();

    static const QRegularExpression name(
        QRegularExpression::anchoredPattern("[A-Za-z0-9._-]{1,128}"));
    QVariant idempotency;       // NULL without the header
    if (!request.idempotencyKeys.isEmpty()) {
        const QString value =
            QString::fromLatin1(request.idempotencyKeys.first());
        if (request.idempotencyKeys.size() != 1
                || !name.match(value).hasMatch())
            return apiError(400, "bad_request",
                            "Idempotency-Key is 1 to 128 of A-Z a-z 0-9 . _ -");
        idempotency = value;
    }
    const QString sha256 = hashOf(request.body);
    const QString asked = QStringLiteral("%1 %2 %3")
        .arg(options->timeoutSec).arg(options->replaceStreams)
        .arg(options->overrideLimits);
    // Before the limits and the room left: what was accepted cannot fail when
    // it is asked again
    if (idempotency.isValid()) {
        QSqlQuery query(store_.database());
        query.prepare("SELECT * FROM jobs WHERE created_by = :by "
                      "AND idempotency_key = :key");
        query.bindValue(":by", request.key.id);
        query.bindValue(":key", idempotency);
        run(query);
        if (query.next()) {
            if (query.value("sha256").toString() != sha256
                    || query.value("asked").toString() != asked)
                return apiError(409, "idempotency_conflict",
                                "the key was used for another request");
            return {200, jobJson(query.record(), true)};
        }
    }

    const Checked checked = check(request.body, *options);
    if (!checked.issues.isEmpty())
        return refusedBy(checked.issues);
    const auto [count, bytes] = stored();
    if (count >= caps_.stored
            || bytes > limits_.maxStorageBytes - request.body.size())
        return storageFull();

    const QString id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QSaveFile file(folderOf(id) + "/scenario.json");
    if (!QDir().mkpath(folderOf(id)) || !file.open(QIODevice::WriteOnly)
            || file.write(request.body) != request.body.size()
            || !file.commit()) {
        complain("a scenario cannot be written: " + file.errorString());
        removeFiles(id);
        return internalError();
    }

    const QJsonArray files{
        fileJson("scenario.json", request.body.size(), sha256)};
    const QJsonObject kept{
        {"timeout_sec", timeoutOf(*options, limits_)},
        {"replace_streams", options->replaceStreams},
        {"override_limits", options->overrideLimits}};
    QSqlQuery query(store_.database());
    query.prepare(
        "INSERT INTO jobs (id, created, created_by, state, sha256, options, "
        "asked, targets, issues, warnings, files, bytes, idempotency_key) "
        "VALUES (:id, :created, :by, 'draft', :sha256, :options, :asked, "
        ":targets, '[]', :warnings, :files, :bytes, :key)");
    query.bindValue(":id", id);
    query.bindValue(":created", QDateTime::currentSecsSinceEpoch());
    query.bindValue(":by", request.key.id);
    query.bindValue(":sha256", sha256);
    query.bindValue(":options", QString::fromUtf8(compact(kept)));
    query.bindValue(":asked", asked);
    query.bindValue(":targets", compact(checked.targets));
    query.bindValue(":warnings",
                    compact(QJsonArray::fromStringList(checked.warnings)));
    query.bindValue(":files", compact(files));
    query.bindValue(":bytes", bytesOf(files));
    query.bindValue(":key", idempotency);
    if (const auto failed = logAndRun(
            log_, "job_created",
            logFields(request.key.id, id, sha256, checked.targets,
                      options->overrideLimits),
            query)) {
        removeFiles(id);
        return *failed;
    }
    return {201, show(id).body};
}

ApiReply JobManager::list(const QUrlQuery &query) const
{
    int limit = kPageSize;
    if (query.hasQueryItem("limit")) {
        bool ok;
        limit = query.queryItemValue("limit").toInt(&ok);
        if (!ok || limit < 1 || limit > kPageSize)
            return apiError(400, "bad_request", "limit is 1 to 100");
    }
    qint64 before = std::numeric_limits<qint64>::max();
    if (query.hasQueryItem("before")) {
        QSqlQuery cursor(store_.database());
        cursor.prepare("SELECT rowid FROM jobs WHERE id = :id");
        cursor.bindValue(":id", query.queryItemValue("before",
                                                     QUrl::FullyDecoded));
        run(cursor);
        if (!cursor.next())
            return noSuchJob();
        before = cursor.value(0).toLongLong();
    }
    QSqlQuery rows(store_.database());
    rows.prepare("SELECT * FROM jobs WHERE rowid < :before "
                 "ORDER BY rowid DESC LIMIT :limit");
    rows.bindValue(":before", before);
    rows.bindValue(":limit", limit);
    run(rows);
    QJsonArray jobs;
    while (rows.next())
        jobs.append(jobJson(rows.record(), false));
    return {200, {{"jobs", jobs}}};
}

ApiReply JobManager::show(const QString &id) const
{
    const auto row = rowOf(id);
    if (!row)
        return noSuchJob();
    return {200, jobJson(*row, true)};
}

// In this order: the file is the one checked, the checks, job_started, the
// database, and only then the thread
ApiReply JobManager::start(const QString &id, const ApiKey &by)
{
    const auto row = rowOf(id);
    if (!row)
        return noSuchJob();
    const QJsonObject options = objectIn(row->value("options"));
    const bool override = options.value("override_limits").toBool();
    if (override && by.role != Role::Admin)
        return overrideForbidden();
    if (running_.count(id))
        return {202, jobJson(*row, true)};
    if (row->value("state").toString() != "draft")
        return apiError(409, "job_finished", "the job has ended");
    if (closing_)
        return apiError(503, "closing", "the Controller is closing");
    // Before its scenario is read and parsed, which takes long
    if (int(running_.size()) >= caps_.running)
        return apiError(429, "too_many_jobs", "too many jobs are running");

    const QString key = row->value("id").toString();    // of the table
    QFile file(folderOf(key) + "/scenario.json");
    const QByteArray body =
        file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    if (hashOf(body) != row->value("sha256").toString())
        return apiError(409, "scenario_changed",
                        "the stored scenario is not the one that was checked");
    QList<ValidationIssue> issues;
    const auto scenario = scenarioFromJson(body, &issues);
    if (!scenario)
        return refusedBy(issues);
    const int timeoutSec = options.value("timeout_sec").toInt();
    if (!override && limits_.maxDurationSec
            && timeoutSec > limits_.maxDurationSec)
        return refusedBy({overDuration(limits_.maxDurationSec)});
    // Its report has no size yet: those that run now may go over the limit
    if (stored().second > limits_.maxStorageBytes)
        return storageFull();

    auto job = std::make_unique<Job>();
    // How the scenario writes the agent of each port
    QHash<std::pair<QString, quint32>, QString> written;
    for (qsizetype p = 0; p < scenario->ports.size(); ++p) {
        const ScenarioPort &port = scenario->ports.at(p);
        const auto link = agents_.link(port.agent);
        if (!link)
            return refusedBy({unknownAgent(p)});
        // Again, it would make drone pause everybody at this address
        if (link->refused)
            return apiError(409, "agent_refused_token",
                            "drone refused the token of an agent: change it");
        const AgentRegistry::PortCopy copy =
            agents_.portCopy(port.agent, port.port);
        if (copy.answer != AgentRegistry::PortCopy::Found)
            return apiError(409, "agent_not_ready",
                            "which port is meant is not known: see the agent");
        job->agents.insert(port.agent, link->auth);
        job->ports.insert({link->id, copy.number});
        written.insert({link->id, copy.number}, port.agent);
    }
    // Also those that only receive: the second would clear the counts
    for (const auto &[other, running] : running_) {
        if (!running->ports.intersects(job->ports))
            continue;
        ApiReply reply = apiError(409, "port_in_use",
                                  "another job uses one of its ports");
        QJsonObject error = reply.body.value("error").toObject();
        error["job"] = other;
        reply.body["error"] = error;
        return reply;
    }
    // Who starts it uses its own leases of those ports, and nobody else's
    if (const auto refused = leases_.borrow(written, by.id,
                                            &job->options.borrowed, &job->lent))
        return *refused;

    job->scenario = *scenario;
    job->options.timeoutMs = timeoutSec * 1000;
    job->options.replaceStreams = options.value("replace_streams").toBool();
    job->options.leaseOwner = "controller job " + key.left(8);
    job->options.requireLease = true;   // or nothing would stop it if we die
    job->options.callTimeoutMs = kCallMs;
    job->options.maxBitsPerSec = maxBitsPerSec(override, limits_);
    job->options.ownStreamsOnly = true;
    job->reportBytes = caps_.reportBytes;
    job->log = logFields(*row, by.id);
    job->files = arrayIn(row->value("files"));

    if (!log_.append("job_started", job->log))
        return apiError(503, "audit_unavailable",
                        "the audit log cannot be written");
    QSqlQuery query(store_.database());
    query.prepare("UPDATE jobs SET state = 'running', started = :at, "
                  "started_by = :by WHERE id = :id");
    query.bindValue(":at", QDateTime::currentSecsSinceEpoch());
    query.bindValue(":by", by.id);
    query.bindValue(":id", key);
    if (!write(query)) {
        QJsonObject fields = job->log;
        fields["result"] = "failed";
        fields["code"] = "internal";
        if (!log_.append("job_ended", fields))
            complain("the end of job " + key + " cannot be logged");
        return internalError();
    }

    Job *thread = job.get();
    running_.emplace(key, std::move(job));
    leases_.lend(thread->lent, key);
    QObject::connect(thread, &QThread::finished, &context_,
                     [this, key] { ended(key); }, Qt::QueuedConnection);
    thread->tell = [this, key](bool counters) {
        QMetaObject::invokeMethod(&context_, [this, key, counters] {
            if (counters)
                tellCounters(key);
            else
                tellState(key);
        }, Qt::QueuedConnection);
    };
    thread->start();
    if (!thread->isRunning() && !thread->isFinished()) {
        thread->end.asked = 0;  // no thread: its leases are as they were
        ended(key);
    }
    tellState(key);
    return {202, show(key).body};
}

// Stopping is never refused: what cannot be written is told on stderr
ApiReply JobManager::stop(const QString &id, const ApiKey &by)
{
    const auto live = running_.find(id);
    if (live != running_.end() && !live->second->stopAsked) {
        Job &job = *live->second;
        job.stopAsked = true;
        job.cancel = true;  // first: neither the log nor the database delay it
        QJsonObject fields = job.log;
        fields["by"] = by.id;
        if (!log_.append("job_stop_requested", fields))
            complain("the stop of job " + live->first + " cannot be logged");
        QSqlQuery query(store_.database());
        query.prepare("UPDATE jobs SET stop_requested = 1 WHERE id = :id");
        query.bindValue(":id", live->first);
        write(query);
        tellState(live->first);
    }
    const auto row = rowOf(id);
    if (!row)
        return noSuchJob();
    if (!running_.count(id) && row->value("state").toString() == "draft") {
        if (!log_.append("job_stop_requested", logFields(*row, by.id)))
            complain("the stop of job " + id + " cannot be logged");
        QSqlQuery query(store_.database());
        query.prepare("UPDATE jobs SET state = 'cancelled', ended = :at, "
                      "stop_requested = 1 WHERE id = :id");
        query.bindValue(":at", QDateTime::currentSecsSinceEpoch());
        query.bindValue(":id", row->value("id"));
        if (!write(query))
            return internalError();
        tellState(id);
        events_.close(id, "ended");
    }
    return {202, show(id).body};
}

void JobManager::ended(const QString &id)
{
    const auto found = running_.find(id);
    if (found == running_.end())
        return;     // close() got there first
    Job &job = *found->second;
    job.wait();
    JobEnd end = std::move(job.end);
    if (job.cut) {
        end = JobEnd();
        end.state = QStringLiteral("lost");
        end.error = {};
    }

    QJsonObject fields = job.log;
    fields["result"] = end.state;
    if (!end.error.isEmpty())
        fields["code"] = end.error.value("code");
    if (!log_.append("job_ended", fields))
        complain("the end of job " + id + " cannot be logged");

    for (qsizetype i = 0; i < job.lent.size(); ++i) {
        const BorrowedLease &lent = job.options.borrowed.at(i);
        std::optional<QDeadlineTimer> returned;
        for (const ReturnedLease &back : std::as_const(end.returned))
            if (back.agent == lent.agent && back.portId == lent.portId)
                returned = back.expires;
        leases_.giveBack(job.lent.at(i), returned,
                         !end.asked || i < *end.asked);
    }

    QJsonArray files = job.files;
    for (const JobEnd::File &made : std::as_const(end.files)) {
        QSaveFile file(folderOf(id) + '/' + made.name);
        if (file.open(QIODevice::WriteOnly)
                && file.write(made.data) == made.data.size() && file.commit()) {
            files.append(fileJson(made.name, made.data.size(),
                                  QString::fromLatin1(made.sha256)));
        } else {
            complain("a report cannot be written: " + file.errorString());
            end.warnings.prepend(QStringLiteral("the report could not be "
                                                "written: %1 is not kept")
                                     .arg(made.name));
        }
    }

    QSqlQuery query(store_.database());
    query.prepare("UPDATE jobs SET state = :state, ended = :at, "
                  "error = :error, issues = :issues, warnings = :warnings, "
                  "files = :files, bytes = :bytes WHERE id = :id");
    query.bindValue(":state", end.state);
    query.bindValue(":at", QDateTime::currentSecsSinceEpoch());
    query.bindValue(":error", end.error.isEmpty()
        ? QVariant() : QVariant(QString::fromUtf8(compact(end.error))));
    query.bindValue(":issues", compact(end.issues));
    query.bindValue(":warnings", compact(QJsonArray::fromStringList(
                                     end.warnings.mid(0, kMaxWarnings))));
    query.bindValue(":files", compact(files));
    query.bindValue(":bytes", bytesOf(files));
    query.bindValue(":id", id);
    write(query);   // else it shows as lost, and is marked at the next start
    running_.erase(found);
    tellState(id);
    events_.close(id, "ended");
}

void JobManager::tellState(const QString &id)
{
    if (!events_.hasListeners(id))
        return;
    try {
        const ApiReply job = show(id);
        if (job.status == 200)
            events_.sendState(id, job.body);
    } catch (const std::exception &exception) {
        complain(QString("a job cannot be told: %1").arg(exception.what()));
    }
}

void JobManager::tellCounters(const QString &id)
{
    const auto live = running_.find(id);
    if (live == running_.end() || !events_.hasListeners(id))
        return;
    const auto [ports, at] = live->second->counters();
    if (ports.isArray())
        events_.sendStats(id, ports, at);
}

ApiReply JobManager::stats(const QString &id) const
{
    const auto row = rowOf(id);
    if (!row)
        return noSuchJob();
    const auto live = running_.find(id);
    return {200, {{"id", id},
                  {"state", jobJson(*row, false).value("state")},
                  {"ports", live == running_.end()
                                ? QJsonValue(QJsonValue::Null)
                                : live->second->counters().first}}};
}

ApiReply JobManager::artifacts(const QString &id) const
{
    const auto row = rowOf(id);
    if (!row)
        return noSuchJob();
    return {200, {{"id", id}, {"artifacts", arrayIn(row->value("files"))}}};
}

ApiReply JobManager::report(const QString &id) const
{
    const auto row = rowOf(id);
    if (!row)
        return noSuchJob();
    // The summary, if the whole one does not fit in an answer
    QString name;
    const QJsonArray files = arrayIn(row->value("files"));
    for (const QJsonValue &entry : files) {
        const QString found = entry.toObject().value("name").toString();
        if (found != "scenario.json")
            name = found;   // summary.json comes after report.json
    }
    if (name.isEmpty())
        return apiError(404, "no_report", "the job has no report");
    QFile file(folderOf(row->value("id").toString()) + '/' + name);
    if (!file.open(QIODevice::ReadOnly))
        throw std::runtime_error("a report cannot be read");
    return {200, QJsonDocument::fromJson(file.readAll()).object()};
}

ApiReply JobManager::remove(const QString &id, const ApiKey &by)
{
    const auto row = rowOf(id);
    if (!row)
        return noSuchJob();
    if (running_.count(id))
        return apiError(409, "job_running", "stop it first");
    const QString key = row->value("id").toString();    // of the table
    QSqlQuery query(store_.database());
    query.prepare("DELETE FROM jobs WHERE id = :id");
    query.bindValue(":id", key);
    if (const auto failed = logAndRun(log_, "job_deleted",
                                      logFields(*row, by.id), query))
        return *failed;
    removeFiles(key);
    events_.close(key, "deleted");
    return {204, {}};
}

ApiReply JobManager::canListen(const QString &id) const
{
    if (!rowOf(id))
        return noSuchJob();
    if (events_.isFull())
        return apiError(429, "too_many_listeners",
                        "too many are watching the jobs");
    return {200, {}};
}

void JobManager::listen(std::unique_ptr<QWebSocket> socket, QTcpSocket *tcp,
                        const QString &id, const QString &key)
{
    try {
        // Again: since it was accepted others may have come, or the job gone
        if (canListen(id).status != 200) {
            socket->abort();
            return;
        }
        const QJsonObject job = show(id).body;
        events_.add(std::move(socket), tcp, id, key);
        events_.sendState(id, job);
        if (running_.count(id))
            tellCounters(id);
        else if (job.value("state").toString() != "draft")
            events_.close(id, "ended");
    } catch (const std::exception &exception) {
        // The socket, if still here, goes with this call
        complain(QString("a job cannot be watched: %1").arg(exception.what()));
    }
}

bool JobManager::usesAgent(const QString &agentId) const
{
    for (const auto &[id, job] : running_)
        for (const auto &[agent, number] : std::as_const(job->ports))
            if (agent == agentId)
                return true;
    return false;
}
