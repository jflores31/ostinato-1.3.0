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

#include "settings.h"

#include "rpctls.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QStandardPaths>

namespace {

bool readAddress(const QString &text, QHostAddress *address)
{
    // Qt reads "127.1" as 127.0.0.1
    return address->setAddress(text)
        && (address->protocol() != QAbstractSocket::IPv4Protocol
            || text.count('.') == 3);
}

} // namespace

std::optional<Settings> readSettings(const QString &file, QString *error)
{
    const auto refused = [&file, error](const QString &why) {
        *error = QDir::toNativeSeparators(file) + ": " + why;
        return std::nullopt;
    };
    const QFileInfo info(file);
    if (info.exists() && !QFile(file).open(QIODevice::ReadOnly))
        return refused("the file cannot be read");

    const QSettings ini(file, QSettings::IniFormat);
    // allKeys() reads every section: status() only tells about those read
    const QStringList keys = ini.allKeys();
    if (ini.status() != QSettings::NoError)
        return refused(ini.status() == QSettings::AccessError
                           ? "the file cannot be read"
                           : "not a valid ini file");

    // A relative path is relative to the folder of the settings file
    const auto path = [&info](const QString &text) {
        return QDir(info.absolutePath()).absoluteFilePath(text);
    };
    Settings settings;
    for (const QString &key : keys) {
        // A value with commas is a list: no setting takes one
        const QVariant value = ini.value(key);
        const QString text = value.typeId() == QMetaType::QString
                                 ? value.toString() : QString();
        if (key == "Server/Address") {
            if (!readAddress(text, &settings.address))
                return refused(key + " must be an IP address");
        } else if (key == "Server/Port") {
            bool ok;
            const uint port = text.toUInt(&ok);
            if (!ok || port < 1 || port > 65535)
                return refused(key + " must be a port, 1 to 65535");
            settings.port = quint16(port);
        } else if (key == "Server/TlsCertificate") {
            QSslConfiguration configuration;
            QString problem = "must be a file";
            if (text.isEmpty()
                    || !loadRpcTlsCertificate(path(text), &configuration,
                                              &problem))
                return refused(key + ": " + problem);
            settings.tls = configuration;
        } else if (key == "Storage/Folder") {
            if (text.isEmpty())
                return refused(key + " must be a folder");
            settings.folder = path(text);
        } else if (key == "Limits/MaxRate" || key == "Limits/MaxDuration") {
            // No more than timeout_sec takes; 0: no limit
            bool ok;
            const uint number = text.toUInt(&ok);
            if (!ok || number > 1000000)
                return refused(key + " must be a whole number, 0 to 1000000");
            (key == "Limits/MaxRate" ? settings.jobs.maxRateMbps
                                     : settings.jobs.maxDurationSec) =
                int(number);
        } else if (key == "Storage/MaxBytes") {
            bool ok;
            const qint64 bytes = text.toLongLong(&ok);
            if (!ok || bytes < 1)
                return refused(key + " must be a whole number of bytes, at "
                               "least 1");
            settings.jobs.maxStorageBytes = bytes;
        } else {
            return refused(key + " is not a setting the Controller knows: "
                           "check the spelling and the case");
        }
    }

    if (!settings.address.isLoopback() && !settings.tls)
        return refused("Server/TlsCertificate is needed: Server/Address is "
                       "not an address of this computer");
    if (settings.folder.isEmpty())
        settings.folder = QStandardPaths::writableLocation(
            QStandardPaths::AppLocalDataLocation);
    if (settings.folder.isEmpty())
        return refused("there is no folder for the data: set Storage/Folder");
    return settings;
}

Limits limitsFor(const QHostAddress &address)
{
    Limits limits;
    // On this computer every program, and what comes through a proxy on it,
    // has the same address: a limit for each one would shut the others out
    if (address.isLoopback()) {
        limits.connectionsPerAddress = 0;
        limits.requestsPerSecond = 0;
    }
    return limits;
}

std::optional<QString> rootRefused(unsigned int uid)
{
    if (uid)
        return std::nullopt;
    return QStringLiteral("it does not run as root: run it as an ordinary "
                          "user");
}
