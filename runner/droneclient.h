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

#ifndef _RUNNER_DRONE_CLIENT_H
#define _RUNNER_DRONE_CLIENT_H

// One connection to a drone, with calls that wait for their reply

#include "protocol.pb.h"
#include "pbrpcchannel.h"
#include "rpcsynccall.h"

#include <QByteArray>
#include <QString>
#include <QTimer>

#include <memory>
#include <optional>

struct DroneAddress
{
    QString host;
    quint16 port = 7878;
};

struct DroneAuth
{
    QByteArray token;
    bool tls = false;
    QByteArray pinnedSha256; // as rpcCertificateFingerprint() writes it
};

class DroneClient
{
public:
    static constexpr int kCallTimeoutMs = 20000;
    static constexpr int kBuildTimeoutMs = 300000; // long lists of streams

    // TCP, TLS and checkVersion; timeoutMs is for the connection. A message of
    // drone over maxMessageBytes loses the connection before it is read
    bool connectTo(const DroneAddress &address, const DroneAuth &auth,
                   int timeoutMs, QString *error,
                   int versionTimeoutMs = kCallTimeoutMs,
                   quint32 maxMessageBytes = kMaxRpcMsgLen);
    OstProto::OstService::Stub *stub() { return stub_.get(); }
    bool grantedFeature(quint32 rpcFeatureBit) const // from checkVersion
    {
        return features_ & rpcFeatureBit;
    }

    // One call; only after connectTo() succeeded
    template <typename Request, typename Reply>
    bool call(void (OstProto::OstService::Stub::*method)(
                  google::protobuf::RpcController *, const Request *, Reply *,
                  google::protobuf::Closure *),
              const Request &request, Reply *reply, QString *error,
              int timeoutMs = kCallTimeoutMs)
    {
        if (rpcSyncCall(stub_.get(), method, request, reply, timeoutMs, error))
            return true;
        // drone answered an error only if the connection is still there and
        // the call did not run out of time (the text is rpcSyncCall()'s)
        errorCode_ = channel_->state() == QAbstractSocket::ConnectedState
                && !error->startsWith(QLatin1String("no reply in "))
            ? QStringLiteral("drone_refused")
            : QStringLiteral("connection_lost");
        return false;
    }

    // One lease of ports (kRpcFeatureLeases), renewed by itself whenever an
    // event loop runs, so also while another drone is waited for
    bool acquireLease(const OstProto::PortIdList &ports, const QString &owner,
                      QString *error);
    bool holdsLease() const { return bool(lease_); }
    bool leaseLost() const { return lease_ && lease_->lost; }
    void setLeaseLost();    // an Ack said so
    // Renews and waits: false if drone did not confirm it
    bool renewLease(int timeoutMs, QString *error);
    // Not given back: drone's expiry stops what may still be sending
    void keepLease();
    // False if it had ended before (lease_expired) or drone did not answer
    bool releaseLease(QString *error);
    // The error.code of a refusal by lease, empty for any other text of drone
    static QString leaseCode(const std::string &code);

    // Why the last connectTo(), call() or lease operation failed, as
    // RunError::code
    QString errorCode() const { return errorCode_; }
    // The certificate drone showed, when it was not the pinned one
    QByteArray presentedSha256() const { return presented_; }
    // Of the last connectTo() that drone refused for the token: its pause after
    // wrong tokens, the only case in which it did not compare this one
    std::optional<quint32> retryAfterSec() const { return retryAfter_; }

private:
    // Shared with the done of a renewal, which may run while the channel is
    // destroyed: it touches nothing else
    struct Lease
    {
        std::string id;
        bool lost{false};
        bool renewing{false};   // no second one waits behind a long call
        bool kept{false};
    };
    struct Renewal;

    OstProto::LeaseRequest renewalRequest() const;
    void renewInBackground();
    bool refuseLease(const std::string &code, const QString &notes,
                     QString *error);

    // The channel goes first when both are destroyed
    std::unique_ptr<OstProto::OstService::Stub> stub_;
    std::unique_ptr<PbRpcChannel> channel_;
    quint32 features_{0};
    QString errorCode_;
    QByteArray presented_;
    std::optional<quint32> retryAfter_;
    std::shared_ptr<Lease> lease_;
    QTimer renewTimer_;
};

#endif
