/*
Copyright (C) 2010-2016 Srivats P.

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


#include "myservice.h"

#include "drone.h"

#if 0
#include <qglobal.h>
#include <qendian.h>
#include "qdebug.h"

#include "../common/protocollistiterator.h"
#include "../common/abstractprotocol.h"
#endif

#include "../common/enginecapabilities.h"
#include "../common/protocolmanager.h"
#include "../common/streambase.h"
#include "../rpc/pbrpccontroller.h"
#include "device.h"
#include "devicemanager.h"
#include "nicinventory.h"
#include "pcapbackend.h"
#include "portmanager.h"
#include "versioncheck.h"

#include <google/protobuf/io/coded_stream.h>
#include <google/protobuf/io/zero_copy_stream_impl_lite.h>

#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QStringList>
#include <QSysInfo>
#include <QThread>

#include <algorithm>
#include <cstdio>
#include <map>


extern Drone *drone;
#include "version.h"

namespace {

// A call with no controller (tests) is of a connection that is not known
quint64 connectionOf(::google::protobuf::RpcController *controller)
{
    return controller ?
        static_cast<PbRpcController*>(controller)->peer().connectionId : 0;
}

// The ids of a request, each one once and in the order they first come: an id
// repeated all over a 64 MiB request would ask for several GB of replies
template <typename Ids>
QList<int> uniqueIds(const Ids &ids)
{
    QList<int> unique;
    QSet<int> seen;
    for (const auto &item : ids) {
        const int id = int(item.id());
        if (seen.contains(id))
            continue;
        seen.insert(id);
        unique.append(id);
    }
    return unique;
}

// address:port of the caller, for the audit log; empty if it is not known
QString clientOf(::google::protobuf::RpcController *controller)
{
    if (!controller)
        return QString();
    const RpcPeer peer = static_cast<PbRpcController*>(controller)->peer();
    if (peer.address.isEmpty())
        return QString();
    // One arg(): an IPv6 address can have a scope, "%1"
    return QString(peer.address.contains(':') ? "[%1]:%2" : "%1:%2")
        .arg(peer.address, QString::number(peer.port));
}

// Who a clientOf() is for the limit of the audit log: its address without the
// port, an IPv6 one as its /64; empty if it cannot be understood
QString addressOf(const QString &client)
{
    QString address = client.left(client.lastIndexOf(':'));
    if (address.startsWith('['))
        address = address.mid(1).chopped(1);
    return peerKey(QHostAddress(address)).toString();
}

// A refusal of leaseRefusal() without its "Port N: " and its line feed; an
// owner in it may hold ": " too
QString reasonOf(const QString &note)
{
    return note.mid(note.indexOf(": ") + 2).chopped(1);
}

// Why a port of a server is not started while the TCP connections of 'port' run
QString takenByAstf(int port)
{
    return QString("the TCP connections of port %1 take the whole server")
        .arg(port);
}

QJsonArray arrayOf(const QList<int> &ports)
{
    QJsonArray array;
    for (int port : ports)
        array.append(port);
    return array;
}

// SHA-256 of the enabled streams of a port, in the order they are sent; *count
// is how many they are
QString streamsSha256(AbstractPort *port, int *count)
{
    QList<StreamBase*> enabled;
    for (int i = 0; i < port->streamCount(); i++)
        if (port->streamAtIndex(i)->isEnabled())
            enabled.append(port->streamAtIndex(i));
    std::stable_sort(enabled.begin(), enabled.end(),
                     StreamBase::StreamLessThan);
    *count = int(enabled.size());

    OstProto::StreamConfigList list;
    list.mutable_port_id()->set_id(port->id());
    for (const StreamBase *stream : std::as_const(enabled))
        stream->protoDataCopyInto(*list.add_stream());

    std::string bytes;
    {
        google::protobuf::io::StringOutputStream output(&bytes);
        google::protobuf::io::CodedOutputStream coded(&output);
        coded.SetSerializationDeterministic(true);
        if (!list.SerializeToCodedStream(&coded))
            return QString();
    }
    return QString::fromLatin1(QCryptographicHash::hash(
        QByteArray::fromStdString(bytes), QCryptographicHash::Sha256).toHex());
}

// agent_json: what this drone is. No name of the computer or of a user, and no
// path: any client may ask
QByteArray agentJson(const QList<AbstractPort*> &ports,
                     const QList<QReadWriteLock*> &locks)
{
    constexpr qsizetype kMaxInterrupted = 20;
    PortManager *manager = PortManager::instance();

    std::map<std::pair<QString, QString>, QJsonArray> enginePorts;
    QJsonArray nics;
    for (int id = 0; id < ports.size(); id++) {
        locks[id]->lockForRead();
        const EngineCapabilities caps = manager->backend(id)->capabilities();
        const QString name = ports[id]->name();
        locks[id]->unlock();
        enginePorts[{caps.engineId, caps.engineVersion}].append(id);
        QJsonObject nic = nicInfo(name).toJson();
        if (!nic.isEmpty()) {
            nic.insert("port_id", id);
            nics.append(nic);
        }
    }
    QJsonArray engines;
    for (const auto &[engine, ids] : enginePorts)
        engines.append(QJsonObject{{"engine_id", engine.first},
            {"engine_version", engine.second}, {"ports", ids}});

    QJsonArray excluded;
    for (const ExcludedPort &port : manager->excludedPorts())
        excluded.append(QJsonObject{{"name", port.name},
            {"description", port.description}, {"reason", port.reason}});

    const QList<InterruptedJob> &jobs = manager->interruptedJobs();
    const qsizetype shown = std::min(jobs.size(), kMaxInterrupted);
    QJsonArray interrupted;
    for (const InterruptedJob &job : jobs.first(shown)) {
        if (job.program.isEmpty()) {    // of a damaged record
            interrupted.append(QJsonObject());
            continue;
        }
        // only the name of the file: its folder often has that of the user
        const qsizetype slash = std::max(job.program.lastIndexOf('/'),
                                         job.program.lastIndexOf('\\'));
        interrupted.append(QJsonObject{{"port", job.port},
            {"program", job.program.mid(slash + 1)},
            {"started_at", job.startedAt.toUTC().toString(Qt::ISODate)}});
    }

    QJsonObject agent{
        {"drone_version", version},
        {"drone_revision", revision},
        {"os", QSysInfo::prettyProductName()},
        {"kernel", QSysInfo::kernelVersion()},
        {"arch", QSysInfo::currentCpuArchitecture()},
        {"engines", engines},
        {"nics", nics},
        {"excluded_ports", excluded},
        {"problems", QJsonArray::fromStringList(manager->problems())},
        {"interrupted_jobs", interrupted}};
    if (jobs.size() > shown)
        agent.insert("interrupted_jobs_omitted", jobs.size() - shown);
    return QJsonDocument(agent).toJson(QJsonDocument::Compact);
}

// For tx_error and stderr
QString cutReason(int seconds)
{
    return QString("stopped after %1 s, the limit of Safety/MaxDuration")
        .arg(seconds);
}

// Whether a stop is for that limit; null: for nothing
bool isLimit(const char *result)
{
    return qstrcmp(result, "limit") == 0;
}

void printCut(int portId, int seconds)
{
    fprintf(stderr, "Port %d: %s\n", portId, qPrintable(cutReason(seconds)));
}

} // namespace

MyService::MyService(std::function<qint64()> nowMs)
    : leases_(nowMs), nowMs_(std::move(nowMs))
{
    if (!nowMs_)
        nowMs_ = [] { return QDeadlineTimer::current().deadline(); };

    PortManager *portManager = PortManager::instance();
    int n = portManager->portCount();

    for (int i = 0; i < n; i++) {
        portInfo.append(portManager->port(i));
#if QT_VERSION >= 0x040400
        portLock.append(new QReadWriteLock(QReadWriteLock::Recursive));
#else
        portLock.append(new QReadWriteLock());
#endif
        ownerCapture_.append(false);
        txDeadline_.emplace_back(0);
        txCut_.append(false);
        stopAsked_.append(Asked());
        starting_.append(false);
        startNo_.append(0);
        logged_.emplace_back();
    }
}

MyService::~MyService()
{
    if (audit_) {   // the backends stop the ports anyway, with no record
        stopAll("drone_exit");
        audit_->append("closed", {{"version", QString(version)}});
    }
    while (!portLock.isEmpty())
        delete portLock.takeFirst();
    //! \todo Use a singleton destroyer instead 
    // http://www.research.ibm.com/designpatterns/pubs/ph-jun96.txt
    delete PortManager::instance();
}

void MyService::setSafetyPolicy(const SafetyPolicy &policy)
{
    safety_ = policy;
    for (AbstractPort *port : std::as_const(portInfo))
        port->setSafetyPolicy(policy);
}

void MyService::setAuditLog(std::unique_ptr<AuditLog> log)
{
    audit_ = std::move(log);
    if (audit_)
        for (AbstractPort *port : std::as_const(portInfo))
            port->keepTargetSummary();
}

void MyService::logEvent(const char *event, QJsonObject fields,
    const QString &client, const QString &owner)
{
    if (!audit_)
        return;
    if (!client.isEmpty())
        fields.insert("client", client);
    if (!owner.isEmpty())
        fields.insert("owner", owner);
    audit_->appendLimited(event, fields, addressOf(client));
}

void MyService::logRefused(int portId,
    ::google::protobuf::RpcController *controller, const QString &reason)
{
    logEvent("refused", {{"port", portId}, {"reason", reason}},
        clientOf(controller));
}

void MyService::logCapture(const char *event, int portId,
    ::google::protobuf::RpcController *controller)
{
    // Whose port it is, if it is not the caller's
    QString owner;
    if (leases_.access(portId, connectionOf(controller))
            != LeaseTable::Access::Owner)
        if (const auto holder = leases_.holder(portId))
            owner = holder->owner;
    logEvent(event, {{"port", portId}}, clientOf(controller), owner);
}

bool MyService::logStart(int portId,
    ::google::protobuf::RpcController *controller,
    const OstProto::AstfProfile *astf, QString *error)
{
    if (!audit_)
        return true;

    AbstractPort *port = portInfo[portId];
    TrafficBackend *backend = PortManager::instance()->backend(portId);

    // Null: of TCP connections; the last five, also where drone does not read
    // the frames of the port
    QJsonValue mode, streams, hash, first, targets, more, nonIp, unreadable;
    if (!astf) {
        OstProto::Port config;
        port->protoDataCopyInto(&config);
        mode = config.transmit_mode() == OstProto::kInterleavedTransmit
                   ? "interleaved" : "sequential";
        int count = 0;
        hash = streamsSha256(port, &count);
        streams = count;
        if (const TargetSummary *to = port->targetSummary()) {
            if (!to->first.isEmpty())
                first = to->first;
            targets = to->targets.size();
            more = to->more;
            nonIp = to->nonIp.size();
            unreadable = to->unreadable.size();
        }
    }

    QJsonObject fields{
        {"port", portId},
        {"port_name", QString::fromUtf8(port->name())},
        {"engine",
            astf ? "trex-astf" : backend->capabilities().engineId},
        {"mode", mode},
        {"streams", streams},
        {"streams_sha256", hash},
        {"first_target", first},
        {"targets", targets},
        {"more_targets", more},
        {"non_ip", nonIp},
        {"unreadable", unreadable}};
    if (astf) {
        fields.insert("ports", arrayOf(backend->astfPorts()));
        fields.insert("astf", QJsonObject{
            {"client_net", QString::fromStdString(astf->client_net())},
            {"server_net", QString::fromStdString(astf->server_net())},
            {"connections_per_sec", astf->connections_per_sec()},
            {"duration_sec", astf->duration_sec()},
            {"request_bytes", qint64(astf->request_bytes())},
            {"response_bytes", qint64(astf->response_bytes())},
            {"server_port", qint64(astf->server_port())}});
    }
    const QString client = clientOf(controller);
    if (!client.isEmpty())
        fields.insert("client", client);
    if (const auto holder = leases_.holder(portId))
        fields.insert("owner", holder->owner);
    if (!audit_->append("start", fields, error))
        return false;

    Logged &logged = logged_[portId];
    logged.result = nullptr;
    logged.client.clear();
    logged.open = true;
    return true;
}

void MyService::logStopCause(int portId, const char *result,
    const QString &client)
{
    logStop(portId);    // what was over before is not of who comes now
    Logged &logged = logged_[portId];
    if (logged.open && !logged.result) {
        logged.result = result;
        logged.client = client;
    }
}

void MyService::logStop(int portId, const QString &error)
{
    Logged &logged = logged_[portId];
    if (!logged.open)
        return;
    TrafficBackend *backend = PortManager::instance()->backend(portId);
    const JobState state = backend->state();
    // With an error it is over, whatever the engine still says
    if (error.isEmpty() && (state == JobState::Preparing
            || state == JobState::Running || state == JobState::Stopping))
        return;
    logged.open = false;

    const QString why = error.isEmpty() ? backend->failure() : error;
    const bool failed = !why.isEmpty() || state == JobState::Failed;
    // What drone asked it to stop for goes before who came after. Read after
    // the state: a request is kept by the time its transmit is seen over
    const Asked asked = askedToStop(portId);
    const char *result = asked.result ? asked.result : logged.result;
    const QString &client = asked.result ? asked.client : logged.client;
    QJsonObject fields{
        {"port", portId},
        {"result", failed ? "failed" : result ? result : "completed"}};
    if (!client.isEmpty())
        fields.insert("client", client);
    if (!why.isEmpty())
        fields.insert("error", why);
    audit_->append("stop", fields);     // stopping does not depend on it
}

void MyService::CallMethod(const ::google::protobuf::MethodDescriptor *method,
    ::google::protobuf::RpcController *controller,
    const ::google::protobuf::Message *request,
    ::google::protobuf::Message *response,
    ::google::protobuf::Closure *done)
{
    // Read now: done->Run() deletes the controller
    const quint64 connection = connectionOf(controller);
    leases_.callStarted(connection);
    OstProto::OstService::CallMethod(method, controller, request, response,
                                     done);
    leases_.callEnded(connection);
}

QString MyService::leaseRefusal(int portId,
    ::google::protobuf::RpcController *controller, OstProto::Ack *ack)
{
    switch (leases_.access(portId, connectionOf(controller))) {
    case LeaseTable::Access::Free:
    case LeaseTable::Access::Owner:
        break;
    case LeaseTable::Access::Lost:
        ack->set_error_code("lease_expired");
        return QString("Port %1: the lease expired or was taken away\n")
                   .arg(portId);
    case LeaseTable::Access::Leased: {
        // A lease that was lost is what the caller has to know first
        if (ack->error_code() != "lease_expired")
            ack->set_error_code("port_leased");
        const auto holder = leases_.holder(portId);
        if (!holder)
            return QString("Port %1: being stopped after its lease\n")
                       .arg(portId);
        // One arg() call: the owner may hold a "%1"
        return QString("Port %1: leased by \"%2\"\n")
                   .arg(QString::number(portId), holder->owner);
    }
    }
    return QString();
}

bool MyService::refusedByLease(int portId,
    ::google::protobuf::RpcController *controller, OstProto::Ack *ack)
{
    const QString notes = leaseRefusal(portId, controller, ack);
    if (notes.isEmpty())
        return false;
    ack->set_status(OstProto::Ack::kRpcError);
    ack->set_notes(notes.toStdString());
    return true;
}

void MyService::acquireLease(::google::protobuf::RpcController* controller,
    const ::OstProto::LeaseRequest* request,
    ::OstProto::LeaseReply* response,
    ::google::protobuf::Closure* done)
{
    const quint64 connection = connectionOf(controller);
    const int ttlMs = int(qMin<quint32>(request->ttl_ms(),
                                        LeaseTable::kMaxTtlMs));
    LeaseTable::Grant grant;

    qDebug("In %s", Q_FUNC_INFO);

    if (request->has_lease_id()) {
        grant = leases_.renew(
            QByteArray::fromStdString(request->lease_id()), ttlMs, connection);
    }
    else {
        const QList<int> ports = uniqueIds(request->port_id());
        for (int portId : ports) {
            if ((portId < 0) || (portId >= portInfo.size())) {
                grant.code = "invalid_request";
                grant.error = QString("Port %1: no such port").arg(portId);
                break;
            }
        }
        if (grant.code.isEmpty())
            grant = leases_.acquire(ports,
                QString::fromStdString(request->owner()), ttlMs, connection);

        // Reserved first and looked at after: no transmit comes in between
        for (int portId : std::as_const(grant.ports)) {
            QWriteLocker lock(portLock[portId]);
            ownerCapture_[portId] = false;  // of an older owner
            // Who did not reserve it is not to be stopped when it expires
            if (grant.code.isEmpty() && portInfo[portId]->isTransmitOn()) {
                grant.code = "port_busy";
                grant.error = QString("Port %1: transmitting without a lease")
                                  .arg(portId);
            }
        }
        if (grant.code == "port_busy")
            leases_.release(grant.id);
        else if (grant.code.isEmpty()) {
            leases_.confirm(grant.id);
            logEvent("lease",
                {{"ports", arrayOf(grant.ports)}, {"ttl_ms", grant.ttlMs}},
                clientOf(controller), grant.owner);
        }
    }

    if (grant.code.isEmpty()) {
        response->set_lease_id(grant.id.constData(), size_t(grant.id.size()));
        response->set_ttl_ms(quint32(grant.ttlMs));
    }
    else {
        response->set_error_code(grant.code.toStdString());
        response->set_notes(grant.error.toStdString());
    }
    done->Run();
}

void MyService::releaseLease(::google::protobuf::RpcController* controller,
    const ::OstProto::LeaseRequest* request,
    ::OstProto::Ack* response,
    ::google::protobuf::Closure* done)
{
    QString notes;

    qDebug("In %s", Q_FUNC_INFO);

    if (request->take_away()) {
        const QList<int> ports = uniqueIds(request->port_id());
        for (int portId : ports)
            if ((portId < 0) || (portId >= portInfo.size()))
                notes += QString("Port %1: no such port\n").arg(portId);

        const auto *call = static_cast<PbRpcController*>(controller);
        const RpcPeer peer = call ? call->peer() : RpcPeer();
        // One arg(): an IPv6 address can have a scope, "%1"
        QList<Stopping> taken = stopping(leases_.takeAway(ports),
            QString("taken away by %1:%2")
                .arg(peer.address, QString::number(peer.port)),
            "lease_taken", clientOf(controller));
        stopBroken(taken, -1);  // in the thread of its connection: it waits
    }
    else {
        LeaseTable::Broken released;
        if (leases_.release(
                QByteArray::fromStdString(request->lease_id()), &released))
            logEvent("lease_released", {{"ports", arrayOf(released.ports)}},
                clientOf(controller), released.owner);
        else {
            response->set_error_code("lease_expired");
            notes = "the lease expired or does not exist";
        }
    }

    if (notes.isEmpty())
        response->set_status(OstProto::Ack::kRpcSuccess);
    else {
        response->set_status(OstProto::Ack::kRpcError);
        response->set_notes(notes.toStdString());
    }
    done->Run();
}

void MyService::expireLeases()
{
    expiring_ += stopping(leases_.takeExpired(), "expired", "lease_expired");
    stopBroken(expiring_, kPortWaitMs);
}

void MyService::everySecond()
{
    expireLeases();
    if (audit_) {
        // What ended on its own; a busy port is looked at in a second
        for (int portId = 0; portId < portInfo.size(); portId++) {
            if (logged_[portId].open && portLock[portId]->tryLockForWrite(0)) {
                logStop(portId);
                portLock[portId]->unlock();
            }
        }
        audit_->everySecond();
    }
    if (!safety_.maxTransmitSeconds)
        return;

    QList<int> timed;
    for (int portId = 0; portId < portInfo.size(); portId++)
        if (txDeadline_[portId])
            timed.append(portId);
    QList<int> busy;    // their deadline stays: tried again in a second
    stopPorts(timed,
        // A transmit started meanwhile has its own deadline
        [this](int portId) {
            const qint64 deadline = txDeadline_[portId];
            return deadline && nowMs_() >= deadline;
        },
        [](int) { return Asked{"limit", {}}; },
        [](int) {}, kPortWaitMs, &busy);
    fflush(stderr);
}

qint64 MyService::transmitDeadline() const
{
    return nowMs_() + safety_.maxTransmitSeconds * 1000LL;
}

void MyService::askToStop(int portId, const std::function<bool(int)> &due,
    const Asked &why, bool tell)
{
    QMutexLocker lock(&stopLock_);
    if (starting_.at(portId))
        return;
    TrafficBackend *backend = PortManager::instance()->backend(portId);
    // The start of an engine is not time of its transmit
    if (isLimit(why.result) && txDeadline_[portId] && backend->isStarting()) {
        txDeadline_[portId] = transmitDeadline();
        return;
    }
    if (!due(portId))
        return;
    if (tell)
        portInfo[portId]->setStopWanted(true);
    // The first reason stays until the cut is noted
    if (backend->requestStop() && !stopAsked_.at(portId).result)
        stopAsked_[portId] = why;
}

MyService::Asked MyService::askedToStop(int portId)
{
    QMutexLocker lock(&stopLock_);
    return stopAsked_.at(portId);
}

QList<int> MyService::stopPorts(const QList<int> &ports,
    const std::function<bool(int)> &due,
    const std::function<Asked(int)> &why,
    const std::function<void(int)> &stopped,
    int waitMs, QList<int> *busy)
{
    // All asked to stop first, with no lock of any, so that they stop side by
    // side whatever holds them
    for (int portId : ports)
        askToStop(portId, due, why(portId), waitMs >= 0);

    PortManager *manager = PortManager::instance();
    QList<int> wereSending, cut;
    for (int portId : ports) {
        if (!due(portId))
            continue;
        if (!portLock[portId]->tryLockForWrite(waitMs)) {
            busy->append(portId);
            continue;
        }
        BackendResult result;
        if (due(portId)) {  // again: it may have started while waited for
            const Asked wanted = why(portId);
            const Asked asked = askedToStop(portId);
            // What cuts it: what it was asked to stop for, even if it is over
            // by now
            const char *cause = asked.result ? asked.result
                : portInfo[portId]->isTransmitOn() ? wanted.result : nullptr;
            // One whose time is up and that ended on its own is left alone
            if (cause || !isLimit(wanted.result)) {
                logStopCause(portId, wanted.result, wanted.client);
                result = manager->backend(portId)->stop();
                stopped(portId);
            }
            logStop(portId);
            {
                QMutexLocker lock(&stopLock_);
                stopAsked_[portId] = {};
            }
            if (isLimit(cause)) {
                txCut_[portId] = true;
                cut.append(portId);
            }
            if (isLimit(cause) || isLimit(wanted.result))
                txDeadline_[portId] = 0;
            if (cause)
                wereSending.append(portId);
        }
        portInfo[portId]->setStopWanted(false);
        portLock[portId]->unlock();
        if (!result.ok)     // not qWarning: drone silences it without -d
            fprintf(stderr, "Port %d: %s\n", portId, qPrintable(result.error));
    }
    for (int portId : std::as_const(cut))
        printCut(portId, safety_.maxTransmitSeconds);
    return wereSending;
}

void MyService::connectionClosed(quint64 connectionId)
{
    leases_.connectionClosed(connectionId);
}

QList<MyService::Stopping> MyService::stopping(
    const QList<LeaseTable::Broken> &broken, const QString &how,
    const char *result, const QString &client)
{
    QList<Stopping> leases;
    for (const LeaseTable::Broken &lease : broken) {
        logEvent(result, {{"ports", arrayOf(lease.ports)}}, client,
            lease.owner);
        leases.append({lease, how, result, client, lease.ports, {}});
    }
    return leases;
}

void MyService::stopBroken(QList<Stopping> &leases, int waitMs)
{
    if (leases.isEmpty())
        return;

    QList<int> ports;
    for (const Stopping &stop : std::as_const(leases))
        ports += stop.left;

    QList<int> busy;
    const QList<int> sending = stopPorts(ports,
        [](int) { return true; },
        [&leases](int portId) {
            for (const Stopping &stop : std::as_const(leases))
                if (stop.left.contains(portId))
                    return Asked{stop.result, stop.client};
            return Asked();
        },
        [this](int portId) {
            if (ownerCapture_[portId]) {
                portInfo[portId]->stopCapture();
                ownerCapture_[portId] = false;
            }
        }, waitMs, &busy);
    // Also after a failed stop: the port would never have an owner again. A
    // busy one stays without one until it is stopped
    ports.removeIf([&busy](int portId) { return busy.contains(portId); });
    leases_.stopped(ports);

    for (auto stop = leases.begin(); stop != leases.end(); ) {
        for (int portId : std::as_const(stop->left))
            if (sending.contains(portId))
                stop->sending.append(portId);
        stop->left.removeIf([&busy](int portId) {
            return !busy.contains(portId);
        });
        if (!stop->left.isEmpty()) {
            ++stop;
            continue;
        }

        QStringList all, stopped;
        for (int portId : std::as_const(stop->lease.ports)) {
            all << QString::number(portId);
            if (stop->sending.contains(portId))
                stopped << QString::number(portId);
        }
        QString line = QString("Lease of \"%1\" on port %2 %3")
                           .arg(stop->lease.owner, all.join(", "), stop->how);
        if (!stopped.isEmpty())
            line += ": stopped port " + stopped.join(", ");
        fprintf(stderr, "%s\n", qPrintable(line));
        stop = leases.erase(stop);
    }
    fflush(stderr);
}

void MyService::getPortIdList(::google::protobuf::RpcController* /*controller*/,
    const ::OstProto::Void* /*request*/,
    ::OstProto::PortIdList* response,
    ::google::protobuf::Closure* done)
{
    qDebug("In %s", Q_FUNC_INFO);

    // No locks are needed here because the list does not change
    // and neither does the port_id

    for (int i = 0; i < portInfo.size(); i++)
    {
        ::OstProto::PortId    *p;

        p = response->add_port_id();
        p->set_id(portInfo[i]->id());
    }

    done->Run();
}

