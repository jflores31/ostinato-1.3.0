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

#ifndef _FAKE_DRONE_H
#define _FAKE_DRONE_H

// A drone for the tests of ostinato-cli: an RpcServer on 127.0.0.1 with two
// ports that sends no traffic, only counts and records what it is asked. Its
// leases are those of drone (server/leasetable.*)

#include "enginecapabilities.h"
#include "leasetable.h"
#include "rpcserver.h"
#include "rpcservertest.h"

#include <QElapsedTimer>
#include <QHash>
#include <QJsonDocument>
#include <QList>
#include <QMap>
#include <QMutex>
#include <QMutexLocker>
#include <QSet>
#include <QStringList>
#include <QTest>
#include <QThread>

#include <functional>
#include <optional>

namespace {

// The methods run in the thread of the connection, under 'mutex_'; set the
// members before the CLI starts, read them after it ends
class FakeDrone : public VersionCheckService
{
public:
    FakeDrone()
    {
        QObject::connect(&server_, &RpcServer::connectionClosed, &server_,
                         [this](quint64 id) { table_.connectionClosed(id); });
    }

    ~FakeDrone() override
    {
        // The connection threads use this service until they close
        (void)QTest::qWaitFor([this]() { return server_.connectionCount() == 0; },
                              5000);
        for (const auto &[controller, done] : std::as_const(unanswered_)) {
            delete done;        // never run
            delete controller;
        }
    }

    // A drone that goes down, and comes back on the same port
    void close()
    {
        port_ = server_.serverPort();
        server_.close();
    }
    bool reopen() { return server_.listen(QHostAddress::LocalHost, port_); }
    int connections() const { return server_.connectionCount(); }
    // Whether a lease ran out or was taken away: drone would then stop its
    // ports
    bool leaseHasEnded()
    {
        QMutexLocker lock(&mutex_);
        expire();
        return ended_;
    }
    // A lease somebody took before the run, on a connection that is not known
    QByteArray lease(quint32 port, const QString &owner = "controller")
    {
        QMutexLocker lock(&mutex_);
        return grant(table_.acquire({int(port)}, owner, ttl(), 0));
    }
    bool isLeased(quint32 port)
    {
        QMutexLocker lock(&mutex_);
        expire();
        return table_.holder(int(port)).has_value();
    }
    // Breaks the lease of this port, as "Break Lease..." does
    void breakLease(quint32 port)
    {
        QMutexLocker lock(&mutex_);
        breakLeases({int(port)});
    }

    // What a test changes while the drone is being asked goes through this
    template <class Change> void change(Change change)
    {
        QMutexLocker lock(&mutex_);
        change();
    }
    // How many calls of one of the methods with answers() came
    int calls(const QByteArray &method)
    {
        QMutexLocker lock(&mutex_);
        return calls_.value(method);
    }
    // When the k-th checkVersion came, in ms since the drone was made
    qint64 askedAt(int k)
    {
        QMutexLocker lock(&mutex_);
        return askedAt_.value(k);
    }

    bool start(RpcTlsMode mode = RpcTlsMode::Off)
    {
        if (mode != RpcTlsMode::Off) {
            QSslConfiguration config = QSslConfiguration::defaultConfiguration();
            QString problem;
            if (!loadRpcTlsCertificate(
                    QStringLiteral(OST_TLS_DIR "/test-rsa.p12"), &config,
                    &problem))
                return false;
            server_.setTls(mode, config);
        }
        return server_.registerService(this, QHostAddress::LocalHost, 0);
    }

    QString address() const
    {
        return QStringLiteral("127.0.0.1:%1").arg(server_.serverPort());
    }

    // What the drone says of its ports, unless the test sets another manifest
    static EngineCapabilities capabilities()
    {
        EngineCapabilities caps = legacyCapabilities();
        caps.engineId = QStringLiteral("fake");
        return caps;
    }

    // The manifest of a port of TRex, which takes startAstf
    void statefulPort(quint32 id)
    {
        EngineCapabilities caps = capabilities();
        caps.statefulTcp = true;
        manifests[id] =
            QJsonDocument(caps.toJson()).toJson(QJsonDocument::Compact);
    }

