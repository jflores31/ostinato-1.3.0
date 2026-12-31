/*
Copyright (C) 2010 Srivats P.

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

#ifndef _MY_SERVICE_H
#define _MY_SERVICE_H

#include "../common/auditlog.h"
#include "../common/protocol.pb.h"
#include "../rpc/authpause.h"
#include "../rpc/sharedprotobufmessage.h"
#include "leasetable.h"
#include "safetypolicy.h"
#include "trafficbackend.h"

#include <QByteArray>
#include <QList>
#include <QMutex>
#include <QObject>
#include <QReadWriteLock>

#include <atomic>
#include <deque>

#define MAX_PKT_HDR_SIZE            1536
#define MAX_STREAM_NAME_SIZE        64

class AbstractPort;

class MyService: public QObject, public OstProto::OstService
{
    Q_OBJECT
public:
    // nowMs: the clock of the port leases; {}: a monotonic one (tests give one)
    explicit MyService(std::function<qint64()> nowMs = {});
    virtual ~MyService();

    // Around each call: the leases of its caller do not expire while it runs
    virtual void CallMethod(const ::google::protobuf::MethodDescriptor *method,
        ::google::protobuf::RpcController *controller,
        const ::google::protobuf::Message *request,
        ::google::protobuf::Message *response,
        ::google::protobuf::Closure *done);

    // Token the clients must send in checkVersion (empty: none needed). Set
    // once by Drone::init(), before the server listens and so before any
    // connection thread exists; after that it is only read, from the
    // connection threads, so it needs no lock.
    void setRpcTokens(const QList<QByteArray> &tokens) { rpcTokens_ = tokens; }

    // The limits of drone.ini, given to every port. Set once, like the tokens
    void setSafetyPolicy(const SafetyPolicy &policy);

    // The log of Audit/Folder. Set once, like the tokens; without it nothing is
    // logged
    void setAuditLog(std::unique_ptr<AuditLog> log);

    // How long startTransmit() waits for the engines it started (tests)
    void setEngineStartTimeout(int msecs) { engineStartTimeoutMs_ = msecs; }

    /* Methods provided by the service */
    virtual void getPortIdList(::google::protobuf::RpcController* controller,
        const ::OstProto::Void* request,
        ::OstProto::PortIdList* response,
        ::google::protobuf::Closure* done);
    virtual void getPortConfig(::google::protobuf::RpcController* controller,
        const ::OstProto::PortIdList* request,
        ::OstProto::PortConfigList* response,
        ::google::protobuf::Closure* done);
    virtual void getCapabilities(::google::protobuf::RpcController* controller,
        const ::OstProto::PortIdList* request,
        ::OstProto::PortCapabilitiesList* response,
        ::google::protobuf::Closure* done);
    virtual void modifyPort(::google::protobuf::RpcController* /*controller*/,
        const ::OstProto::PortConfigList* request,
        ::OstProto::Ack* response,
        ::google::protobuf::Closure* done);
    virtual void getStreamIdList(::google::protobuf::RpcController* controller,
        const ::OstProto::PortId* request,
        ::OstProto::StreamIdList* response,
        ::google::protobuf::Closure* done);
    virtual void getStreamConfig(::google::protobuf::RpcController* controller,
        const ::OstProto::StreamIdList* request,
        ::OstProto::StreamConfigList* response,
        ::google::protobuf::Closure* done);
    virtual void addStream(::google::protobuf::RpcController* controller,
        const ::OstProto::StreamIdList* request,
        ::OstProto::Ack* response,
        ::google::protobuf::Closure* done);
    virtual void deleteStream(::google::protobuf::RpcController* controller,
        const ::OstProto::StreamIdList* request,
        ::OstProto::Ack* response,
        ::google::protobuf::Closure* done);
    virtual void modifyStream(::google::protobuf::RpcController* controller,
        const ::OstProto::StreamConfigList* request,
        ::OstProto::Ack* response,
        ::google::protobuf::Closure* done);
    virtual void startTransmit(::google::protobuf::RpcController* controller,
        const ::OstProto::PortIdList* request,
        ::OstProto::Ack* response,
        ::google::protobuf::Closure* done);
    virtual void stopTransmit(::google::protobuf::RpcController* controller,
        const ::OstProto::PortIdList* request,
        ::OstProto::Ack* response,
        ::google::protobuf::Closure* done);
    virtual void startAstf(::google::protobuf::RpcController* controller,
        const ::OstProto::AstfRequest* request,
        ::OstProto::Ack* response,
        ::google::protobuf::Closure* done);
    virtual void startCapture(::google::protobuf::RpcController* controller,
        const ::OstProto::PortIdList* request,
        ::OstProto::Ack* response,
        ::google::protobuf::Closure* done);
    virtual void stopCapture(::google::protobuf::RpcController* controller,
        const ::OstProto::PortIdList* request,
        ::OstProto::Ack* response,
        ::google::protobuf::Closure* done);
    virtual void getCaptureBuffer(::google::protobuf::RpcController* controller,
        const ::OstProto::PortId* request,
        ::OstProto::CaptureBuffer* response,
        ::google::protobuf::Closure* done);
    virtual void getStats(::google::protobuf::RpcController* controller,
        const ::OstProto::PortIdList* request,
        ::OstProto::PortStatsList* response,
        ::google::protobuf::Closure* done);
    virtual void clearStats(::google::protobuf::RpcController* controller,
        const ::OstProto::PortIdList* request,
        ::OstProto::Ack* response,
        ::google::protobuf::Closure* done);

    virtual void getStreamStats(::google::protobuf::RpcController* controller,
        const ::OstProto::StreamGuidList* request,
        ::OstProto::StreamStatsList* response,
        ::google::protobuf::Closure* done);
    virtual void clearStreamStats(::google::protobuf::RpcController* controller,
        const ::OstProto::StreamGuidList* request,
        ::OstProto::Ack* response,
        ::google::protobuf::Closure* done);

    virtual void checkVersion(::google::protobuf::RpcController* controller,
        const ::OstProto::VersionInfo* request,
        ::OstProto::VersionCompatibility* response,
        ::google::protobuf::Closure* done);

    virtual void build(::google::protobuf::RpcController* controller,
        const ::OstProto::BuildConfig* request,
        ::OstProto::Ack* response,
        ::google::protobuf::Closure* done);

    // DeviceGroup and Protocol Emulation
    virtual void getDeviceGroupIdList(
        ::google::protobuf::RpcController* controller,
        const ::OstProto::PortId* request,
        ::OstProto::DeviceGroupIdList* response,
        ::google::protobuf::Closure* done);
    virtual void getDeviceGroupConfig(
        ::google::protobuf::RpcController* controller,
        const ::OstProto::DeviceGroupIdList* request,
        ::OstProto::DeviceGroupConfigList* response,
        ::google::protobuf::Closure* done);
    virtual void addDeviceGroup(
        ::google::protobuf::RpcController* controller,
        const ::OstProto::DeviceGroupIdList* request,
        ::OstProto::Ack* response,
        ::google::protobuf::Closure* done);
    virtual void deleteDeviceGroup(
        ::google::protobuf::RpcController* controller,
        const ::OstProto::DeviceGroupIdList* request,
        ::OstProto::Ack* response,
        ::google::protobuf::Closure* done);
    virtual void modifyDeviceGroup(
        ::google::protobuf::RpcController* controller,
        const ::OstProto::DeviceGroupConfigList* request,
        ::OstProto::Ack* response,
        ::google::protobuf::Closure* done);

    virtual void getDeviceList(
        ::google::protobuf::RpcController* controller,
        const ::OstProto::PortId* request,
        ::OstProto::PortDeviceList* response,
        ::google::protobuf::Closure* done);

    virtual void resolveDeviceNeighbors(
        ::google::protobuf::RpcController* controller,
        const ::OstProto::PortIdList* request,
        ::OstProto::Ack* response,
        ::google::protobuf::Closure* done);
    virtual void clearDeviceNeighbors(
        ::google::protobuf::RpcController* controller,
        const ::OstProto::PortIdList* request,
        ::OstProto::Ack* response,
        ::google::protobuf::Closure* done);
    virtual void getDeviceNeighbors(
        ::google::protobuf::RpcController* controller,
        const ::OstProto::PortId* request,
        ::OstProto::PortNeighborList* response,
        ::google::protobuf::Closure* done);

    //! Stops the transmit of every port that is transmitting; returns how
    //! many it stopped. Runs in the caller's thread.
    int stopTransmitOnAllPorts();

    // Port reservations (ADR-0006, decision 2)
    virtual void acquireLease(::google::protobuf::RpcController* controller,
        const ::OstProto::LeaseRequest* request,
        ::OstProto::LeaseReply* response,
        ::google::protobuf::Closure* done);
    virtual void releaseLease(::google::protobuf::RpcController* controller,
        const ::OstProto::LeaseRequest* request,
        ::OstProto::Ack* response,
        ::google::protobuf::Closure* done);
    //! Stops what the leases that expired leave. Runs in the caller's thread.
    void expireLeases();
    //! drone's 1 s timer: expireLeases(), then the ports that have transmitted
    //! for Safety/MaxDuration. Runs in the caller's thread.
    void everySecond();
    //! The end of a connection (RpcPeer::connectionId)
    void connectionClosed(quint64 connectionId);

    friend quint64 getDeviceMacAddress(
            int portId, int streamId, int frameIndex);
    friend quint64 getNeighborMacAddress(
            int portId, int streamId, int frameIndex);
