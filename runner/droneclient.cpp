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

#include "droneclient.h"

#include "rpcframe.h"
#include "rpctls.h"
#include "version.h"

#include <QEventLoop>

namespace {

const quint32 kLeaseTtlMs = 30000;     // asked: drone says what it grants
const quint32 kMinRenewMs = 100;       // whatever drone says
const QString kConnectionLost = QStringLiteral("connection_lost");
const QString kLeaseExpired = QStringLiteral("lease_expired");
const QString kLeaseExpiredText =
    QStringLiteral("the lease expired or was taken away");

} // namespace

// One renewal in the background: its done owns what it touches
struct DroneClient::Renewal
{
    Renewal(std::shared_ptr<Lease> renewed,
            const OstProto::LeaseRequest &request)
        : lease(std::move(renewed)), reply(new OstProto::LeaseReply),
          controller(new OstProto::LeaseRequest(request), reply)
    {
    }

    void finish()
    {
        if (!controller.Failed() && leaseCode(reply->error_code())
                == kLeaseExpired)
            lease->lost = true;
        lease->renewing = false;
        delete this;
    }

    std::shared_ptr<Lease> lease;
    OstProto::LeaseReply *reply;    // the controller deletes it
    PbRpcController controller;
};

QString DroneClient::leaseCode(const std::string &code)
{
    for (const char *known : {"port_leased", "port_busy", "lease_expired",
                              "invalid_request"})
        if (code == known)
            return QString::fromLatin1(known);
    return QString();
}

bool DroneClient::refuseLease(const std::string &code, const QString &notes,
                              QString *error)
{
    errorCode_ = leaseCode(code);
    if (errorCode_.isEmpty())
        errorCode_ = QStringLiteral("drone_refused");
    *error = notes;
    return false;
}

bool DroneClient::acquireLease(const OstProto::PortIdList &ports,
                               const QString &owner, QString *error)
{
    OstProto::LeaseRequest request;
    *request.mutable_port_id() = ports.port_id();
    request.set_owner(owner.toStdString());
    request.set_ttl_ms(kLeaseTtlMs);
    OstProto::LeaseReply reply;
    if (!call(&OstProto::OstService::Stub::acquireLease, request, &reply,
              error))
        return false;
    if (reply.has_error_code() || reply.lease_id().empty())
        return refuseLease(reply.error_code(),
                           QString::fromStdString(reply.notes()), error);
    auto lease = std::make_shared<Lease>();
    lease->id = reply.lease_id();
    for (const auto &port : ports.port_id())
        lease->ports.append(port.id());
    addLease(std::move(lease), reply.ttl_ms());
    return true;
}

bool DroneClient::adoptLease(const QByteArray &leaseId, quint32 portId,
                             int ttlSec, int timeoutMs, QString *error)
{
    auto lease = std::make_shared<Lease>();
    lease->id = leaseId.toStdString();
    lease->ports = {portId};
    lease->backMs = quint32(ttlSec) * 1000;
    OstProto::LeaseReply reply;
    if (!renew(*lease, kLeaseTtlMs, timeoutMs, &reply, error))
        return false;
    addLease(std::move(lease), reply.ttl_ms());
    return true;
}

// One timer renews them all, as often as the shortest one asks
void DroneClient::addLease(std::shared_ptr<Lease> lease, quint32 grantedMs)
{
    leases_.append(std::move(lease));
    const int every = int(qMax(grantedMs / 3, kMinRenewMs));
    if (!renewTimer_.isActive() || every < renewTimer_.interval())
        renewTimer_.start(every);
}

bool DroneClient::hasLease(quint32 portId) const
{
    for (const auto &lease : leases_)
        if (lease->ports.contains(portId))
            return true;
    return false;
}

bool DroneClient::borrows(quint32 portId) const
{
    for (const auto &lease : leases_)
        if (lease->backMs && !lease->lost && lease->ports.contains(portId))
            return true;
    return false;
}

bool DroneClient::leaseLost() const
{
    for (const auto &lease : leases_)
        if (lease->lost)
            return true;
    return false;
}