    // Sends a portConfigChanged notification of these ports to the clients
    void notifyPortConfigChanged(const QList<quint32> &ids)
    {
        auto *notification = new OstProto::Notification;
        notification->set_notif_type(OstProto::portConfigChanged);
        for (quint32 id : ids)
            notification->mutable_port_id_list()->add_port_id()->set_id(id);
        emit server_.notifyClients(notification->notif_type(),
                                   SharedProtobufMessage(notification));
    }

    // Without grantsCapabilities the bit is not granted, as on a drone without
    // getCapabilities()
    void checkVersion(::google::protobuf::RpcController *controller,
                      const ::OstProto::VersionInfo *request,
                      ::OstProto::VersionCompatibility *response,
                      ::google::protobuf::Closure *done) override
    {
        quint32 pause = 0;
        bool paused = false;
        {
            QMutexLocker lock(&mutex_);
            tokensSent_ << QByteArray::fromStdString(request->auth_token());
            askedAt_ << clock_.elapsed();
        }
        if (!answers("checkVersion", controller, done))
            return;
        {
            QMutexLocker lock(&mutex_);
            if (!pauses.isEmpty()) {
                pause = pauses.takeFirst();
                paused = true;
            }
        }
        if (paused) { // as drone during the pause after wrong tokens
            response->set_result(
                OstProto::VersionCompatibility::kIncompatible);
            response->set_auth_failed(true);
            response->set_retry_after_sec(pause);
            applyVersionCheck(VersionCheck::Refused, *request,
                              static_cast<PbRpcController*>(controller));
            done->Run();
            return;
        }

        OstProto::VersionInfo offered = *request;
        if (otherVersion) // drone says it is incompatible with this client
            offered.set_version("0.0.0");
        if (!grantsCapabilities)
            offered.set_rpc_features(offered.rpc_features()
                                     & ~kRpcFeatureCapabilities);
        if (!grantsLeases)
            offered.set_rpc_features(offered.rpc_features()
                                     & ~kRpcFeatureLeases);
        VersionCheckService::checkVersion(controller, &offered, response, done);
    }

    // Grants for 'leaseTtlMs', whatever is asked; only a renewal and a slow
    // build() start the term again
    void acquireLease(::google::protobuf::RpcController *controller,
                      const ::OstProto::LeaseRequest *request,
                      ::OstProto::LeaseReply *response,
                      ::google::protobuf::Closure *done) override
    {
        if (!answers("acquireLease", controller, done))
            return;
        QMutexLocker lock(&mutex_);
        expire();
        QString refusal;
        QByteArray id;
        askedTtlMs = request->ttl_ms();
        if (request->has_lease_id()) {
            leaseCalls << QStringLiteral("renew");
            if (refuseRenew)
                static_cast<PbRpcController*>(controller)->SetFailed(
                    QStringLiteral("fake refusal"));
            id = QByteArray::fromStdString(request->lease_id());
            refusal = table_.renew(leases_.value(id).first, ttl(),
                                   connectionOf(controller)).code;
        } else {
            leaseCalls << QStringLiteral("acquire");
            leaseOwner = QString::fromStdString(request->owner());
            QList<int> ports;
            for (const auto &port : request->port_id()) {
                ports << int(port.id());
                leasedPorts << port.id();
                const QString holder = holders.value(port.id(), lateHolder);
                if (!holder.isEmpty()) {
                    refusal = QStringLiteral("port_leased");
                    response->set_notes(QStringLiteral("Port %1: leased by \"%2\"")
                        .arg(QString::number(port.id()), holder).toStdString());
                }
            }
            if (refusal.isEmpty()) {
                const LeaseTable::Grant granted = table_.acquire(
                    ports, leaseOwner, ttl(), connectionOf(controller));
                refusal = granted.code;
                response->set_notes(granted.error.toStdString());
                if (refusal.isEmpty()) {
                    table_.confirm(granted.id);
                    id = grant(granted);
                }
            }
        }
        if (refusal.isEmpty()) {
            response->set_lease_id(id.constData(), size_t(id.size()));
            response->set_ttl_ms(leaseTtlMs);
        } else {
            response->set_error_code(refusal.toStdString());
        }
        if (lostLeaseReplies > 0 && !request->has_lease_id()) {
            --lostLeaseReplies;     // taken, and nobody is told
            unanswered_.append({controller, done});
            return;
        }
        done->Run();
    }

