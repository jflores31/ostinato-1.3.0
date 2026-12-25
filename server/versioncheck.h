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

#ifndef _VERSION_CHECK_H
#define _VERSION_CHECK_H

// The version check of drone (checkVersion): token first, then version

#include "authpause.h"
#include "pbrpccontroller.h"
#include "protocol.pb.h"
#include "rpcframe.h"
#include "rpctoken.h"

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>

enum class VersionCheck {
    Accepted,   // reply: kCompatible
    Refused,    // reply: kIncompatible; the connection is closed
    Invalid     // the version of the client is not valid; reply not touched
};

// A token is needed if any entry is not empty
inline bool rpcTokenNeeded(const QList<QByteArray> &tokens)
{
    for (const QByteArray &token : tokens)
        if (!token.isEmpty())
            return true;
    return false;
}

// Checks 'request' against the tokens of drone ('tokens': a token is needed if
// any entry is not empty, and any of them is accepted) and its version. The
// token goes before the version: a client without the token learns nothing
// else.
inline VersionCheck checkClientVersion(
        const QList<QByteArray> &tokens, const QString &serverVersion,
        const OstProto::VersionInfo &request,
        OstProto::VersionCompatibility *reply)
{
    if (rpcTokenNeeded(tokens)
            && !rpcTokenMatchesAny(
                tokens, QByteArray::fromStdString(request.auth_token()))) {
        reply->set_result(OstProto::VersionCompatibility::kIncompatible);
        reply->set_auth_failed(true);
        reply->set_notes(kRpcAuthFailedNote);
        return VersionCheck::Refused;
    }

    const QStringList client =
        QString::fromStdString(request.version()).split('.');
    if (client.size() < 2)
        return VersionCheck::Invalid;

    const QStringList my = serverVersion.split('.');
    Q_ASSERT(my.size() >= 2);

    // Compare only major and minor numbers
    if (client[0] == my[0] && client[1] == my[1]) {
        reply->set_result(OstProto::VersionCompatibility::kCompatible);

        // RPC v2: the features the client offered that drone supports. A
        // client that offers none (1.3.0, python-ostinato) gets the reply of
        // 1.3.0, byte for byte.
        if (request.has_rpc_features())
            reply->set_rpc_features(request.rpc_features()
                                    & kRpcFeaturesSupported);
        return VersionCheck::Accepted;
    }

    reply->set_result(OstProto::VersionCompatibility::kIncompatible);
    reply->set_notes(QString("Drone needs controller version %1.%2.x")
                         .arg(my[0], my[1]).toStdString());
    return VersionCheck::Refused;
}

// Same with a single token (empty: none needed)
inline VersionCheck checkClientVersion(
        const QByteArray &token, const QString &serverVersion,
        const OstProto::VersionInfo &request,
        OstProto::VersionCompatibility *reply)
{
    return checkClientVersion(QList<QByteArray>{token}, serverVersion, request,
                              reply);
}

// The same, with the pause after a wrong token: during it, a token is refused
// without being compared, and the reply says how long is left. Only a token
// that is sent counts. The caller holds the lock of 'pause'.
inline VersionCheck checkClientVersion(
        const QList<QByteArray> &tokens, const QString &serverVersion,
        const OstProto::VersionInfo &request,
        OstProto::VersionCompatibility *reply,
        AuthPause &pause, const QHostAddress &peer, qint64 nowMs)
{
    if (!rpcTokenNeeded(tokens) || request.auth_token().empty())
        return checkClientVersion(tokens, serverVersion, request, reply);

    const int wait = pause.remainingSec(peer, nowMs);
    if (wait) {
        reply->set_result(OstProto::VersionCompatibility::kIncompatible);
        reply->set_auth_failed(true);
        reply->set_notes(QString(
            "Too many wrong tokens from this address: wait %1 s")
                .arg(wait).toStdString());
        reply->set_retry_after_sec(quint32(wait));
        return VersionCheck::Refused;
    }

    const VersionCheck result =
        checkClientVersion(tokens, serverVersion, request, reply);
    if (reply->auth_failed())
        pause.failed(peer, nowMs);
    else
        pause.succeeded(peer);
    return result;
}

// What MyService::checkVersion does with the outcome of the check
inline void applyVersionCheck(VersionCheck result,
                              const OstProto::VersionInfo &request,
                              PbRpcController *controller)
{
    switch (result) {
    case VersionCheck::Accepted:
        controller->EnableNotif(request.client_name() != "python-ostinato");
        break;
    case VersionCheck::Refused:
        controller->TriggerDisconnect();
        break;
    case VersionCheck::Invalid:
        controller->SetFailed(QString("invalid version information"));
        controller->TriggerDisconnect();
        break;
    }
}

#endif
