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
#include <QDeadlineTimer>
#include <QList>
#include <QSet>
#include <QString>
#include <QTimer>

#include <memory>
#include <optional>
#include <utility>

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

    DroneClient();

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

    // Leases of ports (kRpcFeatureLeases), renewed by themselves whenever an
    // event loop runs, so also while another drone is waited for.
    // A new one, of these ports
    bool acquireLease(const OstProto::PortIdList &ports, const QString &owner,
                      QString *error);
    // Goes on with one taken before, of this port: renewed from this
    // connection with 30 s, and releaseLease() gives it back with ttlSec
    bool adoptLease(const QByteArray &leaseId, quint32 portId, int ttlSec,
                    int timeoutMs, QString *error);
    bool holdsLease() const { return !leases_.isEmpty(); }
    bool hasLease(quint32 portId) const;    // lost or not
    bool borrows(quint32 portId) const;     // an adopted one, not lost
    bool leaseLost() const;                 // any of them
    void setLeaseLost();                    // an Ack said so
    // Renews them all and waits, timeoutMs for all of them: false if drone did
    // not confirm one, whose ports go to *refused. After one that gets no reply
    // (connection_lost) the rest are not asked: none is confirmed
    bool renewLease(int timeoutMs, QString *error,
                    QSet<quint32> *refused = nullptr);
    // Not given back: drone's expiry stops what may still be sending
    void keepLease();                       // all of them
    void keepLease(quint32 portId);
    // Releases those of acquireLease() and gives back those of adoptLease()
    // with their term, within timeoutMs, putting port and expiry in *back.
    // False if drone did not take one: lease_expired if one had ended before
    bool releaseLease(int timeoutMs, QString *error,
                      QList<std::pair<quint32, QDeadlineTimer>> *back);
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
        QList<quint32> ports;
        std::optional<quint32> backMs;  // adopted: the term it goes back with
        bool lost{false};
        bool renewing{false};   // no second one waits behind a long call
        bool kept{false};
    };
    struct Renewal;

    static OstProto::LeaseRequest renewalRequest(const Lease &lease,
                                                 quint32 ttlMs);
    // One renewal that waits
    bool renew(Lease &lease, quint32 ttlMs, int timeoutMs,
               OstProto::LeaseReply *reply, QString *error);
    void addLease(std::shared_ptr<Lease> lease, quint32 grantedMs);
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
    QList<std::shared_ptr<Lease>> leases_;
    QTimer renewTimer_;
};

#endif