    void releaseLease(::google::protobuf::RpcController *controller,
                      const ::OstProto::LeaseRequest *request,
                      ::OstProto::Ack *response,
                      ::google::protobuf::Closure *done) override
    {
        if (!request->take_away()
                && !answers("releaseLease", controller, done))
            return;
        QMutexLocker lock(&mutex_);
        if (request->take_away()) { // somebody else's lease, by port
            for (const auto &id : request->port_id()) {
                takenAwayPorts << id.id();
                if (takeAwayRefusal.isEmpty())
                    holders.remove(id.id());
            }
            if (takeAwayRefusal.isEmpty()) {
                QList<int> ports;
                for (const auto &id : request->port_id())
                    ports << int(id.id());
                breakLeases(ports);
                ack(response, done);
                return;
            }
            response->set_status(OstProto::Ack::kRpcError);
            response->set_notes(takeAwayRefusal.toStdString());
            done->Run();
            return;
        }
        leaseCalls << QStringLiteral("release");
        changesAtRelease = changes;
        expire();
        const QByteArray id = QByteArray::fromStdString(request->lease_id());
        if (!table_.release(leases_.take(id).first)) {
            refuseLost(response, done);
            return;
        }
        ack(response, done);
    }

    void getCapabilities(::google::protobuf::RpcController *controller,
                         const ::OstProto::PortIdList *request,
                         ::OstProto::PortCapabilitiesList *response,
                         ::google::protobuf::Closure *done) override
    {
        if (!answers("getCapabilities", controller, done))
            return;
        QMutexLocker lock(&mutex_);
        capabilityCalls++;
        portsAsked << request->port_id_size();
        if (request->port_id().empty() && agent)
            response->set_agent_json(agent->toStdString());
        const QByteArray usual = QJsonDocument(capabilities().toJson())
                                     .toJson(QJsonDocument::Compact);
        for (const auto &id : request->port_id()) {
            auto *port = response->add_port_capabilities();
            port->mutable_port_id()->set_id(id.id());
            port->set_manifest_json(
                manifests.value(id.id(), usual).toStdString());
        }
        done->Run();
    }

    void getPortIdList(::google::protobuf::RpcController *,
                       const ::OstProto::Void *,
                       ::OstProto::PortIdList *response,
                       ::google::protobuf::Closure *done) override
    {
        if (heard)
            heard("getPortIdList");
        const QList<quint32> usual{firstPortId, firstPortId + 1};
        for (quint32 id : portIds.isEmpty() ? usual : std::as_const(portIds))
            response->add_port_id()->set_id(id);
        done->Run();
    }

    void getPortConfig(::google::protobuf::RpcController *controller,
                       const ::OstProto::PortIdList *request,
                       ::OstProto::PortConfigList *response,
                       ::google::protobuf::Closure *done) override
    {
        if (!answers("getPortConfig", controller, done))
            return;
        QMutexLocker lock(&mutex_);
        portsAsked << request->port_id_size();
        for (quint32 id : std::as_const(extraPortIds)) {
            OstProto::Port *port = response->add_port();
            port->mutable_port_id()->set_id(id);
            port->set_name("eth-unknown");
        }
        for (const auto &id : request->port_id()) {
            OstProto::Port *port = response->add_port();
            port->mutable_port_id()->set_id(id.id());
            const bool first = id.id() == 1;
            port->set_name(first ? "eth-fake0" : "eth-fake1");
            port->set_description(first ? "first fake port"
                                        : "second fake port");
            if (!portText.empty()) {
                port->set_name(portText);
                port->set_description(portText);
            }
            port->set_speed(noSpeed ? 0 : first ? 1000 : 10000);
            port->set_mtu(first ? 1500 : 9000);
            port->set_transmit_mode(first ? OstProto::kSequentialTransmit
                                          : OstProto::kInterleavedTransmit);
            port->set_is_tracking_stream_stats(
                trackingPorts.contains(id.id())
                || (tracking.value(id.id()) && !trackingFails));
            if (exactPorts.contains(id.id()))
                port->set_exact_interleaved_rates(true);
        }
        done->Run();
    }