void MyService::getPortConfig(::google::protobuf::RpcController* /*controller*/,
    const ::OstProto::PortIdList* request,
    ::OstProto::PortConfigList* response,
    ::google::protobuf::Closure* done)
{
    qDebug("In %s", Q_FUNC_INFO);

    for (int id : uniqueIds(request->port_id()))
    {
        if ((id >= 0) && (id < portInfo.size()))
        {
            OstProto::Port    *p;

            p = response->add_port();
            portLock[id]->lockForRead();
            portInfo[id]->protoDataCopyInto(p);
            portLock[id]->unlock();
        }
        // XXX: no way to inform RPC caller of an invalid port!
    }

    done->Run();
}

void MyService::getCapabilities(::google::protobuf::RpcController* /*controller*/,
    const ::OstProto::PortIdList* request,
    ::OstProto::PortCapabilitiesList* response,
    ::google::protobuf::Closure* done)
{
    qDebug("In %s", Q_FUNC_INFO);

    if (request->port_id().empty())
        response->set_agent_json(agentJson(portInfo, portLock).toStdString());

    for (int id : uniqueIds(request->port_id()))
    {
        if ((id >= 0) && (id < portInfo.size()))
        {
            portLock[id]->lockForRead();
            const EngineCapabilities caps =
                PortManager::instance()->backend(id)->capabilities();
            portLock[id]->unlock();
            auto *port = response->add_port_capabilities();
            port->mutable_port_id()->set_id(id);
            port->set_manifest_json(QJsonDocument(caps.toJson())
                .toJson(QJsonDocument::Compact).toStdString());
        }
    }

    done->Run();
}

