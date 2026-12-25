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

#include "drone.h"

#include "myservice.h"
#include "params.h"
#include "rpclisten.h"
#include "rpcserver.h"
#include "rpctls.h"
#include "rpctoken.h"
#include "safetypolicy.h"
#include "settings.h"

#include <QDir>
#include <QFileInfo>
#include <QMetaType>
#include <QTimer>

#include <cstdio>

extern Params appParams;
#include "version.h"

Drone::Drone(QObject *parent)
     : QObject(parent)
{
#ifdef QT_DEBUG
    bool enableLogs = true;
#else
    bool enableLogs = !appParams.optLogsDisabled();
#endif

    rpcServer = new RpcServer(enableLogs);
    service = new MyService();
}

Drone::~Drone()
{
    delete rpcServer;
    delete service;
}

bool Drone::init(const QString &environmentToken)
{
    const std::optional<QString> cmdLineAddr = appParams.rpcServerAddress();
    const QString iniAddr = appSettings->value(kRpcServerAddress).toString();
    QHostAddress address;

    Q_ASSERT(rpcServer);

    qRegisterMetaType<SharedProtobufMessage>("SharedProtobufMessage");

    // Before anything else: a drone.ini that cannot be read, or a limit that
    // is not understood, must not leave drone running without it
    QString problem;
    const std::optional<SafetyPolicy> safety =
        SafetyPolicy::fromSettings(*appSettings, &problem);
    const std::optional<QString> auditFolder = safety
        ? auditFolderFromSettings(*appSettings, &problem) : std::nullopt;
    if (!auditFolder) {
        fprintf(stderr, "%s\n", qPrintable(problem));
        fflush(stderr);
        return false;
    }

    if (!rpcListenAddress(cmdLineAddr, iniAddr, &address)) {
        // Always on stderr: without -d the Qt message handler drops warnings
        fprintf(stderr, "Invalid listen address <%s> given by %s: "
                "use an IP address such as 127.0.0.1, or localhost\n",
                qPrintable(cmdLineAddr ? *cmdLineAddr : iniAddr),
                cmdLineAddr ? "-a" : "RpcServer/Address");
        fflush(stderr);
        return false;
    }

    QByteArray token;
    QByteArray previousToken;
    QByteArray envToken;
    if (!rpcTokensFromSettings(appSettings->value(kRpcServerToken),
                               appSettings->value(kRpcServerPreviousToken),
                               &token, &previousToken, &problem)) {
        // Never prints a token
        fprintf(stderr, "%s\n", qPrintable(problem));
        fflush(stderr);
        return false;
    }
    if (!rpcTokenFromSetting(QVariant(environmentToken), &envToken,
                             &problem)) {
        fprintf(stderr, "%s %s\n", kRpcTokenEnvVar, qPrintable(problem));
        fflush(stderr);
        return false;
    }
    if (!token.isEmpty() || !envToken.isEmpty()) {
        QList<QByteArray> tokens;
        if (!token.isEmpty())
            tokens << token;
        if (!previousToken.isEmpty())
            tokens << previousToken;
        if (!envToken.isEmpty())
            tokens << envToken;
        service->setRpcTokens(tokens);

        if (!token.isEmpty() && !envToken.isEmpty())
            fprintf(stderr, "Clients must send the token set in "
                    "RpcServer/Token or the one given in %s\n",
                    kRpcTokenEnvVar);
        else if (!token.isEmpty())
            fprintf(stderr,
                    "Clients must send the token set in RpcServer/Token\n");
        else
            fprintf(stderr, "Clients must send the token given in %s\n",
                    kRpcTokenEnvVar);
        if (!previousToken.isEmpty())
            fprintf(stderr, "RpcServer/PreviousToken still opens this drone: "
                    "take it out when no client uses it\n");
        fflush(stderr);
    }

    RpcTlsMode tlsMode;
    if (!rpcTlsModeFromSetting(appSettings->value(kRpcServerTls), &tlsMode,
                               &problem)) {
        fprintf(stderr, "RpcServer/Tls %s\n", qPrintable(problem));
        fflush(stderr);
        return false;
    }
    if (tlsMode != RpcTlsMode::Off) {
        const QString certFile =
            appSettings->value(kRpcServerTlsCertificate).toString();
        if (certFile.isEmpty()) {
            fprintf(stderr, "RpcServer/TlsCertificate is not set: "
                    "RpcServer/Tls needs a PKCS#12 file with the certificate "
                    "and its RSA key\n");
            fflush(stderr);
            return false;
        }

        // A relative path is relative to the folder of the settings file
        const QString path = QDir(QFileInfo(appSettings->fileName())
                                      .absolutePath()).absoluteFilePath(certFile);
        QSslConfiguration tlsConfig = QSslConfiguration::defaultConfiguration();
        if (!loadRpcTlsCertificate(path, &tlsConfig, &problem)) {
            fprintf(stderr, "RpcServer/TlsCertificate %s: %s\n",
                    qPrintable(QDir::toNativeSeparators(path)),
                    qPrintable(problem));
            fflush(stderr);
            return false;
        }

        rpcServer->setTls(tlsMode, tlsConfig);
        fprintf(stderr, "TLS %s: certificate SHA-256 fingerprint %s\n",
                tlsMode == RpcTlsMode::Required ? "required" : "optional",
                rpcCertificateFingerprint(tlsConfig.localCertificate())
                    .constData());
        fflush(stderr);
    }

    QStringList limits;
    if (safety->maxBitsPerSec)
        limits << QString("%1 %2 Mbit/s").arg(kSafetyMaxRateKey,
            QString::number(safety->maxBitsPerSec / 1e6, 'g', 10));
    if (safety->maxPacketsPerSec)
        limits << QString("%1 %2 packets/s").arg(kSafetyMaxPacketRateKey,
            QString::number(safety->maxPacketsPerSec, 'g', 10));
    if (safety->maxTransmitSeconds)
        limits << QString("%1 %2 s").arg(kSafetyMaxDurationKey,
            QString::number(safety->maxTransmitSeconds));
    if (!safety->targets.isEmpty()) {
        QStringList targets;
        for (const auto &[network, prefix] : safety->targets)
            targets << QString("%1/%2").arg(network.toString(),
                                            QString::number(prefix));
        limits << QString("%1 %2 (frames that are not IP: %3)")
                      .arg(kSafetyAllowedTargetsKey, targets.join(", "),
                           safety->allowNonIp ? "allowed" : "refused");
    }
    if (!limits.isEmpty()) {
        fprintf(stderr, "Safety limits: %s\n",
                qPrintable(limits.join("; ")));
        fflush(stderr);
    }

    service->setSafetyPolicy(*safety);

    // Before listening: a log that cannot be written stops the start
    if (!auditFolder->isEmpty()) {
        auto audit = std::make_unique<AuditLog>();
        if (!audit->open(*auditFolder, &problem)
                || !audit->append("opened", {{"version", QString(version)}},
                                  &problem)) {
            // One arg(): the folder may hold a "%1"
            fprintf(stderr, "%s\n", qPrintable(QString("Audit/Folder %1: %2")
                .arg(QDir::toNativeSeparators(*auditFolder), problem)));
            fflush(stderr);
            return false;
        }
        fprintf(stderr, "Audit log in %s\n",
                qPrintable(QDir::toNativeSeparators(*auditFolder)));
        fflush(stderr);
        service->setAuditLog(std::move(audit));
    }

    if (!rpcServer->registerService(service, address, appParams.servicePortNumber()))
    {
        // Always on stderr, like the other start up errors
        fprintf(stderr, "Unable to listen on %s port %d: %s\n",
                qPrintable(address.toString()), appParams.servicePortNumber(),
                qPrintable(rpcServer->errorString()));
        fflush(stderr);
        return false;
    }

    connect(service, SIGNAL(notification(int, SharedProtobufMessage)), 
            rpcServer, SIGNAL(notifyClients(int, SharedProtobufMessage)));

    // Port leases (ADR-0006) and Safety/MaxDuration: all in the main thread
    connect(rpcServer, &RpcServer::connectionClosed,
            service, &MyService::connectionClosed);
    auto *secondTimer = new QTimer(this);
    connect(secondTimer, &QTimer::timeout, service, &MyService::everySecond);
    secondTimer->start(1000);

    if (appSettings->value(kRpcServerStopTxOnLastDisconnect, false).toBool()) {
        // Direct connection: both live in the main thread, so no new
        // connection can come in between the count reaching 0 and the stop
        connect(rpcServer, &RpcServer::lastClientDisconnected,
                this, &Drone::onLastClientDisconnected);
        fprintf(stderr, "Transmit stops when the last client disconnects "
                "(RpcServer/StopTransmitOnLastDisconnect)\n");
        fflush(stderr);
    }

    return true;
}

MyService* Drone::rpcService()
{
    return service;
}

void Drone::onLastClientDisconnected()
{
    const int n = service->stopTransmitOnAllPorts();

    if (n > 0) {
        fprintf(stderr, "Last client disconnected: stopped transmit on "
                "%d port(s)\n", n);
        fflush(stderr);
    }
    else
        qDebug("Last client disconnected: no port was transmitting");
}