    void getStats(::google::protobuf::RpcController *controller,
                  const ::OstProto::PortIdList *request,
                  ::OstProto::PortStatsList *response,
                  ::google::protobuf::Closure *done) override
    {
        if (!answers("getStats", controller, done))
            return;
        QMutexLocker lock(&mutex_);
        portsAsked << request->port_id_size();
        if (buildMs && changes.contains("build") && renewalsAfterBuild < 0)
            renewalsAfterBuild = int(leaseCalls.count("renew"));
        if (!startedPorts.isEmpty())
            takeAway("getStats");
        if (transmitting && txPolls >= 0 && pollsLeft_-- <= 0)
            transmitting = false;
        if (transmitting && dropWhileTransmitting)
            static_cast<PbRpcController*>(controller)->TriggerDisconnect();
        for (quint32 id : std::as_const(extraPortIds))
            response->add_port_stats()->mutable_port_id()->set_id(id);
        // state is required: an entry without it would not serialize
        for (auto &stats : *response->mutable_port_stats())
            stats.mutable_state();
        for (const auto &id : request->port_id()) {
            OstProto::PortStats *stats = response->add_port_stats();
            stats->mutable_port_id()->set_id(id.id());
            stats->mutable_state()->set_link_state(
                id.id() == 1 ? OstProto::LinkStateUp : OstProto::LinkStateDown);
            stats->mutable_state()->set_is_transmit_on(
                transmitting || busyPorts.contains(id.id()));
            expire();
            const auto lease = table_.holder(int(id.id()));
            if (holders.contains(id.id()) || lease) {
                stats->mutable_state()->set_lease_owner(
                    holders.value(id.id(), lease ? lease->owner : QString())
                        .toStdString());
                stats->mutable_state()->set_lease_ttl_ms(leaseTtlMs);
            }
            if (!transmitting) // as drone: no duration while it sends
                stats->MergeFrom(rateStats);
            if (astfStats.contains(id.id()))
                *stats->mutable_astf() = astfStats.value(id.id());
            if (!transmitting && !txError.isEmpty()
                    && !startedPorts.isEmpty())
                stats->set_tx_error(txError.toStdString());
            stats->set_rx_pkts(rxPkts);
            stats->set_rx_bytes(rxBytes);
            stats->set_tx_pkts(txPkts);
            stats->set_tx_bytes(txBytes);
            if (sendsCounters) {
                stats->set_tx_attempts(txAttempts);
                stats->set_tx_failures(txFailures);
            }
        }
        txPkts += latePkts; // after the first reading
        latePkts = 0;
        done->Run();
    }

    void getStreamIdList(::google::protobuf::RpcController *,
                         const ::OstProto::PortId *request,
                         ::OstProto::StreamIdList *response,
                         ::google::protobuf::Closure *done) override
    {
        QMutexLocker lock(&mutex_);
        response->mutable_port_id()->set_id(request->id());
        for (quint32 id : streamIds)
            response->add_stream_id()->set_id(id);
        done->Run();
    }

    void deleteStream(::google::protobuf::RpcController *,
                      const ::OstProto::StreamIdList *request,
                      ::OstProto::Ack *response,
                      ::google::protobuf::Closure *done) override
    {
        QMutexLocker lock(&mutex_);
        changes << QStringLiteral("deleteStream");
        for (const auto &id : request->stream_id())
            deletedIds << id.id();
        ack(response, done);
    }

    void addStream(::google::protobuf::RpcController *controller,
                   const ::OstProto::StreamIdList *request,
                   ::OstProto::Ack *response,
                   ::google::protobuf::Closure *done) override
    {
        QMutexLocker lock(&mutex_);
        changes << QStringLiteral("addStream");
        for (const auto &id : request->stream_id())
            addedIds << id.id();
        if (refusedAsLeased("addStream", response, done))
            return;
        if (refuseAdd)
            static_cast<PbRpcController*>(controller)->SetFailed(
                QStringLiteral("fake refusal"));
        ack(response, done);
    }

    void modifyStream(::google::protobuf::RpcController *,
                      const ::OstProto::StreamConfigList *request,
                      ::OstProto::Ack *response,
                      ::google::protobuf::Closure *done) override
    {
        QMutexLocker lock(&mutex_);
        changes << QStringLiteral("modifyStream");
        modified = *request;
        modifiedByPort[request->port_id().id()] = *request;
        if (refusedAsLeased("modifyStream", response, done))
            return;
        ack(response, done);
    }

