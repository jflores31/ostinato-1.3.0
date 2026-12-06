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
// the rest of the settings, and they are not saved in sessions. Also the
// tokens of this run, in memory (RpcTokenMemory).

#include <QByteArray>
#include <QHash>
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

// Tokens of this run of the GUI, in memory only (never written to a file):
//   - automatic: the random token the GUI gave to the drone it started
//   - entered: the one typed in the token dialog or with Set Port Group Token
// By "host:port". A port group sends the entered token, else the automatic
// one, else the one remembered in the settings.
class RpcTokenMemory {
public:
    void setAutomatic(const QString &host, quint16 port, const QByteArray &token)
    {
        automatic_.insert(rpcTokenSettingsKey(host, port), token);
    }

    // An empty token removes the entered one
    void setEntered(const QString &host, quint16 port, const QByteArray &token)
    {
        if (token.isEmpty())
            forgetEntered(host, port);
        else
            entered_.insert(rpcTokenSettingsKey(host, port), token);
    }

    void forgetEntered(const QString &host, quint16 port)
    {
        entered_.remove(rpcTokenSettingsKey(host, port));
    }

    bool hasEntered(const QString &host, quint16 port) const
    {
        return entered_.contains(rpcTokenSettingsKey(host, port));
    }

    // The entered token, else the automatic one, else the remembered one in
    // 'settings' (may be nullptr)
    QByteArray token(const QString &host, quint16 port,
                     const QSettings *settings) const
    {
        const QString key = rpcTokenSettingsKey(host, port);
        QByteArray t = entered_.value(key);
        if (t.isEmpty())
            t = automatic_.value(key);
        if (t.isEmpty() && settings)
            t = storedRpcToken(*settings, host, port);
        return t;
    }

    // Is there something to forget: an entered or a remembered token? (The
    // automatic one does not count)
    bool canForget(const QString &host, quint16 port,
                   const QSettings *settings) const
    {
        return hasEntered(host, port)
               || (settings && !storedRpcToken(*settings, host, port).isEmpty());
    }

private:
    QHash<QString, QByteArray> automatic_, entered_;  // by rpcTokenSettingsKey()
};

inline RpcTokenMemory &rpcTokenMemory()
{
    static RpcTokenMemory memory;
    return memory;
}

#endif
