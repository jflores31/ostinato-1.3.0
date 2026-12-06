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

#ifndef _RPC_TOKEN_STORE_H
#define _RPC_TOKEN_STORE_H

// Tokens of the drones the user chose to remember, in the settings of the
// GUI: "RpcTokens/<host>:<port>" = token. They are kept in clear text, like
// the rest of the settings, and they are not saved in sessions.

#include <QByteArray>
#include <QSettings>
#include <QString>

const QString kRpcTokensGroup("RpcTokens");

inline QString rpcTokenSettingsKey(const QString &host, quint16 port)
{
    // Concatenated, not arg(): a zone id such as "fe80::1%3" holds "%3"
    return kRpcTokensGroup + QLatin1Char('/') + host + QLatin1Char(':')
           + QString::number(port);
}

inline QByteArray storedRpcToken(const QSettings &settings, const QString &host,
                                 quint16 port)
{
    return settings.value(rpcTokenSettingsKey(host, port)).toString().toUtf8();
}

// An empty token removes the key
inline void storeRpcToken(QSettings &settings, const QString &host,
                          quint16 port, const QByteArray &token)
{
    if (token.isEmpty())
        settings.remove(rpcTokenSettingsKey(host, port));
    else
        settings.setValue(rpcTokenSettingsKey(host, port),
                          QString::fromUtf8(token));
}

inline void removeRpcToken(QSettings &settings, const QString &host,
                           quint16 port)
{
    settings.remove(rpcTokenSettingsKey(host, port));
}

#endif