void MyService::modifyPort(::google::protobuf::RpcController* controller,
    const ::OstProto::PortConfigList* request,
    ::OstProto::Ack *response,
    ::google::protobuf::Closure* done)
{
    bool error = false;
    QString notes;

    // notification needs to be on heap because signal/slot is across threads!
    OstProto::Notification *notif = new OstProto::Notification;

    qDebug("In %s", Q_FUNC_INFO);

    for (int i = 0; i < request->port_size(); i++)
    {
        OstProto::Port port;
        int id;

        port = request->port(i);
        id = port.port_id().id();
        if ((id >= 0) && (id < portInfo.size()))
        {
            bool dirty;

            portLock[id]->lockForWrite();
            const QString refusal = leaseRefusal(id, controller, response);
            if (!refusal.isEmpty()) {
                portLock[id]->unlock();
                error = true;
                notes += refusal;
                continue;
            }
            if (!portInfo[id]->canModify(port, &dirty)) {
                portLock[id]->unlock();
                qDebug("Port %d cannot be modified - stop tx and retry", id);
                error = true;
                notes += QString("Port %1 modify: operation disallowed on "
                                 "transmitting port\n").arg(id);
                continue;
            }

            portInfo[id]->modify(port);
            portLock[id]->unlock();
            notif->mutable_port_id_list()->add_port_id()->set_id(id);
        }
        else {
            error = true;
            notes += QString("Port %1 modify: invalid port\n").arg(id);
        }
    }

    if (error) {
        response->set_status(OstProto::Ack::kRpcError);
        response->set_notes(notes.toStdString());
    }
    else
        response->set_status(OstProto::Ack::kRpcSuccess);
    done->Run();

    if (notif->port_id_list().port_id_size()) {
        notif->set_notif_type(OstProto::portConfigChanged);
        emit notification(notif->notif_type(), SharedProtobufMessage(notif));
    }
    else
        delete notif;
}