signals:
    void notification(int notifType, SharedProtobufMessage notifData);

private:
    QString frameValueErrorNotes(int portId, int error);
    // Waits for the engines of these starts (port, its startNo_) to start, with
    // one deadline and no lock held in between; returns the notes of those that
    // did not, or that are leased to another one meanwhile. A port that has
    // been started again since is left alone
    QString waitForEngines(const QList<std::pair<int, int>> &starts,
        ::google::protobuf::RpcController *controller, OstProto::Ack *ack);
    // Both under the write lock of the port: whether its lease forbids the
    // caller to change it. The first returns the line for the notes (empty: it
    // may) and sets error_code; the second also fills the reply
    QString leaseRefusal(int portId,
        ::google::protobuf::RpcController *controller, OstProto::Ack *ack);
    bool refusedByLease(int portId,
        ::google::protobuf::RpcController *controller, OstProto::Ack *ack);
    // A broken lease whose ports are not all stopped yet
    struct Stopping {
        LeaseTable::Broken lease;
        QString how;                // ends the line logged for it
        const char *result;         // of the stop in the audit log
        QString client;             // who took it away
        QList<int> left, sending;   // to stop; stopped while transmitting
    };
    QList<Stopping> stopping(const QList<LeaseTable::Broken> &broken,
        const QString &how, const char *result, const QString &client = {});
    // Stops what is left of these leases, waiting waitMs for each port (-1:
    // for ever); those with no port left are logged and removed
    void stopBroken(QList<Stopping> &leases, int waitMs);
    // Why drone asks a port to stop
    struct Asked {
        const char *result = nullptr;   // of the stop in the audit log; or none
        QString client;                 // who took its lease away
    };
    // Asks a port for which due() holds to stop, with no lock of it, and keeps
    // why; tell: a long call on the port is to give way
    void askToStop(int portId, const std::function<bool(int)> &due,
        const Asked &why, bool tell);
    // What a port was asked to stop for, and not noted yet
    Asked askedToStop(int portId);
    // Stops those of these ports for which due() holds: all are asked to first,
    // with no lock, so that they stop side by side, and then each one is
    // completed, and its cut noted, under its write lock, where stopped() is
    // called. A port whose lock is not had in waitMs goes to *busy, for the
    // caller to try again. Returns those that were transmitting
    QList<int> stopPorts(const QList<int> &ports,
        const std::function<bool(int)> &due,
        const std::function<Asked(int)> &why,
        const std::function<void(int)> &stopped,
        int waitMs, QList<int> *busy);
    // Stops the transmit of every port, side by side; returns how many were
    // transmitting
    int stopAll(const char *cause);

    // The audit log: with no log they do nothing.
    // For what a client can repeat without sending, limited; it stops nothing
    // and an empty client or owner is left out
    void logEvent(const char *event, QJsonObject fields,
        const QString &client, const QString &owner = {});
    void logRefused(int portId,
        ::google::protobuf::RpcController *controller, const QString &reason);
    // A capture started or read, under the lock of the port
    void logCapture(const char *event, int portId,
        ::google::protobuf::RpcController *controller);

    // These under the write lock of the port.
    // Once the engine of the port has prepared ('prepared'): logs the start
    // and starts it. *cut: the transmit before was cut by the time limit, and
    // that is not told yet; an engine that is not up yet goes to *starting
    BackendResult startPrepared(int portId, BackendResult prepared,
        ::google::protobuf::RpcController *controller,
        QList<std::pair<int, int>> *starting, bool *cut,
        const OstProto::AstfProfile *astf = nullptr);
    // false: the start could not be written, and why. astf: of TCP connections
    bool logStart(int portId, ::google::protobuf::RpcController *controller,
        const OstProto::AstfProfile *astf, QString *error);
    // Before a port is asked to stop: a transmit that is over already is
    // closed as it ended, else this is why it ends
    void logStopCause(int portId, const char *result,
        const QString &client = {});
    // Writes the stop of the port's start once its transmit is over; error:
    // why it broke, if the engine does not tell
    void logStop(int portId, const QString &error = {});
    // When a transmit that starts now is to be cut, on the clock of nowMs_
    qint64 transmitDeadline() const;

    /* 
     * NOTES:
     * - AbstractPort::id() and index into portInfo[] are same!
     * - portLock[] size and order should be same as portInfo[] as the
     *   same index is used for both.
     * - we assume that once populated by the constructor, the list(s) 
     *   never change (objects in the list can change, but not the list itself)
     * - locking is at port granularity, not at stream granularity - for now
     *   this seems sufficient. Revisit later, if required
     */
    QList<AbstractPort*>    portInfo;
    QList<QReadWriteLock*>  portLock;

    LeaseTable leases_;
    // The capture of the port was started by the owner of its lease: it stops
    // with the lease. Under the write lock of the port, as portInfo
    QList<bool> ownerCapture_;

    std::function<qint64()> nowMs_;     // of the leases and of the time limit
    // Safety/MaxDuration, written under the write lock of the port: when its
    // transmit is to be cut (0: never), read without it, and whether the last
    // one was. The deadline of an engine that starts moves under stopLock_
    std::deque<std::atomic<qint64>> txDeadline_;
    QList<bool> txCut_;
    // Asked to stop while it transmitted, and the cut not noted yet: it is
    // told as cut even if it is over when its lock is had. Under stopLock_, a
    // leaf: held for microseconds, never while the lock of a port is waited
    // for, and nothing is written under it
    QMutex stopLock_;
    QList<Asked> stopAsked_;
    // Its engine is in start(): nobody asks it to stop then, and whoever had
    // to completes the stop once it has the lock of the port. Under stopLock_
    QList<bool> starting_;
    // How many starts each port has had, under its write lock
    QList<int> startNo_;
    // Of the timer's thread only
    QList<Stopping> expiring_;
    // The longest the timer's thread waits for the lock of a port
    static constexpr int kPortWaitMs = 20;

    QList<QByteArray> rpcTokens_;
    // The pause after a wrong token. checkVersion() runs in the connection
    // threads: authLock_ makes looking at the pause, comparing and counting one
    // step. Never held with the lock of a port
    QMutex authLock_;
    AuthPause authPause_;
    SafetyPolicy safety_;
    std::unique_ptr<AuditLog> audit_;   // null: no log
    // The `start` in the log with no `stop` yet, under the write lock of the
    // port; 'open' is also read without it
    struct Logged {
        std::atomic<bool> open{false};
        const char *result = nullptr;   // why it is being stopped; else null
        QString client;                 // who asked for that
    };
    std::deque<Logged> logged_;
    static constexpr int kEngineStartTimeoutMs = 10000;
    int engineStartTimeoutMs_ = kEngineStartTimeoutMs;
};

#endif
