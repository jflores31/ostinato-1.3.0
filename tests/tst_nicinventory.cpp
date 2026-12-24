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
#include <QJsonArray>
#include <QJsonDocument>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>

#ifdef Q_OS_UNIX
#include <unistd.h>
#endif

namespace {

const char *kClassKey = "HKEY_LOCAL_MACHINE\\SYSTEM\\CurrentControlSet\\Control"
                        "\\Class\\{4D36E972-E325-11CE-BFC1-08002bE10318}";

bool writeFile(const QString &path, const QByteArray &data)
{
    QDir().mkpath(QFileInfo(path).path());
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}

QByteArray json(const NicInfo &info)
{
    return QJsonDocument(info.toJson()).toJson(QJsonDocument::Compact);
}

// A link of sysfs; the tests that need one are of Linux only
bool makeLink(const QString &target, const QString &path)
{
#ifdef Q_OS_UNIX
    QDir().mkpath(QFileInfo(path).path());
    return ::symlink(QFile::encodeName(target).constData(),
                     QFile::encodeName(path).constData()) == 0;
#else
    Q_UNUSED(target);
    Q_UNUSED(path);
    return false;
#endif
}

// The class key of the network cards, as an INI file: a physical card, a
// virtual one and one with no data
void makeRegistry(QSettings &netClass)
{
    netClass.setValue("0000/NetCfgInstanceId",
                      "{11111111-2222-3333-4444-555555555555}");
    netClass.setValue("0000/MatchingDeviceId", "PCI\\VEN_10EC&DEV_8168&REV_15");
    netClass.setValue("0000/DriverVersion", "10.50.511.2021");
    netClass.setValue("0000/Ndi/Service", "rt640x64");
    netClass.setValue("0001/NetCfgInstanceId",
                      "{AAAAAAAA-BBBB-CCCC-DDDD-EEEEEEEEEEEE}");
    netClass.setValue("0001/MatchingDeviceId", "ms_loop");
    netClass.setValue("0001/DriverVersion", "10.0.1");
    netClass.setValue("0001/Ndi/Service", "msloop");
    netClass.setValue("0002/DriverVersion", "1.2.3");
}

} // namespace

class TestNicInventory : public QObject
{
    Q_OBJECT

private slots:
    void sysfsFull()
    {
        QTemporaryDir dir;
        const QString net = dir.filePath("net");
        const QString eth0 = net + "/eth0/";
        QVERIFY(writeFile(eth0 + "device/vendor", "0x8086\n"));
        QVERIFY(writeFile(eth0 + "device/device", "0x10FB\n"));
        QVERIFY(writeFile(eth0 + "device/numa_node", "0\n"));
        for (const char *queue : {"tx-0", "tx-1", "tx-2", "rx-0", "rx-1"})
            QVERIFY(QDir().mkpath(eth0 + "queues/" + queue));
#ifdef Q_OS_UNIX
        QVERIFY(makeLink("../../../bus/pci/drivers/ixgbe",
                         eth0 + "device/driver"));
#endif

        const NicInfo info = linuxNicInfo(net, "eth0");
        QCOMPARE(info.vendorId, "0x8086");
        QCOMPARE(info.deviceId, "0x10fb");
        QCOMPARE(info.txQueues, 3);
        QCOMPARE(info.rxQueues, 2);
        QCOMPARE(info.numaNode, 0);
        QByteArray expected = R"({"device_id":"0x10fb","numa_node":0,)"
                              R"("rx_queues":2,"tx_queues":3,)"
                              R"("vendor_id":"0x8086"})";
#ifdef Q_OS_UNIX
        QCOMPARE(info.driver, "ixgbe");
        expected.replace(R"("numa_node")", R"("driver":"ixgbe","numa_node")");
#endif
        QCOMPARE(json(info), expected);
    }

    // of a virtual interface there are only its queues
    void sysfsVirtualNoDevice()
    {
        QTemporaryDir dir;
        QVERIFY(QDir().mkpath(dir.filePath("lo/queues/tx-0")));
        QVERIFY(QDir().mkpath(dir.filePath("lo/queues/rx-0")));
        QCOMPARE(json(linuxNicInfo(dir.path(), "lo")),
                 R"({"rx_queues":1,"tx_queues":1})");
        QCOMPARE(json(linuxNicInfo(dir.path(), "eth9")), "{}");
    }

    void sysfsGarbageValues_data()
    {
        QTest::addColumn<QByteArray>("id");
        QTest::addColumn<QByteArray>("node");
        QTest::newRow("empty") << QByteArray() << QByteArray();
        QTest::newRow("no prefix") << QByteArray("8086") << QByteArray("-1");
        QTest::newRow("no digits") << QByteArray("0x") << QByteArray("abc");
        QTest::newRow("not hex") << QByteArray("0x80zz") << QByteArray("1 2");
        QTest::newRow("9 digits")
            << QByteArray("0x123456789") << QByteArray("-2");
        QTest::newRow("two lines")
            << QByteArray("0x8086\n0x8086\n") << QByteArray("99999999999");
        QTest::newRow("huge")
            << QByteArray("0x" + QByteArray(10000, '1'))
            << QByteArray(10000, '1');
    }