void MyService::getStreamIdList(::google::protobuf::RpcController* controller,
    const ::OstProto::PortId* request,
    ::OstProto::StreamIdList* response,
    ::google::protobuf::Closure* done)
{
    int portId;

    qDebug("In %s", Q_FUNC_INFO);

    portId = request->id();
    if ((portId < 0) || (portId >= portInfo.size()))
        goto _invalid_port;

    response->mutable_port_id()->set_id(portId);
    portLock[portId]->lockForRead();
    for (int i = 0; i < portInfo[portId]->streamCount(); i++)
    {
        OstProto::StreamId    *s;

        s = response->add_stream_id();
        s->set_id(portInfo[portId]->streamAtIndex(i)->id());
    }
    portLock[portId]->unlock();

    done->Run();
    return;

_invalid_port:
    controller->SetFailed(QString("Port %1 get stream id list: invalid port")
                            .arg(portId).toStdString());
    done->Run();
}

void MyService::getStreamConfig(::google::protobuf::RpcController* controller,
    const ::OstProto::StreamIdList* request,
    ::OstProto::StreamConfigList* response,
    ::google::protobuf::Closure* done)
{
    int portId;

    qDebug("In %s", Q_FUNC_INFO);

    portId = request->port_id().id();
    if ((portId < 0) || (portId >= portInfo.size()))
        goto _invalid_port;

    response->mutable_port_id()->set_id(portId);
    portLock[portId]->lockForRead();
    for (int id : uniqueIds(request->stream_id()))
    {
        StreamBase          *stream;
        OstProto::Stream    *s;

        stream = portInfo[portId]->stream(id);
        if (!stream)
            continue;        //! XXX: no way to inform RPC caller of invalid stream id

        s = response->add_stream();
        stream->protoDataCopyInto(*s);
    }
    portLock[portId]->unlock();

    done->Run();
    return;

_invalid_port:
    controller->SetFailed(QString("Port %1 get stream config: invalid port")
                            .arg(portId).toStdString());
    done->Run();
}

void MyService::addStream(::google::protobuf::RpcController* controller,
    const ::OstProto::StreamIdList* request,
    ::OstProto::Ack* response,
    ::google::protobuf::Closure* done)
{
    bool error = false;
    QString notes;
    int portId;

    qDebug("In %s", Q_FUNC_INFO);

    portId = request->port_id().id();
    if ((portId < 0) || (portId >= portInfo.size()))
        goto _invalid_port;

    portLock[portId]->lockForWrite();
    if (refusedByLease(portId, controller, response))
        goto _unlock;
    if (portInfo[portId]->isTransmitOn())
        goto _port_busy;

    for (int i = 0; i < request->stream_id_size(); i++)
    {
        StreamBase    *stream;

        // If stream with same id as in request exists already ==> error!!
        stream = portInfo[portId]->stream(request->stream_id(i).id());
        if (stream) {
            error = true;
            notes += QString("Port %1 Stream %2 add stream: "
                             "stream already exists\n")
                        .arg(portId).arg(request->stream_id(i).id());
            continue;
        }

        // Append a new "default" stream - actual contents of the new stream is
        // expected in a subsequent "modifyStream" request - set the stream id
        // now itself however!!!
        stream = new StreamBase(portId);
        stream->setId(request->stream_id(i).id());
        portInfo[portId]->addStream(stream);
    }
    portLock[portId]->unlock();

    if (error) {
        response->set_status(OstProto::Ack::kRpcError);
        response->set_notes(notes.toStdString());
    }
    else
        response->set_status(OstProto::Ack::kRpcSuccess);
    done->Run();
    return;

_port_busy:
    controller->SetFailed(QString("Port %1 add stream: operation disallowed on "
                                  "transmitting port")
                            .arg(portId).toStdString());
_unlock:
    portLock[portId]->unlock();
    goto _exit;

_invalid_port:
    controller->SetFailed(QString("Port %1 add stream: invalid port")
                            .arg(portId).toStdString());
_exit:
    done->Run();
}

void MyService::deleteStream(::google::protobuf::RpcController* controller,
    const ::OstProto::StreamIdList* request,
    ::OstProto::Ack* response,
    ::google::protobuf::Closure* done)
{
    bool error = false;
    QString notes;
    int portId;

    qDebug("In %s", Q_FUNC_INFO);

    portId = request->port_id().id();
    if ((portId < 0) || (portId >= portInfo.size()))
        goto _invalid_port;

    portLock[portId]->lockForWrite();
    if (refusedByLease(portId, controller, response))
        goto _unlock;
    if (portInfo[portId]->isTransmitOn())
        goto _port_busy;

    for (int i = 0; i < request->stream_id_size(); i++) {
        if (!portInfo[portId]->deleteStream(request->stream_id(i).id())) {
            error = true;
            notes += QString("Port %1 Stream %2 stream delete: "
                             "stream not found\n")
                        .arg(portId).arg(request->stream_id(i).id());
        }
    }
    portLock[portId]->unlock();

    if (error) {
        response->set_status(OstProto::Ack::kRpcError);
        response->set_notes(notes.toStdString());
    }
    else
        response->set_status(OstProto::Ack::kRpcSuccess);
    done->Run();
    return;

_port_busy:
    controller->SetFailed(QString("Port %1 delete stream: operation disallowed "                                  "on transmitting port")
                            .arg(portId).toStdString());
_unlock:
    portLock[portId]->unlock();
    goto _exit;
_invalid_port:
    controller->SetFailed(QString("Port %1 delete stream: invalid port")
                            .arg(portId).toStdString());
_exit:
    done->Run();
}

void MyService::modifyStream(::google::protobuf::RpcController* controller,
    const ::OstProto::StreamConfigList* request,
    ::OstProto::Ack* response,
    ::google::protobuf::Closure* done)
{
    bool error = false;
    QString notes;
    int    portId;

    qDebug("In %s", Q_FUNC_INFO);

    portId = request->port_id().id();
    if ((portId < 0) || (portId >= portInfo.size()))
        goto _invalid_port;

    portLock[portId]->lockForWrite();
    if (refusedByLease(portId, controller, response))
        goto _unlock;
    if (portInfo[portId]->isTransmitOn())
        goto _port_busy;

    for (int i = 0; i < request->stream_size(); i++)
    {
        quint32 sid = request->stream(i).stream_id().id();
        StreamBase *stream = portInfo[portId]->stream(sid);
        if (stream)
        {
            stream->protoDataCopyFrom(request->stream(i));
            portInfo[portId]->setDirty();
        }
        else {
            error = true;
            notes += QString("Port %1 Stream %2 modify stream: "
                             "stream not found\n").arg(portId).arg(sid);
        }
    }
    portLock[portId]->unlock();

    if (error) {
        response->set_status(OstProto::Ack::kRpcError);
        response->set_notes(notes.toStdString());
    }
    else
        response->set_status(OstProto::Ack::kRpcSuccess);
    done->Run();
    return;

_port_busy:
    controller->SetFailed(QString("Port %1 modify stream: operation disallowed "                                  "on transmitting port")
                            .arg(portId).toStdString());
_unlock:
    portLock[portId]->unlock();
    goto _exit;
_invalid_port:
    controller->SetFailed(QString("Port %1 modify stream: invalid port")
                            .arg(portId).toStdString());
_exit:
    done->Run();
}

void MyService::startTransmit(::google::protobuf::RpcController* controller,
    const ::OstProto::PortIdList* request,
    ::OstProto::Ack* response,
    ::google::protobuf::Closure* done)
{
    bool error = false;
    QString notes;

    qDebug("In %s", Q_FUNC_INFO);

    // XXX: stream stats uses port tx duration to calculate per stream
    // rates; tx duration is for the last tx run only - so stream stats
    // should also correspond to the last run only.
    // Hence clear stream stats before Tx.
    // XXX: clear stream stats on ALL ports in user provided list before
    // starting Tx on any of them
    const QList<int> portIds = uniqueIds(request->port_id());
    // Under the write lock of the port: why it is not started; empty if it may
    const auto refusalOf = [this, controller, response](int portId) {
        QString refusal = leaseRefusal(portId, controller, response);
        const int astf =
            PortManager::instance()->backend(portId)->astfPort();
        if (refusal.isEmpty() && astf >= 0)
            refusal = QString("Port %1: ").arg(portId) + takenByAstf(astf)
                + "\n";
        return refusal;
    };
    QList<int> refused;     // nothing of them is touched
    for (int portId : portIds)
    {
        if ((portId < 0) || (portId >= portInfo.size())) {
            error = true;
            notes += QString("Port %1 start transmit: invalid port\n")
                        .arg(portId);
            logRefused(portId, controller, "invalid port");
            continue;
        }

        portLock[portId]->lockForWrite();
        const QString refusal = refusalOf(portId);
        if (!refusal.isEmpty()) {
            logRefused(portId, controller, reasonOf(refusal));
            portLock[portId]->unlock();
            error = true;
            notes += refusal;
            refused.append(portId);
            continue;
        }
        portInfo[portId]->resetStreamStatsAll();
        portLock[portId]->unlock();
        // Also what this port sent and others received
        StreamTiming::instance()->newJob(uint(portId));
    }

    // By this call, their engine not up yet: port and which of its starts
    QList<std::pair<int, int>> starting;
    for (int portId : portIds)
    {
        if ((portId < 0) || (portId >= portInfo.size())
                || refused.contains(portId)) {
            continue;
        }

        BackendResult result;
        portLock[portId]->lockForWrite();
        // Asked again: it may have changed since the first pass
        const QString refusal = refusalOf(portId);
        if (!refusal.isEmpty()) {
            logRefused(portId, controller, reasonOf(refusal));
            portLock[portId]->unlock();
            error = true;
            notes += refusal;
            continue;
        }
        TrafficBackend *backend = PortManager::instance()->backend(portId);
        bool cut = false;   // the transmit before this one
        // A port that transmits is left alone: its packet list is in use
        if (backend->state() != JobState::Running) {
            logStop(portId);    // a transmit that is over goes before the next
            result = startPrepared(portId, backend->prepare(), controller,
                                   &starting, &cut);
        }
        portLock[portId]->unlock();
        if (cut) {
            printCut(portId, safety_.maxTransmitSeconds);
            fflush(stderr);
        }

        const QString text = result.ok ? result.warning : result.error;
        if (!text.isEmpty()) {
            error = true;
            notes += QString("Port %1: ").arg(portId) + text + "\n";
        }
    }

    if (!starting.isEmpty()) {
        const QString failed = waitForEngines(starting, controller, response);
        error = error || !failed.isEmpty();
        notes += failed;
    }

    if (error) {
        response->set_status(OstProto::Ack::kRpcError);
        response->set_notes(notes.toStdString());
    }
    else
        response->set_status(OstProto::Ack::kRpcSuccess);

    done->Run();
}

