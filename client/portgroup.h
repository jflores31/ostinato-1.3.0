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

#ifndef _PORT_GROUP_H
#define _PORT_GROUP_H

#include "port.h"
#include <QByteArray>
#include <QElapsedTimer>
#include <QHostAddress>
#include <QSet>
#include <QTcpSocket>
#include <QTimer>

#include "../common/protocol.pb.h"
#include "pbrpcchannel.h"

/* TODO
HIGH
MED
LOW
- Allow hostnames in addition to IP Address as "server address"
*/

#define DEFAULT_SERVER_PORT        7878

namespace OstProto {
    class PortContent;
    class PortGroupContent;
    class StreamStatsList;
}

class QFile;

class PortGroup : public QObject {
    Q_OBJECT

private:
    enum { kIncompatible, kCompatible, kUnknown } compat;
    static quint32 mPortGroupAllocId;
    quint32        mPortGroupId;
    QString        mUserAlias;            // user defined

    bool            reconnect;
    bool            connectWhenDisconnected_ = false;
    int             reconnectAfter;     // time in milliseconds
    static const int kMinReconnectWaitTime = 2000; // ms
    static const int kMaxReconnectWaitTime = 60000; // ms
    QTimer          *reconnectTimer;
    PbRpcChannel    *rpcChannel;
    PbRpcController *statsController;
    bool            isGetStatsPending_;
    bool            capabilitiesGranted_ = false; // by drone, in checkVersion
    bool            leasesGranted_ = false;       // by drone, in checkVersion
    bool            unknownStatsPortWarned_ = false; // in this connection
    QSet<quint32>   viewCapturePending_; // ids of the ports with a View Capture
    QElapsedTimer   applyTimer_;
    bool            applyRefusedByLease_ = false; // some call of this Apply

    // TLS of the connection in course (see connectToHost())
    bool            tlsRequested_ = false;
    bool            tlsEstablished_ = false;    // connected(): after encrypted()
    QByteArray      pendingCertificate_;

    OstProto::OstService::Stub *serviceStub;

    OstProto::PortIdList       *portIdList_;
    OstProto::PortStatsList    *portStatsList_;

    OstProto::PortGroupContent *atConnectConfig_;
    QList<const OstProto::PortContent*> atConnectPortConfig_;

public: // FIXME(HIGH): member access
    QList<Port*>        mPorts;

public:
    PortGroup(QString serverName = "127.0.0.1",
        quint16 port = DEFAULT_SERVER_PORT); 
    ~PortGroup();

    void connectToHost();
    void connectToHost(QString serverName, quint16 port);
    void disconnectFromHost() {
        reconnect = false;
        connectWhenDisconnected_ = false;
        cancelReconnect(); // also cancels a wait in course
        rpcChannel->tearDown();
    }

    // A reconnection is waiting for its time: disconnectFromHost() cancels it
    bool isReconnectPending() const { return reconnectTimer->isActive(); }

    // Connects, as soon as the channel is down if it is not yet. The token is
    // asked from rpcTokenMemory() at each connection, so the one entered a
    // moment ago is used
    void connectWithNewToken();

    // TLS for the RPC of this drone (settings of the GUI, by host and port: see
    // rpctlsstore.h), from the next connection. Never in clear text once on.
    bool useTls() const;
    void setUseTls(bool on);

    // The fingerprint of the certificate the drone showed, which the user has
    // not trusted yet (empty if none): see certificateTrustRequired()
    const QByteArray &pendingCertificate() const { return pendingCertificate_; }
    void clearPendingCertificate() { pendingCertificate_.clear(); }

    void setConfigAtConnect(const OstProto::PortGroupContent *config);

    int numPorts() const { return mPorts.size(); }
    int numReservedPorts() const;
    quint32 id() const { return mPortGroupId; } 

    const QString& userAlias() const { return mUserAlias; } 
    void setUserAlias(QString alias) { mUserAlias = alias; };

    const QString serverName() const
        { return rpcChannel->serverName(); }
    quint16 serverPort() const 
        { return rpcChannel->serverPort(); } 
    const QString serverFullName() const;
    QAbstractSocket::SocketState state() const {
        if (compat == kIncompatible)
            return QAbstractSocket::SocketState(-1);
        return rpcChannel->state();
    }
    // The state of the socket itself: unlike state(), it is not hidden
    // behind -1 once drone refused the connection (kIncompatible)
    QAbstractSocket::SocketState socketState() const {
        return rpcChannel->state();
    }

    void processVersionCompatibility(PbRpcController *controller);
    void processPortIdList(PbRpcController *controller);
    void processPortConfigList(PbRpcController *controller);
    void processCapabilities(PbRpcController *controller);