    void modifyPort(::google::protobuf::RpcController *,
                    const ::OstProto::PortConfigList *request,
                    ::OstProto::Ack *response,
                    ::google::protobuf::Closure *done) override
    {
        QMutexLocker lock(&mutex_);
        changes << QStringLiteral("modifyPort");
        for (const auto &port : request->port()) {
            const quint32 id = port.port_id().id();
            if (port.has_transmit_mode())
                modes[id] = port.transmit_mode();
            if (port.has_is_tracking_stream_stats())
                tracking[id] = port.is_tracking_stream_stats();
            if (port.has_exact_interleaved_rates())
                exactRates[id] = port.exact_interleaved_rates();
        }
        ack(response, done);
    }

    void clearStreamStats(::google::protobuf::RpcController *,
                          const ::OstProto::StreamGuidList *request,
                          ::OstProto::Ack *response,
                          ::google::protobuf::Closure *done) override
    {
        QMutexLocker lock(&mutex_);
        changes << QStringLiteral("clearStreamStats");
        for (const auto &id : request->port_id_list().port_id())
            clearedPorts << id.id();
        clearedGuids += request->stream_guid_size();
        ack(response, done);
    }

    void resolveDeviceNeighbors(::google::protobuf::RpcController *,
                                const ::OstProto::PortIdList *,
                                ::OstProto::Ack *response,
                                ::google::protobuf::Closure *done) override
    {
        QMutexLocker lock(&mutex_);
        changes << QStringLiteral("resolveDeviceNeighbors");
        ack(response, done);
    }

    void build(::google::protobuf::RpcController *controller,
               const ::OstProto::BuildConfig *,
               ::OstProto::Ack *response,
               ::google::protobuf::Closure *done) override
    {
        QMutexLocker lock(&mutex_);
        changes << QStringLiteral("build");
        if (refusedAsLeased("build", response, done))
            return;
        takeAway("build");
        if (buildMs) {
            table_.callStarted(connectionOf(controller));
            QThread::msleep(buildMs);
            table_.callEnded(connectionOf(controller)); // as drone
        }
        if (dropAtBuild) // the reply goes, and the connection after it
            static_cast<PbRpcController*>(controller)->TriggerDisconnect();
        if (buildError.isEmpty()) {
            ack(response, done);
            return;
        }
        response->set_status(OstProto::Ack::kRpcError);
        response->set_notes(buildError.toStdString());
        done->Run();
    }

    void startTransmit(::google::protobuf::RpcController *controller,
                       const ::OstProto::PortIdList *request,
                       ::OstProto::Ack *response,
                       ::google::protobuf::Closure *done) override
    {
        if (!answers("startTransmit", controller, done))
            return;
        QMutexLocker lock(&mutex_);
        expire();
        for (const auto &id : request->port_id()) {
            const LeaseTable::Access access =
                table_.access(int(id.id()), connectionOf(controller));
            if (access == LeaseTable::Access::Lost) {
                refuseLost(response, done);
                return;
            }
            if (access == LeaseTable::Access::Leased) {
                response->set_status(OstProto::Ack::kRpcError);
                response->set_notes("Port 1: leased by \"ana\"");
                response->set_error_code("port_leased");
                done->Run();
                return;
            }
        }
        changes << QStringLiteral("startTransmit");
        startedPort = request->port_id_size() == 1
            ? int(request->port_id(0).id()) : -1;
        startedPorts << startedPort;
        transmitting = true;
        pollsLeft_ = txPolls;
        txPkts += 100;
        txBytes += 6400;
        txAttempts += 103; // 3 of them fail, unless the test says otherwise
        txFailures += failuresPerStart;
        rxPkts += 100;
        rxBytes += 6400;
        if (!startError.isEmpty()) { // sending, and it says why not all is well
            response->set_status(OstProto::Ack::kRpcError);
            response->set_notes(startError.toStdString());
            done->Run();
            return;
        }
        ack(response, done);
    }

