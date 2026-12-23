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

#ifndef _RPC_TLS_STORE_H
#define _RPC_TLS_STORE_H

// The TLS of the RPC, per drone, in the settings of the GUI (as the tokens of
// rpctokenstore.h, and not saved in sessions either):
//   "RpcTls/<host>:<port>" = true: the port group uses TLS
//   "RpcCertificates/<host>:<port>" = the SHA-256 fingerprint of the
//        certificate of that drone that the user trusted

#include <QByteArray>
#include <QSettings>
#include <QString>

const QString kRpcTlsGroup("RpcTls");
const QString kRpcCertificatesGroup("RpcCertificates");

inline QString rpcTlsSettingsKey(const QString &host, quint16 port)
{
    // Concatenated, not arg(): a zone id such as "fe80::1%3" holds "%3"
    return kRpcTlsGroup + QLatin1Char('/') + host + QLatin1Char(':')
           + QString::number(port);
}

inline QString rpcCertificateSettingsKey(const QString &host, quint16 port)
{
    return kRpcCertificatesGroup + QLatin1Char('/') + host + QLatin1Char(':')
           + QString::number(port);
}

inline bool storedUseRpcTls(const QSettings &settings, const QString &host,
                            quint16 port)
{
    return settings.value(rpcTlsSettingsKey(host, port), false).toBool();
}

// false removes the key
inline void storeUseRpcTls(QSettings &settings, const QString &host,
                           quint16 port, bool on)
{
    if (on)
        settings.setValue(rpcTlsSettingsKey(host, port), true);
    else
        settings.remove(rpcTlsSettingsKey(host, port));
}

// Empty if none
inline QByteArray pinnedRpcCertificate(const QSettings &settings,
                                       const QString &host, quint16 port)
{
    return settings.value(rpcCertificateSettingsKey(host, port))
        .toString().toLatin1();
}

inline void pinRpcCertificate(QSettings &settings, const QString &host,
                              quint16 port, const QByteArray &fingerprint)
{
    settings.setValue(rpcCertificateSettingsKey(host, port),
                      QString::fromLatin1(fingerprint));
}

inline void forgetRpcCertificate(QSettings &settings, const QString &host,
                                 quint16 port)
{
    settings.remove(rpcCertificateSettingsKey(host, port));
}

#endif
