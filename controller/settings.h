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

#ifndef _CONTROLLER_SETTINGS_H
#define _CONTROLLER_SETTINGS_H

// controller.ini, and the limits of what arrives from outside

#include <QHostAddress>
#include <QSslConfiguration>
#include <QString>

#include <chrono>
#include <optional>

// What a job may ask and keep
struct JobLimits
{
    int maxRateMbps = 1000;         // on the wire, of each port; 0: no limit
    int maxDurationSec = 3600;      // of a job; 0: no limit
    qint64 maxStorageBytes = 2147483648;    // of the files of the jobs
};

struct Settings
{
    QHostAddress address{QHostAddress::LocalHost};
    quint16 port = 7880;
    std::optional<QSslConfiguration> tls;
    QString folder;     // of the database and the audit logs
    JobLimits jobs;
};

// The defaults for what 'file' does not say, all of them if it is not there.
// Nothing, and why in *error, if it cannot be used
std::optional<Settings> readSettings(const QString &file, QString *error);

// 0: no limit
struct Limits
{
    quint32 connections = 64;
    quint32 connectionsPerAddress = 16;
    quint32 requestsPerSecond = 50;     // of each address
    qint64 body = 4 * 1024 * 1024;
    qint64 headers = 16 * 1024;
    qint64 url = 8 * 1024;
    std::chrono::milliseconds request{30000};   // from its first byte to its end
    std::chrono::seconds idle{15};              // between two requests
    std::chrono::milliseconds handshake{5000};  // of TLS
    // Of each key, for checking scenarios; it comes back at a fifth of the time
    // that passes. 0 is none, not no limit
    std::chrono::milliseconds checkCredit{1000};
};

// The limits of a Controller that listens on 'address'
Limits limitsFor(const QHostAddress &address);

// Why the user 'uid' of Linux may not run the Controller, if it may not
std::optional<QString> rootRefused(unsigned int uid);

#endif
