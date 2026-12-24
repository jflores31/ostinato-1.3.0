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

#ifndef _SERVER_NIC_INVENTORY_H
#define _SERVER_NIC_INVENTORY_H

#include <QJsonObject>
#include <QString>
#include <QStringList>

class QSettings;

// What drone knows of a network card, besides its speed and MTU
struct NicInfo
{
    QString vendorId, deviceId, driver, driverVersion, firmware, busInfo;
    int txQueues = -1, rxQueues = -1, numaNode = -1;    // -1: not known
    QStringList offloads;                               // those that are on

    QJsonObject toJson() const;                         // without what is not known
};

// Of an interface in a tree like /sys/class/net: files only
NicInfo linuxNicInfo(const QString &sysfsNetRoot, const QString &ifName);
// Of an adapter in the class key of the network cards of the registry: values
// only
NicInfo windowsNicInfo(QSettings &netClass, const QString &adapterGuid);
// Of a port of this computer
NicInfo nicInfo(const QString &portName);

#endif