    // As drone: only the owner of a lease of the port; no packet is counted
    void startAstf(::google::protobuf::RpcController *controller,
                   const ::OstProto::AstfRequest *request,
                   ::OstProto::Ack *response,
                   ::google::protobuf::Closure *done) override
    {
        if (!answers("startAstf", controller, done))
            return;
        QMutexLocker lock(&mutex_);
        expire();
        const LeaseTable::Access access = table_.access(
            int(request->port_id().id()), connectionOf(controller));
        if (access == LeaseTable::Access::Lost) {
            refuseLost(response, done);
            return;
        }
        if (access != LeaseTable::Access::Owner) {
            response->set_status(OstProto::Ack::kRpcError);
            response->set_notes("Port 1: ASTF needs a lease of the port");
            response->set_error_code("lease_required");
            done->Run();
            return;
        }
        changes << QStringLiteral("startAstf");
        astfRequests << *request;
        startedPort = int(request->port_id().id());
        startedPorts << startedPort;
        transmitting = true;
        pollsLeft_ = txPolls;
        ack(response, done);
    }

    void stopTransmit(::google::protobuf::RpcController *controller,
                      const ::OstProto::PortIdList *request,
                      ::OstProto::Ack *response,
                      ::google::protobuf::Closure *done) override
    {
        QList<quint32> ids;
        for (const auto &id : request->port_id())
            ids << id.id();
        int slow = 0;
        {
            QMutexLocker lock(&mutex_);
            stopCalls << ids;
            stoppedAt << QDeadlineTimer::current().deadline();
            readsAtStop = calls_.value("getStats");
            for (quint32 id : std::as_const(ids))
                slow = qMax(slow, slowStopMs.value(id));
        }
        if (!answers("stopTransmit", controller, done))
            return;
        QThread::msleep(slow);
        QMutexLocker lock(&mutex_);
        changes << QStringLiteral("stopTransmit");
        transmitting = transmitting && ignoresStop;
        ack(response, done);
    }

    void getStreamStats(::google::protobuf::RpcController *,
                        const ::OstProto::StreamGuidList *request,
                        ::OstProto::StreamStatsList *response,
                        ::google::protobuf::Closure *done) override
    {
        QMutexLocker lock(&mutex_);
        const quint32 portId = request->port_id_list().port_id(0).id();
        const int reads = ++streamStatsReads[portId];
        takeAway("getStreamStats");
        QList<quint32> asked;
        for (const auto &guid : request->stream_guid())
            asked << guid.id();
        askedGuids << asked;
        QList<quint32> guids{77};
        if (!statGuids.isEmpty()) { // of those asked, or all of them
            const QSet<quint32> wanted(asked.cbegin(), asked.cend());
            guids.clear();
            for (quint32 guid : std::as_const(statGuids))
                if (tellsTooMuch || wanted.isEmpty() || wanted.contains(guid))
                    guids << guid;
        }
        if (tellsTooMuch) {
            for (quint32 guid : std::as_const(guids)) {
                OstProto::StreamStats *other = response->add_stream_stats();
                other->mutable_port_id()->set_id(portId + 1);
                other->mutable_stream_guid()->set_id(guid);
            }
            guids += guids;
        }
        for (quint32 guid : std::as_const(guids)) {
            OstProto::StreamStats *stats = response->add_stream_stats();
            stats->mutable_port_id()->set_id(portId);
            stats->mutable_stream_guid()->set_id(guid);
            stats->set_tx_pkts(100);
            stats->set_rx_pkts(rxGrows ? 99 + reads : 99);
            stats->set_tx_duration(0.5);
            if (sequences) {
                stats->set_rx_unique(98);
                stats->set_rx_duplicates(1);
                stats->set_rx_reordered(2);
                stats->set_rx_max_reorder_depth(3);
                stats->set_rx_late(4);
                stats->set_rx_stale(5);
                for (int count : {6, 7, 8, 9, 10})
                    stats->add_rx_gap_histogram(quint64(count));
            }
            stats->MergeFrom(latency);
        }
        done->Run();
    }

    // The token of each checkVersion so far (empty: none sent)
    QList<QByteArray> tokensSent()
    {
        QMutexLocker lock(&mutex_);
        return tokensSent_;
    }