OstProto::LeaseRequest DroneClient::renewalRequest(const Lease &lease,
                                                   quint32 ttlMs)
{
    OstProto::LeaseRequest request;
    request.set_lease_id(lease.id);
    request.set_ttl_ms(ttlMs);
    return request;
}

bool DroneClient::renew(Lease &lease, quint32 ttlMs, int timeoutMs,
                        OstProto::LeaseReply *reply, QString *error)
{
    if (!call(&OstProto::OstService::Stub::acquireLease,
              renewalRequest(lease, ttlMs), reply, error, timeoutMs))
        return false;
    if (!reply->has_error_code())
        return true;
    if (leaseCode(reply->error_code()) == kLeaseExpired)
        lease.lost = true;
    return refuseLease(reply->error_code(),
                       QString::fromStdString(reply->notes()), error);
}

void DroneClient::renewInBackground()
{
    for (const auto &lease : std::as_const(leases_)) {
        if (lease->lost || lease->renewing)
            continue;
        lease->renewing = true;
        auto *renewal =
            new Renewal(lease, renewalRequest(*lease, kLeaseTtlMs));
        stub_->acquireLease(
            &renewal->controller,
            static_cast<const OstProto::LeaseRequest*>(
                renewal->controller.request()),
            renewal->reply,
            google::protobuf::NewCallback(renewal, &Renewal::finish));
    }
}

void DroneClient::setLeaseLost()
{
    // Of several, the renewal before a stop or the release says which one
    if (leases_.size() == 1)
        leases_.first()->lost = true;
}

bool DroneClient::renewLease(int timeoutMs, QString *error,
                             QSet<quint32> *refused)
{
    const QDeadlineTimer end(timeoutMs);    // a slow drone, many leases
    QString code, text;                     // of the first one not confirmed
    for (const auto &lease : std::as_const(leases_)) {
        OstProto::LeaseReply reply;
        QString why;
        if (lease->lost)
            refuseLease("lease_expired", kLeaseExpiredText, &why);
        else if (renew(*lease, kLeaseTtlMs,
                       int(qMax<qint64>(end.remainingTime(), 1)), &reply,
                       &why))
            continue;
        const bool unanswered = errorCode_ == kConnectionLost;
        if (code.isEmpty() || unanswered) {
            code = errorCode_;
            text = why;
        }
        if (refused)
            for (quint32 port : std::as_const(lease->ports))
                refused->insert(port);
        if (unanswered)
            break;
    }
    if (code.isEmpty())
        return true;
    errorCode_ = code;
    *error = text;
    return false;
}

void DroneClient::keepLease()
{
    for (const auto &lease : std::as_const(leases_))
        lease->kept = true;
}

void DroneClient::keepLease(quint32 portId)
{
    for (const auto &lease : std::as_const(leases_))
        if (lease->ports.contains(portId))
            lease->kept = true;
}

bool DroneClient::releaseLease(int timeoutMs, QString *error,
                               QList<std::pair<quint32, QDeadlineTimer>> *back)
{
    renewTimer_.stop();
    const auto leases = std::exchange(leases_, {});
    const QDeadlineTimer end(timeoutMs);
    // A mute drone is not asked to take back what was lent: it expires there
    const bool mute = errorCode_ == kConnectionLost;
    bool unanswered = false;    // here: none after it is asked
    QString code, text;         // of the failure told: an ended lease first
    for (const auto &lease : leases) {
        QString why;
        bool taken;
        if (lease->kept) {
            continue;
        } else if (lease->lost) {
            taken = refuseLease("lease_expired", kLeaseExpiredText, &why);
        } else if (unanswered || (mute && lease->backMs)) {
            continue;
        } else if (lease->backMs) {
            const QDeadlineTimer asked = QDeadlineTimer::current();
            OstProto::LeaseReply reply;
            taken = renew(*lease, *lease->backMs,
                          int(qMax<qint64>(end.remainingTime(), 1)), &reply,
                          &why);
            // Never more than was asked, whatever drone says
            const auto until =
                asked + qint64(qMin(reply.ttl_ms(), *lease->backMs));
            if (taken)
                for (quint32 port : std::as_const(lease->ports))
                    back->append({port, until});
        } else {
            OstProto::LeaseRequest request;
            request.set_lease_id(lease->id);
            OstProto::Ack ack;
            taken = call(&OstProto::OstService::Stub::releaseLease, request,
                         &ack, &why)
                && (ack.status() == OstProto::Ack::kRpcSuccess
                    || refuseLease(ack.error_code(),
                                   QString::fromStdString(ack.notes()), &why));
        }
        if (taken)
            continue;
        unanswered = errorCode_ == kConnectionLost;
        if (code.isEmpty() || errorCode_ == kLeaseExpired) {
            code = errorCode_;
            text = why;
        }
    }
    if (code.isEmpty())
        return true;
    errorCode_ = code;
    *error = text;
    return false;
}