    void processAddStreamAck(PbRpcController *controller);
    void processDeleteStreamAck(PbRpcController *controller);
    void processModifyStreamAck(int portIndex, PbRpcController *controller);
    void processApplyBuildAck(int portIndex, PbRpcController *controller);

    void processAddDeviceGroupAck(PbRpcController *controller);
    void processDeleteDeviceGroupAck(PbRpcController *controller);
    void processModifyDeviceGroupAck(int portIndex, PbRpcController *controller);

    void processDeviceList(int portIndex, PbRpcController *controller);
    void processDeviceNeighbors(int portIndex, PbRpcController *controller);

    void modifyPort(int portId, OstProto::Port portConfig);
    void processModifyPortAck(PbRpcController *controller);
    void processModifyPortBuildAck(bool restoreUi, PbRpcController *controller);
    void processUpdatedPortConfig(PbRpcController *controller);

    void getStreamIdList();
    void processStreamIdList(int portIndex, PbRpcController *controller);
    void getStreamConfigList(int portIndex);
    void processStreamConfigList(int portIndex, PbRpcController *controller);

    void processModifyStreamAck(OstProto::Ack *ack);

    void getDeviceGroupIdList();
    void processDeviceGroupIdList(int portIndex, PbRpcController *controller);
    void getDeviceGroupConfigList(int portIndex);
    void processDeviceGroupConfigList(
            int portIndex,
            PbRpcController *controller);

    bool portIdAt(uint portIndex, quint32 *portId) const;
    int portIndexById(uint id) const; // position in mPorts, or -1

    void startTx(QList<uint> *portList = NULL);
    void processStartTxAck(PbRpcController *controller);
    void stopTx(QList<uint> *portList = NULL);
    void processStopTxAck(PbRpcController *controller);

    void startCapture(QList<uint> *portList = NULL);
    void processStartCaptureAck(PbRpcController *controller);
    void stopCapture(QList<uint> *portList = NULL);
    void processStopCaptureAck(PbRpcController *controller);
    void viewCapture(QList<uint> *portList = NULL);
    void processViewCaptureAck(PbRpcController *controller);

    void resolveDeviceNeighbors(QList<uint> *portList = NULL);
    void processResolveDeviceNeighborsAck(PbRpcController *controller);
    void clearDeviceNeighbors(QList<uint> *portList = NULL);
    void processClearDeviceNeighborsAck(PbRpcController *controller);

    // Drone has port leases (ADR-0006) and takes them away on request
    bool hasLeases() const { return leasesGranted_; }
    // Breaks the lease of that port, only if 'owner' still holds it
    void breakLease(quint32 portId, const QString &owner);
    void processBreakLeaseAck(PbRpcController *controller);

    void getPortStats();
    void processPortStatsList();
    void clearPortStats(QList<uint> *portList = NULL);
    void processClearPortStatsAck(PbRpcController *controller);
    bool clearStreamStats(QList<uint> *portList = NULL);
    void processClearStreamStatsAck(PbRpcController *controller);
    bool getStreamStats(QList<uint> *portList = NULL);
    void processStreamStatsList(PbRpcController *controller);

signals:
    // Drone refused the connection: it needs a token (missing or wrong)
    void authenticationRequired(quint32 portGroupId);
    // Drone showed a certificate that was not trusted yet: the user decides
    // (pendingCertificate())
    void certificateTrustRequired(quint32 portGroupId);
    void applyFinished();
    void portGroupDataChanged(int portGroupId, int portId = 0xFFFF);
    void portListAboutToBeChanged(quint32 portGroupId);
    void portListChanged(quint32 portGroupId);
    void statsChanged(quint32 portGroupId);
    void streamStatsReceived(quint32 portGroupId,
                             const OstProto::StreamStatsList *stats);

private slots:
    void on_reconnectTimer_timeout();
    void on_rpcChannel_stateChanged(QAbstractSocket::SocketState state);
    void on_rpcChannel_connected();
    void on_rpcChannel_disconnected();
    void on_rpcChannel_error(QAbstractSocket::SocketError socketError);
    void on_rpcChannel_callTimedOut(int methodId);
    void on_rpcChannel_tlsCertificateUnknown(const QByteArray &fingerprint);
    void on_rpcChannel_tlsCertificateMismatch(const QByteArray &pinned,
                                              const QByteArray &presented);

    void on_rpcChannel_notification(int notifType, 
            ::google::protobuf::Message *notification);

    void when_portListChanged(quint32 portGroupId);

private:
    // Stops the wait for a reconnection, if any, and tells the views
    void cancelReconnect();
    void noteLeaseRefusal(const OstProto::Ack &ack);
    // setTls() of the channel for the drone host:port, as the settings say
    void applyTlsSettings(const QString &host, quint16 port);

public slots:
    void when_configApply(int portIndex);
    void getDeviceInfo(int portIndex);

};

#endif