BackendResult MyService::startPrepared(int portId, BackendResult prepared,
    ::google::protobuf::RpcController *controller,
    QList<std::pair<int, int>> *starting, bool *cut,
    const OstProto::AstfProfile *astf)
{
    TrafficBackend *backend = PortManager::instance()->backend(portId);
    BackendResult result = prepared;
    if (!result.ok)
        logRefused(portId, controller, result.error);
    QString why;
    if (result.ok && !logStart(portId, controller, astf, &why))
        result = {false, QString("the audit log cannot be written "
                                 "(%1): nothing is sent").arg(why), {}};
    if (!result.ok)
        return result;

    // What was asked of the transmit before is not of this one: taken back
    // before it starts, never after, as a lease that breaks may have asked this
    // one by then
    {
        QMutexLocker lock(&stopLock_);
        *cut = isLimit(stopAsked_.at(portId).result);
        stopAsked_[portId] = {};
        txDeadline_[portId] = 0;
        portInfo[portId]->setStopWanted(false);
        starting_[portId] = true;
    }
    if (*cut)   // still told if this one does not start
        txCut_[portId] = true;
    const BackendResult started = backend->start();
    {
        QMutexLocker lock(&stopLock_);
        starting_[portId] = false;
    }
    if (!started.ok) {
        logStop(portId, started.error);
        return started;
    }
    // Only here: Safety/MaxDuration counts from a start
    txCut_[portId] = false;
    if (safety_.maxTransmitSeconds)
        txDeadline_[portId] = transmitDeadline();
    startNo_[portId]++;
    if (backend->isStarting())
        starting->append({portId, startNo_.at(portId)});
    return result;
}

void MyService::startAstf(::google::protobuf::RpcController* controller,
    const ::OstProto::AstfRequest* request,
    ::OstProto::Ack* response,
    ::google::protobuf::Closure* done)
{
    qDebug("In %s", Q_FUNC_INFO);

    PortManager *manager = PortManager::instance();
    const int portId = int(request->port_id().id());
    QList<int> ports;   // of the server: the connections take all of them
    QString refusal;    // why it is not started
    if ((portId < 0) || (portId >= portInfo.size())) {
        refusal = "invalid port";
    } else {
        QReadLocker lock(portLock[portId]);
        ports = manager->backend(portId)->astfPorts();
        if (ports.isEmpty())
            refusal = "its engine has no TCP connections";
    }
    if (!refusal.isEmpty())
        logRefused(portId, controller, refusal);

    QList<std::pair<int, int>> starting;
    bool cut = false;
    if (refusal.isEmpty()) {
        if (!ports.contains(portId))
            ports.append(portId);
        std::sort(ports.begin(), ports.end());  // the order of the locks
        std::deque<QWriteLocker> locks;
        for (int id : std::as_const(ports))
            locks.emplace_back(portLock[id]);

        // Connection 0: who lost a lease of another port has nothing to release
        const auto leased = std::find_if(ports.cbegin(), ports.cend(),
            [this, portId](int id) {
                return id != portId
                    && leases_.access(id, 0) != LeaseTable::Access::Free;
            });
        const auto sending = std::find_if(ports.cbegin(), ports.cend(),
            [this](int id) { return portInfo[id]->isTransmitOn(); });
        QString lost;
        if (leases_.access(portId, connectionOf(controller))
                == LeaseTable::Access::Free) {
            response->set_error_code("lease_required");
            refusal = "TCP connections need a lease of the port";
        } else if (!(lost = leaseRefusal(portId, controller, response))
                        .isEmpty()) {
            refusal = reasonOf(lost);
        } else if (leased != ports.cend()) {
            response->set_error_code("port_leased");
            refusal = QString("TCP connections take the whole server: port %1 "
                              "has to be released").arg(*leased);
        } else if (const int astf = manager->backend(portId)->astfPort();
                   astf >= 0) {
            refusal = takenByAstf(astf);
        } else if (sending != ports.cend()) {
            refusal = QString("port %1 is transmitting").arg(*sending);
        }

        if (!refusal.isEmpty()) {
            logRefused(portId, controller, refusal);
        } else {
            for (int id : std::as_const(ports)) {
                if (id == portId)
                    continue;
                // Over, but maybe with its process and time limit still there
                logStop(id);
                manager->backend(id)->stop();
                txDeadline_[id] = 0;
            }
            logStop(portId);
            const BackendResult result = startPrepared(portId,
                manager->backend(portId)->prepareAstf(request->profile()),
                controller, &starting, &cut, &request->profile());
            if (!result.ok)
                refusal = result.error;
        }
    }

    if (cut) {
        printCut(portId, safety_.maxTransmitSeconds);
        fflush(stderr);
    }
    QString notes;
    if (!refusal.isEmpty())
        notes = QString("Port %1: ").arg(portId) + refusal + "\n";
    if (!starting.isEmpty())
        notes += waitForEngines(starting, controller, response);

    if (notes.isEmpty())
        response->set_status(OstProto::Ack::kRpcSuccess);
    else {
        response->set_status(OstProto::Ack::kRpcError);
        response->set_notes(notes.toStdString());
    }
    done->Run();
}

QString MyService::waitForEngines(const QList<std::pair<int, int>> &starts,
    ::google::protobuf::RpcController *controller, OstProto::Ack *ack)
{
    PortManager *manager = PortManager::instance();
    const quint64 connection = connectionOf(controller);
    // Another one may have the port by now: it is left alone
    const auto taken = [this, connection](int portId) {
        const LeaseTable::Access access = leases_.access(portId, connection);
        return access == LeaseTable::Access::Lost
            || access == LeaseTable::Access::Leased;
    };
    // Both under the lock of the port; current(): no start since that one
    const auto current = [this](const std::pair<int, int> &start) {
        return startNo_.at(start.first) == start.second;
    };
    const auto isStarting = [this, manager, &taken, &current](
            const std::pair<int, int> &start) {
        const int portId = start.first;
        QReadLocker lock(portLock[portId]);
        return !taken(portId) && current(start)
            && manager->backend(portId)->isStarting();
    };
    const QDeadlineTimer deadline(engineStartTimeoutMs_);
    while (std::any_of(starts.cbegin(), starts.cend(), isStarting)
           && !deadline.hasExpired())
        QThread::msleep(50);

    // Give up on all of them first: their stops then run side by side
    QList<int> late;
    for (const auto &start : starts) {
        const int portId = start.first;
        QWriteLocker lock(portLock[portId]);
        if (!taken(portId) && current(start)
                && manager->backend(portId)->isStarting()) {
            logStopCause(portId, "failed");
            manager->backend(portId)->requestStop();
            late.append(portId);
        }
    }

    QString notes;
    for (const auto &start : starts) {
        const int portId = start.first;
        QString text;
        QWriteLocker lock(portLock[portId]);
        if (taken(portId)) {
            notes += leaseRefusal(portId, controller, ack);
            continue;
        }
        if (late.contains(portId)) {
            text = QString("the engine did not start in %1 s")
                       .arg(engineStartTimeoutMs_ / 1000.0);
            if (current(start)) {
                const BackendResult stopped = manager->backend(portId)->stop();
                if (!stopped.ok)    // it may still be transmitting
                    text += "; " + stopped.error;
                logStop(portId, text);
            }
        } else if (current(start)) {
            text = manager->backend(portId)->failure();
            logStop(portId);
        }
        lock.unlock();
        if (!text.isEmpty())
            notes += QString("Port %1: ").arg(portId) + text + "\n";
    }
    return notes;
}

