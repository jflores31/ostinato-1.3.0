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

#include "nicinventory.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QRegularExpression>
#include <QSettings>

#ifdef Q_OS_LINUX
#include <QScopeGuard>

#include <linux/ethtool.h>
#include <linux/sockios.h>
#include <net/if.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cstring>
#endif

namespace {

// Trimmed; empty if it cannot be read
QString fileText(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QString::fromLatin1(file.read(4096)).trimmed();
}

// A PCI identifier of sysfs ("0x8086"), in lower case
QString hexId(const QString &text)
{
    static const QRegularExpression id(QStringLiteral("^0x[0-9a-fA-F]{1,8}$"));
    return id.match(text).hasMatch() ? text.toLower() : QString();
}

#ifdef Q_OS_LINUX
// A field of struct ethtool_drvinfo, which may fill it with no end
template <size_t N> QString driverText(const char (&field)[N])
{
    const QString text =
        QString::fromLatin1(field, qsizetype(strnlen(field, N))).trimmed();
    return text == "N/A" ? QString() : text;
}

// What only the driver tells: reads, that need no privilege
void askDriver(const QByteArray &name, NicInfo &info)
{
    if (name.size() >= IFNAMSIZ)
        return;
    const int fd = ::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return;
    const auto closed = qScopeGuard([fd] { ::close(fd); });

    struct ifreq request = {};
    std::memcpy(request.ifr_name, name.constData(), size_t(name.size()));
    const auto ask = [fd, &request](void *data) {
        request.ifr_data = static_cast<char *>(data);
        return ::ioctl(fd, SIOCETHTOOL, &request) == 0;
    };

    struct ethtool_drvinfo driver = {};
    driver.cmd = ETHTOOL_GDRVINFO;
    if (ask(&driver)) {
        info.driverVersion = driverText(driver.version);
        info.firmware = driverText(driver.fw_version);
        info.busInfo = driverText(driver.bus_info);
    }

    static const struct { __u32 command; const char *name; } kOffloads[] = {
        {ETHTOOL_GTXCSUM, "tx_checksum"}, {ETHTOOL_GRXCSUM, "rx_checksum"},
        {ETHTOOL_GTSO, "tso"}, {ETHTOOL_GGSO, "gso"}, {ETHTOOL_GGRO, "gro"}};
    for (const auto &offload : kOffloads) {
        struct ethtool_value value = {offload.command, 0};
        if (ask(&value) && value.data)
            info.offloads.append(offload.name);
    }
}
#endif

} // namespace

QJsonObject NicInfo::toJson() const
{
    QJsonObject json;
    const auto text = [&json](const char *key, const QString &value) {
        if (!value.isEmpty())
            json.insert(key, value);
    };
    const auto number = [&json](const char *key, int value) {
        if (value >= 0)
            json.insert(key, value);
    };
    text("vendor_id", vendorId);
    text("device_id", deviceId);
    text("driver", driver);
    text("driver_version", driverVersion);
    text("firmware", firmware);
    text("bus_info", busInfo);
    number("tx_queues", txQueues);
    number("rx_queues", rxQueues);
    number("numa_node", numaNode);
    if (!offloads.isEmpty())
        json.insert("offloads", QJsonArray::fromStringList(offloads));
    return json;
}

NicInfo linuxNicInfo(const QString &sysfsNetRoot, const QString &ifName)
{
    NicInfo info;
    // a name, never a path
    if (ifName.isEmpty() || ifName == "." || ifName == ".."
            || ifName.contains('/') || ifName.contains('\\'))
        return info;

    const QString dir = sysfsNetRoot + '/' + ifName;
    info.vendorId = hexId(fileText(dir + "/device/vendor"));
    info.deviceId = hexId(fileText(dir + "/device/device"));
    info.driver =
        QFileInfo(QFileInfo(dir + "/device/driver").symLinkTarget()).fileName();

    const QDir queues(dir + "/queues");
    const auto count = [&queues](const char *pattern) {
        const qsizetype n = queues.entryList({pattern},
            QDir::Dirs | QDir::NoDotAndDotDot).size();
        return n ? int(n) : -1;
    };
    info.txQueues = count("tx-*");
    info.rxQueues = count("rx-*");

    bool ok = false;
    const int node = fileText(dir + "/device/numa_node").toInt(&ok);
    if (ok && node >= 0)
        info.numaNode = node;
    return info;
}

NicInfo windowsNicInfo(QSettings &netClass, const QString &adapterGuid)
{
    NicInfo info;
    if (adapterGuid.isEmpty())
        return info;

    const QStringList adapters = netClass.childGroups();
    for (const QString &adapter : adapters) {
        const auto value = [&netClass, &adapter](const char *name) {
            return netClass.value(adapter + '/' + name).toString();
        };
        if (value("NetCfgInstanceId").compare(adapterGuid, Qt::CaseInsensitive))
            continue;

        static const QRegularExpression pci(
            QStringLiteral("VEN_([0-9A-F]{4})&DEV_([0-9A-F]{4})"),
            QRegularExpression::CaseInsensitiveOption);
        const QRegularExpressionMatch ids = pci.match(value("MatchingDeviceId"));
        if (ids.hasMatch()) {
            info.vendorId = "0x" + ids.captured(1).toLower();
            info.deviceId = "0x" + ids.captured(2).toLower();
        }
        info.driver = value("Ndi/Service");
        info.driverVersion = value("DriverVersion");
        break;
    }
    return info;
}

NicInfo nicInfo(const QString &portName)
{
#if defined(Q_OS_LINUX)
    NicInfo info = linuxNicInfo("/sys/class/net", portName);
    askDriver(QFile::encodeName(portName), info);
    return info;
#elif defined(Q_OS_WIN)
    // \Device\NPF_{GUID}; the loopback adapter has no GUID
    static const QRegularExpression guid(
        QStringLiteral("NPF_(\\{[0-9A-Fa-f-]+\\})$"));
    QSettings netClass(QStringLiteral(
        "HKEY_LOCAL_MACHINE\\SYSTEM\\CurrentControlSet\\Control\\Class\\"
        "{4D36E972-E325-11CE-BFC1-08002bE10318}"), QSettings::NativeFormat);
    return windowsNicInfo(netClass, guid.match(portName).captured(1));
#else
    Q_UNUSED(portName);
    return {};
#endif
}
