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
#include <QTimer>

bool DroneClient::connectTo(const DroneAddress &address, const DroneAuth &auth,
                            int timeoutMs, QString *error)
{
    channel_ = std::make_unique<PbRpcChannel>(
        address.host, address.port, OstProto::Notification::default_instance());
    stub_ = std::make_unique<OstProto::OstService::Stub>(channel_.get());
    channel_->setTls(auth.tls, auth.pinnedSha256);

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
    info.set_rpc_features(kRpcFeatureCallId | kRpcFeatureCapabilities);
    if (!auth.token.isEmpty())
        info.set_auth_token(auth.token.toStdString());
    OstProto::VersionCompatibility compat;
    if (!call(&OstProto::OstService::Stub::checkVersion, info, &compat,
              error)) {
        if (*error == QLatin1String(kRpcTlsRequiredError))
            errorCode_ = QStringLiteral("tls_required");
        return false;
    }
    if (compat.result() != OstProto::VersionCompatibility::kCompatible) {
        errorCode_ = compat.auth_failed() ? QStringLiteral("auth_failed")
                                          : QStringLiteral("incompatible");
        *error = QString::fromStdString(compat.notes());
        return false;
    }
    features_ = compat.rpc_features() & info.rpc_features();
    return true;
}