    void sysfsGarbageValues()
    {
        QFETCH(QByteArray, id);
        QFETCH(QByteArray, node);
        QTemporaryDir dir;
        QVERIFY(writeFile(dir.filePath("eth0/device/vendor"), id));
        QVERIFY(writeFile(dir.filePath("eth0/device/device"), id));
        QVERIFY(writeFile(dir.filePath("eth0/device/numa_node"), node));
        QCOMPARE(json(linuxNicInfo(dir.path(), "eth0")), "{}");
    }

    // a name is never a path
    void namesWithAPath_data()
    {
        QTest::addColumn<QString>("name");
        QTest::newRow("empty") << "";
        QTest::newRow("dot") << ".";
        QTest::newRow("dot dot") << "..";
        QTest::newRow("up") << "../net/eth0";
        QTest::newRow("down") << "eth0/../eth0";
        QTest::newRow("backslash") << "..\\net\\eth0";
    }

    void namesWithAPath()
    {
        QFETCH(QString, name);
        QTemporaryDir dir;
        const QString net = dir.filePath("net");
        // something to find for a name that is followed as a path
        for (const char *path : {"device", "net/device", "net/eth0/device"})
            QVERIFY(writeFile(dir.filePath(path) + "/vendor", "0x8086\n"));
        QCOMPARE(json(linuxNicInfo(net, "eth0")),
                 R"({"vendor_id":"0x8086"})");
        QCOMPARE(json(linuxNicInfo(net, name)), "{}");
    }

    void symlinkLoop()
    {
#ifndef Q_OS_UNIX
        QSKIP("Linux only");
#endif
        QTemporaryDir dir;
        QVERIFY(makeLink("device", dir.filePath("eth0/device")));
        QVERIFY(makeLink("queues", dir.filePath("eth0/queues")));
        QCOMPARE(json(linuxNicInfo(dir.path(), "eth0")), "{}");
        QVERIFY(makeLink("eth1", dir.filePath("eth1")));
        QCOMPARE(json(linuxNicInfo(dir.path(), "eth1")), "{}");
    }

    void registryFull()
    {
        QTemporaryDir dir;
        QSettings netClass(dir.filePath("class.ini"), QSettings::IniFormat);
        makeRegistry(netClass);

        // whatever the case of the GUID
        const NicInfo info = windowsNicInfo(netClass,
            "{11111111-2222-3333-4444-555555555555}");
        QCOMPARE(json(info), R"({"device_id":"0x8168","driver":"rt640x64",)"
                             R"("driver_version":"10.50.511.2021",)"
                             R"("vendor_id":"0x10ec"})");
        netClass.setValue("0000/MatchingDeviceId", "pci\\ven_8086&dev_15bc");
        QCOMPARE(windowsNicInfo(netClass,
                     "{11111111-2222-3333-4444-555555555555}").deviceId,
                 "0x15bc");
    }

    void registryVirtual()
    {
        QTemporaryDir dir;
        QSettings netClass(dir.filePath("class.ini"), QSettings::IniFormat);
        makeRegistry(netClass);
        QCOMPARE(json(windowsNicInfo(netClass,
                     "{aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee}")),
                 R"({"driver":"msloop","driver_version":"10.0.1"})");
    }

    void registryNotFound()
    {
        QTemporaryDir dir;
        QSettings netClass(dir.filePath("class.ini"), QSettings::IniFormat);
        makeRegistry(netClass);
        QCOMPARE(json(windowsNicInfo(netClass,
                     "{99999999-0000-0000-0000-000000000000}")), "{}");
        // not the card that has no GUID
        QCOMPARE(json(windowsNicInfo(netClass, "")), "{}");
    }

    // of each interface of this computer; the log gets no names and no values
    void ofThisComputer()
    {
        QStringList ports;
#ifdef Q_OS_WIN
        const QSettings netClass(kClassKey, QSettings::NativeFormat);
        for (const QString &group : netClass.childGroups()) {
            const QString guid =
                netClass.value(group + "/NetCfgInstanceId").toString();
            if (!guid.isEmpty())
                ports << "\\Device\\NPF_" + guid;
        }
        ports << "\\Device\\NPF_Loopback";
        QCOMPARE(json(nicInfo("\\Device\\NPF_Loopback")), "{}");
#else
        ports = QDir("/sys/class/net")
                    .entryList(QDir::Dirs | QDir::NoDotAndDotDot);
#endif
        QVERIFY(!ports.isEmpty());

        int known = 0;
        for (const QString &port : std::as_const(ports)) {
            const QJsonObject info = nicInfo(port).toJson();
            for (const QJsonValue &value : info) {
                QVERIFY((value.isString() && !value.toString().isEmpty())
                        || (value.isDouble() && value.toInt(-1) >= 0)
                        || (value.isArray() && !value.toArray().isEmpty()));
            }
            if (!info.isEmpty()) {
                known++;
                qInfo("known of an interface: %s",
                      qPrintable(info.keys().join(' ')));
            }
        }
        QVERIFY(known > 0);
    }
};

QTEST_GUILESS_MAIN(TestNicInventory)
#include "tst_nicinventory.moc"