    // What a test sets
    // Told each call with answers(), and getPortIdList
    std::function<void(const QByteArray &)> heard;
    // By method: how many of the next calls get no answer (-1: all), and how
    // late the others are answered
    QMap<QByteArray, int> silent;
    QMap<QByteArray, int> slowMs;
    std::string portText;       // the name and description of every port
    QList<quint32> pauses;      // retry_after_sec of the next checkVersion
    bool otherVersion{false};   // checkVersion refuses the client's version
    quint32 firstPortId{1};     // 0: ids are positions, as a real drone's
    QString takeAwayRefusal;    // of releaseLease with take_away
    QList<quint32> takenAwayPorts; // read: of every releaseLease with take_away
    QList<quint32> streamIds;   // the streams the port already has
    QList<quint32> extraPortIds; // ports that are not there, in config and stats
    QList<quint32> portIds;     // of getPortIdList; empty: the two ports
    QList<int> portsAsked;      // read: ids of each call about ports
    bool transmitting{false};
    int txPolls{2};             // getStats calls that see the TX on; -1: all
    quint64 txPkts{1000};       // counted before the run
    quint64 txBytes{64000};
    quint64 latePkts{0};        // of before the run, not counted yet
    quint64 txAttempts{1002};   // counted before the run
    quint64 txFailures{2};
    bool sendsCounters{true};   // false: a 1.3.0 drone, with neither of them
    bool sequences{false};      // the stream has sequence numbers
    OstProto::StreamStats latency; // more fields of the stream stats
    QString buildError;
    QString txError;            // why the transmit broke, after a start
    bool refuseAdd{false};
    bool dropAtBuild{false};
    bool grantsCapabilities{true};
    QMap<quint32, QByteArray> manifests; // by port id
    std::optional<QByteArray> agent;    // agent_json; unset: not sent
    bool noSpeed{false};        // the ports do not know their speed
    bool dropWhileTransmitting{false}; // closes the connection during the TX
    OstProto::PortStats rateStats; // more fields, of a port that does not send
    quint64 rxPkts{500};        // received before the run, by every port
    quint64 rxBytes{32000};
    quint64 failuresPerStart{3};
    QList<quint32> busyPorts;     // transmitting for somebody else
    QList<quint32> trackingPorts; // with stream statistics already on
    bool trackingFails{false};  // they do not start; the answer is the same
    bool rxGrows{false};        // the stream stats never stop growing
    QList<quint32> exactPorts;  // with exact interleaved rates already on
    bool grantsLeases{true};
    quint32 leaseTtlMs{30000};  // what it grants
    QMap<quint32, QString> holders; // ports leased by somebody else
    QString lateHolder;         // leased after getStats showed them free
    QStringList leasedCalls;    // refused: the port is leased (3 of the writes)
    QString takeAwayAt;         // the call that finds the lease taken away
    bool takeAwayStops{false};  // and the ports stopped with it
    bool refuseRenew{false};
    int lostLeaseReplies{0};    // of the next acquisitions
    int buildMs{0};             // how long build() takes
    QString startError;         // of startTransmit, which starts anyway
    bool ignoresStop{false};    // stopTransmit says yes and the port goes on
    QMap<quint32, int> slowStopMs; // by port id: how late its stop is answered
    QList<quint32> statGuids;   // the stream stats of each port; empty: one, 77
    bool tellsTooMuch{false};   // all of them whatever is asked, first those of
                                // another port, and then each one twice

    // What a test reads: of each stopTransmit, its ports and when it came
    // (ms of a monotonic clock), and the getStats calls before the last one
    QList<QList<quint32>> stopCalls;
    QList<qint64> stoppedAt;
    int readsAtStop{0};
    // PortStats.astf by port id, whether or not it was started: drone keeps
    // that of the last startAstf
    QMap<quint32, OstProto::AstfStats> astfStats;
    QList<OstProto::AstfRequest> astfRequests; // read: of each startAstf
    QList<QList<quint32>> askedGuids; // of each getStreamStats
    // The calls that change the port, in order
    QStringList changes;
    QList<quint32> deletedIds;
    QList<quint32> addedIds;
    OstProto::StreamConfigList modified;
    int startedPort{-1};
    int capabilityCalls{0};
    // By port id, for runs of more than one port
    QMap<quint32, OstProto::StreamConfigList> modifiedByPort;
    QMap<quint32, int> modes;   // of modifyPort
    QList<int> startedPorts;
    QMap<quint32, bool> tracking; // of modifyPort
    QMap<quint32, bool> exactRates; // of modifyPort
    QList<quint32> clearedPorts;  // of clearStreamStats
    int clearedGuids{0};
    QMap<quint32, int> streamStatsReads;
    QStringList leaseCalls;     // "acquire", "renew" and "release"
    QList<quint32> leasedPorts; // of every acquire
    QString leaseOwner;
    quint32 askedTtlMs{0};
    QStringList changesAtRelease;
    int renewalsAfterBuild{-1}; // at the first getStats after a slow build()