DroneClient::DroneClient()
{
    QObject::connect(&renewTimer_, &QTimer::timeout, &renewTimer_,
                     [this]() { renewInBackground(); });
}

bool DroneClient::connectTo(const DroneAddress &address, const DroneAuth &auth,
                            int timeoutMs, QString *error,
                            int versionTimeoutMs, quint32 maxMessageBytes)
{
    channel_ = std::make_unique<PbRpcChannel>(
        address.host, address.port, OstProto::Notification::default_instance());
    stub_ = std::make_unique<OstProto::OstService::Stub>(channel_.get());
    channel_->setTls(auth.tls, auth.pinnedSha256);
    channel_->setMaxMessageLength(maxMessageBytes);
    errorCode_.clear(); // of the attempt before
    presented_.clear();
    retryAfter_.reset();

    QEventLoop loop;
    bool connected = false;
    bool tcp = false;
    QString failure = QStringLiteral("no connection in %1 ms").arg(timeoutMs);
    QObject::connect(channel_.get(), &PbRpcChannel::connected, &loop, [&]() {
        connected = true;
        loop.quit();
    });
    QObject::connect(channel_.get(), &PbRpcChannel::stateChanged, &loop,
                     [&](QAbstractSocket::SocketState state) {
        tcp |= state == QAbstractSocket::ConnectedState;
    });
    QObject::connect(channel_.get(), &PbRpcChannel::error, &loop, [&]() {
        // A refused certificate: wait for the signal that has both
        if (channel_->certificateRefused())
            return;
        failure = channel_->errorString();
        loop.quit();
    });
    QObject::connect(channel_.get(), &PbRpcChannel::tlsCertificateMismatch,
                     &loop, [&](const QByteArray &, const QByteArray &shown) {
        presented_ = shown;
        loop.quit();
    });
    QTimer::singleShot(timeoutMs, &loop, &QEventLoop::quit);
    channel_->establish();
    loop.exec();

    if (!connected) {
        if (!presented_.isEmpty()) {
            errorCode_ = QStringLiteral("tls_pin_mismatch");
            *error = QStringLiteral("the certificate of drone is not the "
                                    "pinned one");
            return false;
        }
        errorCode_ = tcp && auth.tls ? QStringLiteral("tls_failed")
                                     : QStringLiteral("unreachable");
        *error = failure;
        return false;
    }

    OstProto::VersionInfo info;
    info.set_client_name("ostinato-cli");
    info.set_version(version);
    // v1 and no getCapabilities() if drone does not take them
    info.set_rpc_features(kRpcFeatureCallId | kRpcFeatureCapabilities
                          | kRpcFeatureLeases);
    if (!auth.token.isEmpty())
        info.set_auth_token(auth.token.toStdString());
    OstProto::VersionCompatibility compat;
    if (!call(&OstProto::OstService::Stub::checkVersion, info, &compat,
              error, versionTimeoutMs)) {
        if (*error == QLatin1String(kRpcTlsRequiredError))
            errorCode_ = QStringLiteral("tls_required");
        return false;
    }
    if (compat.result() != OstProto::VersionCompatibility::kCompatible) {
        errorCode_ = compat.auth_failed() ? QStringLiteral("auth_failed")
                                          : QStringLiteral("incompatible");
        if (compat.auth_failed() && compat.has_retry_after_sec())
            retryAfter_ = compat.retry_after_sec();
        *error = QString::fromStdString(compat.notes());
        return false;
    }
    features_ = compat.rpc_features() & info.rpc_features();
    return true;
}