void MyService::stopTransmit(::google::protobuf::RpcController* controller,
    const ::OstProto::PortIdList* request,
    ::OstProto::Ack* response,
    ::google::protobuf::Closure* done)
{
    bool error = false;
    QString notes;

    qDebug("In %s", Q_FUNC_INFO);

    // All the ports are asked to stop first, so that they stop side by side
    QList<int> ports;
    // Connections that take a port asked for: their port and its startNo_
    QList<std::pair<int, int>> owners;
    for (int i = 0; i < request->port_id_size(); i++)
    {
        int portId;

        portId = request->port_id(i).id();
        if ((portId < 0) || (portId >= portInfo.size())) {
            error = true;
            notes += QString("Port %1 stop transmit: invalid port\n")
                        .arg(portId);
            continue;
        }

        portLock[portId]->lockForWrite();
        logStopCause(portId, "stopped", clientOf(controller));
        PortManager::instance()->backend(portId)->requestStop();
        portLock[portId]->unlock();
        ports.append(portId);

        const int owner =
            PortManager::instance()->backend(portId)->astfPort();
        if (owner < 0 || owner == portId)
            continue;
        QWriteLocker lock(portLock[owner]);
        TrafficBackend *backend = PortManager::instance()->backend(owner);
        if (backend->astfPort() != owner)   // ended meanwhile
            continue;
        logStopCause(owner, "stopped", clientOf(controller));
        backend->requestStop();
        owners.append({owner, startNo_.at(owner)});
    }

    for (int portId : std::as_const(ports))
    {
        portLock[portId]->lockForWrite();
        // Again: stop() may end a transmit started since the loop above
        logStopCause(portId, "stopped", clientOf(controller));
        const BackendResult result =
            PortManager::instance()->backend(portId)->stop();
        logStop(portId);
        portLock[portId]->unlock();
        if (!result.ok) {
            error = true;
            notes += QString("Port %1: ").arg(portId) + result.error + "\n";
        }
    }

    // One that has started again since is not what was to be stopped
    for (const auto &[owner, start] : std::as_const(owners))
    {
        QWriteLocker lock(portLock[owner]);
        if (startNo_.at(owner) != start || ports.contains(owner))
            continue;
        logStopCause(owner, "stopped", clientOf(controller));
        const BackendResult result =
            PortManager::instance()->backend(owner)->stop();
        logStop(owner);
        if (!result.ok) {
            error = true;
            notes += QString("Port %1: ").arg(owner) + result.error + "\n";
        }
    }

    if (error) {
        response->set_status(OstProto::Ack::kRpcError);
        response->set_notes(notes.toStdString());
    }
    else
        response->set_status(OstProto::Ack::kRpcSuccess);
    done->Run();
}

int MyService::stopTransmitOnAllPorts()
{
    return stopAll("last_client");
}

int MyService::stopAll(const char *cause)
{
    int stopped = 0;

    for (int i = 0; i < portInfo.size(); i++)
    {
        portLock[i]->lockForWrite();
        if (portInfo[i]->isTransmitOn())
            stopped++;
        logStopCause(i, cause);
        PortManager::instance()->backend(i)->requestStop();
        portLock[i]->unlock();
    }

    for (int i = 0; i < portInfo.size(); i++)
    {
        portLock[i]->lockForWrite();
        logStopCause(i, cause);     // as in stopTransmit()
        const BackendResult result = PortManager::instance()->backend(i)->stop();
        logStop(i);
        portLock[i]->unlock();
        if (!result.ok)
            qWarning("Port %d: %s", i, qPrintable(result.error));
    }

    return stopped;
}

void MyService::startCapture(::google::protobuf::RpcController* controller,
    const ::OstProto::PortIdList* request,
    ::OstProto::Ack* response,
    ::google::protobuf::Closure* done)
{
    bool error = false;
    QString notes;

    qDebug("In %s", Q_FUNC_INFO);

    for (int i = 0; i < request->port_id_size(); i++)
    {
        int portId;

        portId = request->port_id(i).id();
        if ((portId < 0) || (portId >= portInfo.size())) {
            error = true;
            notes += QString("Port %1 start capture: invalid port\n")
                        .arg(portId);
            continue;
        }

        portLock[portId]->lockForWrite();
        // A capture already running stays with whoever started it
        if (!portInfo[portId]->isCaptureOn()) {
            ownerCapture_[portId] =
                leases_.access(portId, connectionOf(controller))
                    == LeaseTable::Access::Owner;
            logCapture("capture_start", portId, controller);
        }
        portInfo[portId]->startCapture();
        portLock[portId]->unlock();
    }

    if (error) {
        response->set_status(OstProto::Ack::kRpcError);
        response->set_notes(notes.toStdString());
    }
    else
        response->set_status(OstProto::Ack::kRpcSuccess);
    done->Run();
}

void MyService::stopCapture(::google::protobuf::RpcController* /*controller*/,
    const ::OstProto::PortIdList* request,
    ::OstProto::Ack* response,
    ::google::protobuf::Closure* done)
{
    bool error = false;
    QString notes;

    qDebug("In %s", Q_FUNC_INFO);
    for (int i=0; i < request->port_id_size(); i++)
    {
        int portId;

        portId = request->port_id(i).id();
        if ((portId < 0) || (portId >= portInfo.size())) {
            error = true;
            notes += QString("Port %1 stop capture: invalid port\n")
                        .arg(portId);
            continue;
        }

        portLock[portId]->lockForWrite();
        portInfo[portId]->stopCapture();
        portLock[portId]->unlock();
    }

    if (error) {
        response->set_status(OstProto::Ack::kRpcError);
        response->set_notes(notes.toStdString());
    }
    else
        response->set_status(OstProto::Ack::kRpcSuccess);
    done->Run();
}

void MyService::getCaptureBuffer(::google::protobuf::RpcController* controller,
    const ::OstProto::PortId* request,
    ::OstProto::CaptureBuffer* /*response*/,
    ::google::protobuf::Closure* done)
{
    int portId;

    qDebug("In %s", Q_FUNC_INFO);

    portId = request->id();
    if ((portId < 0) || (portId >= portInfo.size()))
        goto _invalid_port;

    portLock[portId]->lockForWrite();
    logCapture("capture_read", portId, controller);
    portInfo[portId]->stopCapture();
    static_cast<PbRpcController*>(controller)->setBinaryBlob(
        portInfo[portId]->captureData());
    portLock[portId]->unlock();

    done->Run();
    return;

_invalid_port:
    controller->SetFailed("invalid portid");
    controller->SetFailed(QString("Port %1 get capture buffer: invalid port")
                            .arg(portId).toStdString());
    done->Run();
}

void MyService::getStats(::google::protobuf::RpcController* /*controller*/,
    const ::OstProto::PortIdList* request,
    ::OstProto::PortStatsList* response,
    ::google::protobuf::Closure* done)
{
    //qDebug("In %s", Q_FUNC_INFO);

    for (int portId : uniqueIds(request->port_id()))
    {
        AbstractPort::PortStats stats;
        OstProto::PortStats     *s;
        OstProto::PortState     *st;

        if ((portId < 0) || (portId >= portInfo.size()))
            continue; // XXX: no way to inform RPC caller of invalid port

        s = response->add_port_stats();
        s->mutable_port_id()->set_id(portId);

        st = s->mutable_state(); 
        portLock[portId]->lockForRead();
        st->set_link_state(portInfo[portId]->linkState()); 
        st->set_is_transmit_on(portInfo[portId]->isTransmitOn()); 
        st->set_is_capture_on(portInfo[portId]->isCaptureOn());
        if (const auto holder = leases_.holder(portId)) {
            st->set_lease_owner(holder->owner.toStdString());
            st->set_lease_ttl_ms(quint32(holder->ttlMs));
        }

        portInfo[portId]->stats(&stats);
        // None while it transmits: the TX thread writes it when it ends
        const double txDuration = st->is_transmit_on() ?
                0 : portInfo[portId]->lastTransmitDuration();
        const TxWindowStats windows = portInfo[portId]->txWindows();
        QString txError =
            PortManager::instance()->backend(portId)->failure();
        // What broke an engine says more than the limit that stopped it. The
        // limit is told as soon as the transmit stops, before its cut is noted
        if (txError.isEmpty() && (txCut_.at(portId)
                || (!st->is_transmit_on()
                    && isLimit(askedToStop(portId).result))))
            txError = cutReason(safety_.maxTransmitSeconds);
        const auto astf =
            PortManager::instance()->backend(portId)->astfStats();
        if (astf)
            *s->mutable_astf() = *astf;
        portLock[portId]->unlock();

#if 0
        if (portId == 2)
            qDebug(">%llu", stats.rxPkts);
#endif

        s->set_rx_pkts(stats.rxPkts);
        s->set_rx_bytes(stats.rxBytes);
        s->set_rx_pps(stats.rxPps);
        s->set_rx_bps(stats.rxBps);

        s->set_tx_pkts(stats.txPkts);
        s->set_tx_bytes(stats.txBytes);
        s->set_tx_pps(stats.txPps);
        s->set_tx_bps(stats.txBps);
        s->set_tx_attempts(stats.txAttempts);
        s->set_tx_failures(stats.txFailures);
        if (txDuration > 0)
            s->set_tx_duration(txDuration);
        if (windows.count > 0) {
            s->set_tx_windows(windows.count);
            s->set_tx_window_pps_min(windows.minPps);
            s->set_tx_window_pps_max(windows.maxPps);
        }
        if (!txError.isEmpty())
            s->set_tx_error(txError.toStdString());

        s->set_rx_drops(stats.rxDrops);
        s->set_rx_errors(stats.rxErrors);
        s->set_rx_fifo_errors(stats.rxFifoErrors);
        s->set_rx_frame_errors(stats.rxFrameErrors);
    }

    done->Run();
}

void MyService::clearStats(::google::protobuf::RpcController* controller,
    const ::OstProto::PortIdList* request,
    ::OstProto::Ack* response,
    ::google::protobuf::Closure* done)
{
    bool error = false;
    QString notes;

    qDebug("In %s", Q_FUNC_INFO);

    for (int i = 0; i < request->port_id_size(); i++)
    {
        int portId;

        portId = request->port_id(i).id();
        if ((portId < 0) || (portId >= portInfo.size())) {
            error = true;
            notes += QString("Port %1 clear statistics: invalid port\n")
                        .arg(portId);
            continue;
        }

        portLock[portId]->lockForWrite();
        const QString refusal = leaseRefusal(portId, controller, response);
        if (refusal.isEmpty())
            portInfo[portId]->resetStats();
        else {
            error = true;
            notes += refusal;
        }
        portLock[portId]->unlock();
    }

    if (error) {
        response->set_status(OstProto::Ack::kRpcError);
        response->set_notes(notes.toStdString());
    }
    else
        response->set_status(OstProto::Ack::kRpcSuccess);
    done->Run();
}

