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
    lease_ = std::make_shared<Lease>();
    lease_->id = reply.lease_id();
    QObject::connect(&renewTimer_, &QTimer::timeout, &renewTimer_,
                     [this]() { renewInBackground(); });
    renewTimer_.start(int(qMax(reply.ttl_ms() / 3, kMinRenewMs)));
    return true;
}

OstProto::LeaseRequest DroneClient::renewalRequest() const
{
    OstProto::LeaseRequest request;
    request.set_lease_id(lease_->id);
    request.set_ttl_ms(kLeaseTtlMs);
    return request;
}

void DroneClient::renewInBackground()
{
    if (!lease_ || lease_->lost || lease_->renewing)
        return;
    lease_->renewing = true;
    auto *renewal = new Renewal(lease_, renewalRequest());
    stub_->acquireLease(
        &renewal->controller,
        static_cast<const OstProto::LeaseRequest*>(
            renewal->controller.request()),
        renewal->reply,
        google::protobuf::NewCallback(renewal, &Renewal::finish));
}

void DroneClient::setLeaseLost()
{
    if (lease_)
        lease_->lost = true;
}

bool DroneClient::renewLease(int timeoutMs, QString *error)
{
    if (leaseLost())
        return refuseLease("lease_expired", kLeaseExpiredText, error);
    OstProto::LeaseReply reply;
    if (!call(&OstProto::OstService::Stub::acquireLease, renewalRequest(),
              &reply, error, timeoutMs))
        return false;
    if (!reply.has_error_code())
        return true;
    if (leaseCode(reply.error_code()) == kLeaseExpired)
        lease_->lost = true;
    return refuseLease(reply.error_code(),
                       QString::fromStdString(reply.notes()), error);
}

void DroneClient::keepLease()
{
    if (lease_)
        lease_->kept = true;
}

bool DroneClient::releaseLease(QString *error)
{
    renewTimer_.stop();
    const std::shared_ptr<Lease> lease = std::move(lease_);
    if (!lease || lease->kept)
        return true;
    if (lease->lost)
        return refuseLease("lease_expired", kLeaseExpiredText, error);
    OstProto::LeaseRequest request;
    request.set_lease_id(lease->id);
    OstProto::Ack ack;
    if (!call(&OstProto::OstService::Stub::releaseLease, request, &ack, error))
        return false;
    if (ack.status() == OstProto::Ack::kRpcSuccess)
        return true;
    return refuseLease(ack.error_code(),
                       QString::fromStdString(ack.notes()), error);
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