    static constexpr char kFakeLeaseId[] = "fake-lease-secret";

private:
    static void ack(::OstProto::Ack *response, ::google::protobuf::Closure *done)
    {
        response->set_status(OstProto::Ack::kRpcSuccess);
        done->Run();
    }

    static void refuseLost(::OstProto::Ack *response,
                           ::google::protobuf::Closure *done)
    {
        response->set_status(OstProto::Ack::kRpcError);
        response->set_notes("Port 1: the lease expired or was taken away");
        response->set_error_code("lease_expired");
        done->Run();
    }

    bool refusedAsLeased(const char *call, ::OstProto::Ack *response,
                         ::google::protobuf::Closure *done) const
    {
        if (!leasedCalls.contains(QLatin1String(call)))
            return false;
        response->set_status(OstProto::Ack::kRpcError);
        response->set_notes("Port 1: leased by \"ana\"");
        response->set_error_code("port_leased");
        done->Run();
        return true;
    }

    // As connectionOf() of server/myservice.cpp
    static quint64 connectionOf(::google::protobuf::RpcController *controller)
    {
        return static_cast<PbRpcController*>(controller)->peer().connectionId;
    }

    // The table takes no term under 5 s: its clock runs that much faster
    int ttl() const { return qMax<int>(leaseTtlMs, LeaseTable::kMinTtlMs); }

    // All of these with mutex_ locked

    // The lease_id of the wire; the first one is kFakeLeaseId
    QByteArray grant(const LeaseTable::Grant &granted)
    {
        QByteArray id = kFakeLeaseId;
        if (granted_++)
            id += '-' + QByteArray::number(granted_);
        leases_.insert(id, {granted.id, granted.ports});
        return id;
    }

    // Drone does it each second; here, before the table is asked
    void expire()
    {
        const QList<LeaseTable::Broken> broken = table_.takeExpired();
        for (const LeaseTable::Broken &lease : broken) {
            ended_ = true;
            table_.stopped(lease.ports);
        }
    }

    void breakLeases(const QList<int> &ports)
    {
        const QList<LeaseTable::Broken> broken = table_.takeAway(ports);
        for (const LeaseTable::Broken &lease : broken) {
            ended_ = true;
            table_.stopped(lease.ports);
        }
    }

    void takeAway(const char *call)
    {
        if (leases_.isEmpty() || takeAwayAt != QLatin1String(call))
            return;
        QList<int> ports;
        for (const auto &lease : std::as_const(leases_))
            ports += lease.second;
        breakLeases(ports);
        if (takeAwayStops)
            transmitting = false;
    }

    // false: this call gets no answer
    bool answers(const QByteArray &method,
                 ::google::protobuf::RpcController *controller,
                 ::google::protobuf::Closure *done)
    {
        int ms = 0;
        if (heard)
            heard(method);
        {
            QMutexLocker lock(&mutex_);
            ++calls_[method];
            if (const int left = silent.value(method)) {
                if (left > 0)
                    silent[method] = left - 1;
                unanswered_.append({controller, done});
                return false;
            }
            ms = slowMs.value(method);
        }
        QThread::msleep(ms);    // not under the lock: the others go on
        return true;
    }

    QList<std::pair<::google::protobuf::RpcController *,
                    ::google::protobuf::Closure *>> unanswered_;
    QMap<QByteArray, int> calls_;
    QList<qint64> askedAt_;
    QElapsedTimer clock_ = [] { QElapsedTimer t; t.start(); return t; }();
    quint16 port_{0};
    QList<QByteArray> tokensSent_;
    // By lease_id of the wire: that of the table, and its ports
    QHash<QByteArray, std::pair<QByteArray, QList<int>>> leases_;
    int granted_{0};
    bool ended_{false};
    LeaseTable table_{[this] {
        return clock_.elapsed() * ttl() / qint64(qMax<quint32>(leaseTtlMs, 1));
    }};
    QMutex mutex_;
    int pollsLeft_{0};
    RpcServer server_{false};
};

} // namespace

#endif