void MyService::getStreamStats(
    ::google::protobuf::RpcController* /*controller*/,
    const ::OstProto::StreamGuidList* request,
    ::OstProto::StreamStatsList* response,
    ::google::protobuf::Closure* done)
{
    qDebug("In %s", Q_FUNC_INFO);

    const QList<int> guids = uniqueIds(request->stream_guid());
    for (int portId : uniqueIds(request->port_id_list().port_id()))
    {
        if ((portId < 0) || (portId >= portInfo.size()))
            continue; // XXX: no way to inform RPC caller of invalid port

        portLock[portId]->lockForRead();
        if (!guids.isEmpty())
            for (int guid : guids)
                portInfo[portId]->streamStats(uint(guid), response);
        else
            portInfo[portId]->streamStatsAll(response);
        portLock[portId]->unlock();
    }

    done->Run();
}

void MyService::clearStreamStats(
    ::google::protobuf::RpcController* controller,
    const ::OstProto::StreamGuidList* request,
    ::OstProto::Ack* response,
    ::google::protobuf::Closure* done)
{
    bool error = false;
    QString notes;

    qDebug("In %s", Q_FUNC_INFO);

    for (int i = 0; i < request->port_id_list().port_id_size(); i++)
    {
        int portId;

        portId = request->port_id_list().port_id(i).id();
        if ((portId < 0) || (portId >= portInfo.size())) {
            error = true;
            notes += QString("Port %1 clear stream statistics: invalid port\n")
                        .arg(portId);
            continue;
        }

        portLock[portId]->lockForWrite();
        const QString refusal = leaseRefusal(portId, controller, response);
        if (!refusal.isEmpty()) {
            portLock[portId]->unlock();
            error = true;
            notes += refusal;
            continue;
        }
        if (request->stream_guid_size())
            for (int j = 0; j < request->stream_guid_size(); j++)
                portInfo[portId]->resetStreamStats(
                        request->stream_guid(j).id());
        else
            portInfo[portId]->resetStreamStatsAll();
        portLock[portId]->unlock();
    }

    if (error) {
        response->set_status(OstProto::Ack::kRpcError);
        response->set_notes(notes.toStdString());
    }
    else
        response->set_status(OstProto::Ack::kRpcSuccess);
    done->Run();
}

void MyService::checkVersion(::google::protobuf::RpcController* controller,
    const ::OstProto::VersionInfo* request,
    ::OstProto::VersionCompatibility* response,
    ::google::protobuf::Closure* done)
{
    qDebug("In %s", Q_FUNC_INFO);

    PbRpcController *call = static_cast<PbRpcController*>(controller);
    VersionCheck result;
    {
        const QMutexLocker locker(&authLock_);
        result = checkClientVersion(rpcTokens_, QString(version), *request,
            response, authPause_, QHostAddress(call->peer().address), nowMs_());
    }
    applyVersionCheck(result, *request, call);
    if (response->auth_failed()) {
        QJsonObject fields;
        if (response->has_retry_after_sec())
            fields.insert("wait_s", qint64(response->retry_after_sec()));
        // Not passed as the client: who has no token may try from any number
        // of addresses, so they all share one count
        const QString client = clientOf(controller);
        if (!client.isEmpty())
            fields.insert("client", client);
        logEvent("auth_failed", fields, {});
    }

    done->Run();
}

void MyService::build(::google::protobuf::RpcController* controller,
    const ::OstProto::BuildConfig* request,
    ::OstProto::Ack* response,
    ::google::protobuf::Closure* done)
{
    QString notes;
    int    portId;
    int    frameError = 0;

    qDebug("In %s", Q_FUNC_INFO);

    portId = request->port_id().id();
    if ((portId < 0) || (portId >= portInfo.size()))
        goto _invalid_port;

    portLock[portId]->lockForWrite();
    if (refusedByLease(portId, controller, response))
        goto _unlock;
    if (portInfo[portId]->isTransmitOn())
        goto _port_busy;

    if (portInfo[portId]->isDirty())
        frameError = portInfo[portId]->updatePacketList();
    // Under the lock: another build would change the safety problem it reads
    if (frameError) {
        notes += frameValueErrorNotes(portId, frameError);
        // A client that builds first may never ask for the start (F-43)
        const QString &problem = portInfo[portId]->safetyProblem();
        if (!problem.isEmpty())
            logRefused(portId, controller, problem);
    }
    portLock[portId]->unlock();

    if (frameError) {
        response->set_status(OstProto::Ack::kRpcError);
        response->set_notes(notes.toStdString());
    }
    else
        response->set_status(OstProto::Ack::kRpcSuccess);
    done->Run();
    return;

_port_busy:
    controller->SetFailed(QString("Port %1 build: operation disallowed "                                  "on transmitting port")
                            .arg(portId).toStdString());
_unlock:
    portLock[portId]->unlock();
    goto _exit;
_invalid_port:
    controller->SetFailed(QString("Port %1 build: invalid port")
                            .arg(portId).toStdString());
_exit:
    done->Run();
}

/*
 * ===================================================================
 * Device Emulation
 * ===================================================================
 * XXX: Streams and Devices are largely non-overlapping from a RPC
 * point of view but they *do* intersect e.g. when a stream is trying to
 * find its associated device and info from that device such as src/dst
 * mac addresses. For this reason, both set of RPCs share the common
 * port level locking
 * ===================================================================
 */
void MyService::getDeviceGroupIdList(
    ::google::protobuf::RpcController* controller,
    const ::OstProto::PortId* request,
    ::OstProto::DeviceGroupIdList* response,
    ::google::protobuf::Closure* done)
{
    DeviceManager *devMgr;
    int portId;

    qDebug("In %s", Q_FUNC_INFO);

    portId = request->id();
    if ((portId < 0) || (portId >= portInfo.size()))
        goto _invalid_port;

    devMgr = portInfo[portId]->deviceManager();

    response->mutable_port_id()->set_id(portId);
    portLock[portId]->lockForRead();
    for (int i = 0; i < devMgr->deviceGroupCount(); i++)
    {
        OstProto::DeviceGroupId *dgid;

        dgid = response->add_device_group_id();
        dgid->CopyFrom(devMgr->deviceGroupAtIndex(i)->device_group_id());
    }
    portLock[portId]->unlock();

    done->Run();
    return;

_invalid_port:
    controller->SetFailed(QString("Port %1 get device group id list: "
                                  "invalid port").arg(portId).toStdString());
    done->Run();
}

void MyService::getDeviceGroupConfig(
    ::google::protobuf::RpcController* controller,
    const ::OstProto::DeviceGroupIdList* request,
    ::OstProto::DeviceGroupConfigList* response,
    ::google::protobuf::Closure* done)
{
    DeviceManager *devMgr;
    int portId;

    qDebug("In %s", Q_FUNC_INFO);

    portId = request->port_id().id();
    if ((portId < 0) || (portId >= portInfo.size()))
        goto _invalid_port;

    devMgr = portInfo[portId]->deviceManager();

    response->mutable_port_id()->set_id(portId);
    portLock[portId]->lockForRead();
    for (int id : uniqueIds(request->device_group_id()))
    {
        const OstProto::DeviceGroup *dg;

        dg = devMgr->deviceGroup(uint(id));
        if (!dg)
            continue; // XXX: no way to inform RPC caller of invalid dgid

        response->add_device_group()->CopyFrom(*dg);
    }
    portLock[portId]->unlock();

    done->Run();
    return;

_invalid_port:
    controller->SetFailed(QString("Port %1 get device group config: "
                                  "invalid port").arg(portId).toStdString());
    done->Run();
}

void MyService::addDeviceGroup(
    ::google::protobuf::RpcController* controller,
    const ::OstProto::DeviceGroupIdList* request,
    ::OstProto::Ack* response,
    ::google::protobuf::Closure* done)
{
    bool error = false;
    QString notes;
    DeviceManager *devMgr;
    int portId;

    qDebug("In %s", Q_FUNC_INFO);

    portId = request->port_id().id();
    if ((portId < 0) || (portId >= portInfo.size()))
        goto _invalid_port;

    devMgr = portInfo[portId]->deviceManager();

    portLock[portId]->lockForWrite();
    if (refusedByLease(portId, controller, response))
        goto _unlock;
    if (portInfo[portId]->isTransmitOn())
        goto _port_busy;

    for (int i = 0; i < request->device_group_id_size(); i++)
    {
        quint32 id = request->device_group_id(i).id();
        QString why;
        if (!devMgr->addDeviceGroup(id, &why)) {
            error = true;
            notes += QString("Port %1 DeviceGroup %2 add device group: %3\n")
                        .arg(portId).arg(id).arg(why);
        }
    }
    portLock[portId]->unlock();

    if (error) {
        response->set_status(OstProto::Ack::kRpcError);
        response->set_notes(notes.toStdString());
    }
    else
        response->set_status(OstProto::Ack::kRpcSuccess);
    done->Run();
    return;

_port_busy:
    controller->SetFailed(QString("Port %1 add device group: "
                                  "operation disallowed on transmitting port")
                            .arg(portId).toStdString());
_unlock:
    portLock[portId]->unlock();
    goto _exit;

_invalid_port:
    controller->SetFailed(QString("Port %1 add device group: "
                                  "invalid port")
                            .arg(portId).toStdString());
_exit:
    done->Run();
}

void MyService::deleteDeviceGroup(
    ::google::protobuf::RpcController* controller,
    const ::OstProto::DeviceGroupIdList* request,
    ::OstProto::Ack* response,
    ::google::protobuf::Closure* done)
{
    bool error = false;
    QString notes;
    DeviceManager *devMgr;
    int portId;

    qDebug("In %s", Q_FUNC_INFO);

    portId = request->port_id().id();
    if ((portId < 0) || (portId >= portInfo.size()))
        goto _invalid_port;

    devMgr = portInfo[portId]->deviceManager();

    portLock[portId]->lockForWrite();
    if (refusedByLease(portId, controller, response))
        goto _unlock;
    if (portInfo[portId]->isTransmitOn())
        goto _port_busy;

    for (int i = 0; i < request->device_group_id_size(); i++) {
        quint32 id = request->device_group_id(i).id();
        if (!devMgr->deleteDeviceGroup(id)) {
            error = true;
            notes += QString("Port %1 DeviceGroup %2 delete device group: "
                             "device group not found\n").arg(portId).arg(id);
        }
    }
    portLock[portId]->unlock();

    if (error) {
        response->set_status(OstProto::Ack::kRpcError);
        response->set_notes(notes.toStdString());
    }
    else
        response->set_status(OstProto::Ack::kRpcSuccess);
    done->Run();
    return;

_port_busy:
    controller->SetFailed(QString("Port %1 delete device group: "
                                  "operation disallowed on transmitting port")
                            .arg(portId).toStdString());
_unlock:
    portLock[portId]->unlock();
    goto _exit;
_invalid_port:
    controller->SetFailed(QString("Port %1 delete device group: "
                                  "invalid port").arg(portId).toStdString());
_exit:
    done->Run();
}

void MyService::modifyDeviceGroup(
    ::google::protobuf::RpcController* controller,
    const ::OstProto::DeviceGroupConfigList* request,
    ::OstProto::Ack* response,
    ::google::protobuf::Closure* done)
{
    bool error = false;
    QString notes;
    QHash<quint32, int> last; // the last appearance of each group
    DeviceManager *devMgr;
    int portId;

    qDebug("In %s", Q_FUNC_INFO);

    portId = request->port_id().id();
    if ((portId < 0) || (portId >= portInfo.size()))
        goto _invalid_port;

    devMgr = portInfo[portId]->deviceManager();

    // A group that is repeated is applied once, as its last appearance leaves
    // it: each one removes and makes up to 65536 devices
    for (int i = 0; i < request->device_group_size(); i++)
        last.insert(request->device_group(i).device_group_id().id(), i);

    portLock[portId]->lockForWrite();
    if (refusedByLease(portId, controller, response))
        goto _unlock;
    if (portInfo[portId]->isTransmitOn())
        goto _port_busy;

    // Those that shrink go first: what fits in the port once all are applied
    // is not refused halfway
    for (bool growing : {false, true}) {
        for (int i = 0; i < request->device_group_size(); i++) {
            const OstProto::DeviceGroup &group = request->device_group(i);
            quint32 id = group.device_group_id().id();
            QString why;
            if (last.value(id) != i || devMgr->grows(group) != growing)
                continue;
            if (!devMgr->modifyDeviceGroup(&group, &why)) {
                error = true;
                notes += QString("Port %1 DeviceGroup %2 modify device group: "
                                 "%3\n").arg(portId).arg(id).arg(why);
            }
        }
    }
    portLock[portId]->unlock();

    if (error) {
        response->set_status(OstProto::Ack::kRpcError);
        response->set_notes(notes.toStdString());
    }
    else
        response->set_status(OstProto::Ack::kRpcSuccess);
    done->Run();
    return;

_port_busy:
    controller->SetFailed(QString("Port %1 modify device group: "
                                  "operation disallowed on transmitting port")
                            .arg(portId).toStdString());
_unlock:
    portLock[portId]->unlock();
    goto _exit;
_invalid_port:
    controller->SetFailed(QString("Port %1 modify device group: "
                                  "invalid port").arg(portId).toStdString());
_exit:
    done->Run();
}

void MyService::getDeviceList(
    ::google::protobuf::RpcController* controller,
    const ::OstProto::PortId* request,
    ::OstProto::PortDeviceList* response,
    ::google::protobuf::Closure* done)
{
    DeviceManager *devMgr;
    int portId;

    qDebug("In %s", Q_FUNC_INFO);

    portId = request->id();
    if ((portId < 0) || (portId >= portInfo.size()))
        goto _invalid_port;

    devMgr = portInfo[portId]->deviceManager();

    response->mutable_port_id()->set_id(portId);
    portLock[portId]->lockForRead();
    devMgr->getDeviceList(response);
    portLock[portId]->unlock();

    done->Run();
    return;

_invalid_port:
    controller->SetFailed(QString("Port %1 get device list: "
                                  "invalid port").arg(portId).toStdString());
    done->Run();
}

void MyService::resolveDeviceNeighbors(
    ::google::protobuf::RpcController* controller,
    const ::OstProto::PortIdList* request,
    ::OstProto::Ack* response,
    ::google::protobuf::Closure* done)
{
    bool error = false;
    QString notes;

    qDebug("In %s", Q_FUNC_INFO);

    for (int i = 0; i < request->port_id_size(); i++)
    {
        int portId;

        portId = request->port_id(i).id();
        if ((portId < 0) || (portId >= portInfo.size())) {
            error = true;
            notes += QString("Port %1 resolve device neighbors: "
                             "invalid port\n").arg(portId);
            continue;
        }

        portLock[portId]->lockForWrite();
        const QString refusal = leaseRefusal(portId, controller, response);
        if (!refusal.isEmpty()) {
            error = true;
            notes += refusal;
        } else if (!portInfo[portId]->resolveDeviceNeighbors()) {
            error = true;
            notes += QString("Port %1: neighbors not resolved: the port is "
                             "being stopped\n").arg(portId);
        }
        portLock[portId]->unlock();
    }

    if (error) {
        response->set_status(OstProto::Ack::kRpcError);
        response->set_notes(notes.toStdString());
    }
    else {
        // XXX: allow time for ARP/ND to finish; if more time is required,
        // the client should wait/check before invoking build()
        QThread::msleep(500);
        response->set_status(OstProto::Ack::kRpcSuccess);
    }
    done->Run();
}

void MyService::clearDeviceNeighbors(
    ::google::protobuf::RpcController* controller,
    const ::OstProto::PortIdList* request,
    ::OstProto::Ack* response,
    ::google::protobuf::Closure* done)
{
    bool error = false;
    QString notes;

    qDebug("In %s", Q_FUNC_INFO);

    for (int i = 0; i < request->port_id_size(); i++)
    {
        int portId;

        portId = request->port_id(i).id();
        if ((portId < 0) || (portId >= portInfo.size())) {
            error = true;
            notes += QString("Port %1 clear device neighbors: "
                             "invalid port\n").arg(portId);
            continue;
        }

        portLock[portId]->lockForWrite();
        const QString refusal = leaseRefusal(portId, controller, response);
        if (refusal.isEmpty())
            portInfo[portId]->clearDeviceNeighbors();
        else {
            error = true;
            notes += refusal;
        }
        portLock[portId]->unlock();
    }

    if (error) {
        response->set_status(OstProto::Ack::kRpcError);
        response->set_notes(notes.toStdString());
    }
    else
        response->set_status(OstProto::Ack::kRpcSuccess);
    done->Run();
}

void MyService::getDeviceNeighbors(
    ::google::protobuf::RpcController* controller,
    const ::OstProto::PortId* request,
    ::OstProto::PortNeighborList* response,
    ::google::protobuf::Closure* done)
{
    DeviceManager *devMgr;
    int portId;

    qDebug("In %s", Q_FUNC_INFO);

    portId = request->id();
    if ((portId < 0) || (portId >= portInfo.size()))
        goto _invalid_port;

    devMgr = portInfo[portId]->deviceManager();

    response->mutable_port_id()->set_id(portId);
    portLock[portId]->lockForRead();
    devMgr->getDeviceNeighbors(response);
    portLock[portId]->unlock();

    done->Run();
    return;

_invalid_port:
    controller->SetFailed(QString("Port %1 get device neighbors: "
                                  "invalid port").arg(portId).toStdString());
    done->Run();
}

QString MyService::frameValueErrorNotes(int portId, int error)
{
    const QString text = packetListErrorText(
        error, portInfo[portId]->packetListMemoryLimit(),
        portInfo[portId]->safetyProblem());
    if (text.isEmpty())
        return QString();

    return QString("Port %1: ").arg(portId) + text + "\n";
}

/*
 * ===================================================================
 * Friends
 * TODO: Encap these global functions into a DeviceBroker singleton?
 * ===================================================================
 */
quint64 getDeviceMacAddress(int portId, int streamId, int frameIndex)
{
    MyService *service = drone->rpcService();
    DeviceManager *devMgr = NULL;
    quint64 mac;

    if (!service)
        return 0;

    if ((portId >= 0) && (portId < service->portInfo.size()))
        devMgr = service->portInfo[portId]->deviceManager();

    if (!devMgr || !devMgr->deviceCount())
        return 0;

    /*
     * FIXME: We don't need lockForWrite, only lockForRead here.
     * However, this function is called in the following sequence
     * modifyPort() --> updatePacketList() --> frameValue()
     * where modifyPort has already taken a write lock. Qt allows
     * recursive locks, but not of a different type, so we are
     * forced to use lockForWrite here - till we find a different
     * solution.
     */
    service->portLock[portId]->lockForWrite();
    mac = service->portInfo[portId]->deviceMacAddress(streamId, frameIndex);
    service->portLock[portId]->unlock();

    return mac;
}

quint64 getNeighborMacAddress(int portId, int streamId, int frameIndex)
{
    MyService *service = drone->rpcService();
    DeviceManager *devMgr = NULL;
    quint64 mac;

    if (!service)
        return 0;

    if ((portId >= 0) && (portId < service->portInfo.size()))
        devMgr = service->portInfo[portId]->deviceManager();

    if (!devMgr || !devMgr->deviceCount())
        return 0;

    /*
     * FIXME: We don't need lockForWrite, only lockForRead here.
     * See comment in getDeviceMacAddress() for more
     */
    service->portLock[portId]->lockForWrite();
    mac = service->portInfo[portId]->neighborMacAddress(streamId, frameIndex);
    service->portLock[portId]->unlock();

    return mac;
}
