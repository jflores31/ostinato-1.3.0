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

// The limits of the device groups of a port (server/devicemanager.*): what a
// client asks for is refused before any device is made or removed

#include "benchport.h"
#include "devicemanager.h"
#include "emulproto.pb.h"
#include "packetbuffer.h"
#include "protocolmanager.h"

#include <QLoggingCategory>
#include <QTest>

extern ProtocolManager *OstProtocolManager;

namespace {

const char *kTooManyDevices = "more than 65536 devices on the port";

// A group of 'devices' devices for each of the vlan ids of its tags, whose
// counts are 'vlans', outer to inner; with its own MAC addresses
OstProto::DeviceGroup group(uint id, quint32 devices,
                            const QList<quint32> &vlans = {})
{
    OstProto::DeviceGroup config;
    config.mutable_device_group_id()->set_id(id);
    config.set_device_count(devices);
    config.MutableExtension(OstEmul::mac)->set_address(quint64(id) << 32);
    for (quint32 count : vlans)
        config.mutable_encap()->MutableExtension(OstEmul::vlan)
            ->add_stack()->set_count(count);
    return config;
}

bool add(DeviceManager *manager, uint id, QString *error = nullptr)
{
    QString why;
    const bool added = manager->addDeviceGroup(id, &why);
    if (error)
        *error = why;
    return added;
}

bool modify(DeviceManager *manager, const OstProto::DeviceGroup &config,
            QString *error = nullptr)
{
    QString why;
    const bool modified = manager->modifyDeviceGroup(&config, &why);
    if (error)
        *error = why;
    return modified;
}

// The MAC of the device that sends an IPv4 packet from 'ip', with a tag if
// 'vlan' is not 0; 0 if there is none
quint64 originMac(DeviceManager *manager, quint32 ip, quint16 vlan = 0)
{
    QByteArray frame(12, 0);
    if (vlan)
        frame += QByteArray::fromHex("8100") + char(vlan >> 8) + char(vlan);
    frame += QByteArray::fromHex("08004500") + QByteArray(10, 0);
    for (int shift : {24, 16, 8, 0})
        frame += char(ip >> shift);
    frame += QByteArray(4, 0);
    PacketBuffer packet(reinterpret_cast<const uchar *>(frame.constData()),
                        int(frame.size()));
    return manager->deviceMacAddress(&packet);
}

} // namespace

class TestDeviceManager : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        // one line per device otherwise
        QLoggingCategory::setFilterRules("default.debug=false");
        OstProtocolManager = new ProtocolManager();
    }

    void deviceLimit_data()
    {
        QTest::addColumn<quint32>("devices");
        QTest::addColumn<QList<quint32>>("vlans");
        QTest::addColumn<QString>("expected"); // the error; empty: accepted

        const QString tooMany = kTooManyDevices;
        QTest::newRow("65536 devices") << 65536u << QList<quint32>() << "";
        QTest::newRow("65536 with vlans")
            << 256u << QList<quint32>{16, 16} << "";
        QTest::newRow("one more") << 65537u << QList<quint32>() << tooMany;
        QTest::newRow("4294967295 devices")
            << 4294967295u << QList<quint32>() << tooMany;
        QTest::newRow("4 tags of 65536")
            << 1u << QList<quint32>{65536, 65536, 65536, 65536} << tooMany;
        QTest::newRow("2 tags of 65536 and 4294967295 devices")
            << 4294967295u << QList<quint32>{65536, 65536} << tooMany;
        QTest::newRow("5 tags") << 1u << QList<quint32>{1, 1, 1, 1, 1}
                                << "more than 4 VLAN tags";
    }

    void deviceLimit()
    {
        QFETCH(quint32, devices);
        QFETCH(QList<quint32>, vlans);
        QFETCH(QString, expected);
        BenchPort port;
        DeviceManager *manager = port.deviceManager();
        QVERIFY(add(manager, 1));

        QString error;
        QCOMPARE(modify(manager, group(1, devices, vlans), &error),
                 expected.isEmpty());
        QCOMPARE(error, expected);
        // A refused group keeps its one device
        QCOMPARE(manager->deviceCount(), expected.isEmpty() ? 65536 : 1);
    }

    void refusedChangeKeepsTheDevices()
    {
        BenchPort port;
        DeviceManager *manager = port.deviceManager();
        QVERIFY(add(manager, 1));
        QVERIFY(modify(manager, group(1, 100)));
        QCOMPARE(manager->deviceCount(), 100);

        QString error;
        QVERIFY(!modify(manager, group(1, 70000), &error));
        QCOMPARE(error, QString(kTooManyDevices));
        QCOMPARE(manager->deviceCount(), 100);
        QCOMPARE(manager->deviceGroup(1)->device_count(), quint32(100));

        QVERIFY(!modify(manager, group(2, 1), &error));
        QCOMPARE(error, QString("device group not found"));
        QVERIFY(!add(manager, 1, &error));
        QCOMPARE(error, QString("device group already exists"));
    }

    void limitIsPerPort()
    {
        BenchPort port;
        DeviceManager *manager = port.deviceManager();
        QVERIFY(add(manager, 1));
        QVERIFY(add(manager, 2));
        QVERIFY(modify(manager, group(1, 40000)));
        QVERIFY(!modify(manager, group(2, 40000)));
        QCOMPARE(manager->deviceCount(), 40001);

        QVERIFY(modify(manager, group(1, 20000)));
        QVERIFY(modify(manager, group(2, 40000)));
        QCOMPARE(manager->deviceCount(), 60000);

        QVERIFY(!modify(manager, group(1, 40000)));
        QVERIFY(manager->deleteDeviceGroup(2));
        QVERIFY(modify(manager, group(1, 65536)));
        QCOMPARE(manager->deviceCount(), 65536);

        // Full: no room for the one device of a new group
        QString error;
        QVERIFY(!add(manager, 3, &error));
        QCOMPARE(error, QString(kTooManyDevices));
        QCOMPARE(manager->deviceGroupCount(), 1);

        // Another port has its own limit
        BenchPort other(1);
        QVERIFY(add(other.deviceManager(), 1));
    }

    void groupLimit()
    {
        BenchPort port;
        DeviceManager *manager = port.deviceManager();
        for (int id = 0; id < DeviceManager::kMaxDeviceGroupsPerPort; id++)
            QVERIFY(add(manager, uint(id)));

        QString error;
        QVERIFY(!add(manager, 4096, &error));
        QCOMPARE(error, QString("more than 4096 device groups on the port"));
        QCOMPARE(manager->deviceGroupCount(), 4096);
    }

    // Groups with the same vlan tags, or none, share the list of who gets a
    // broadcast: a change in one leaves the devices of the others in it
    void changesLeaveTheOtherGroups()
    {
        BenchPort port;
        DeviceManager *manager = port.deviceManager();
        const auto withIp = [](OstProto::DeviceGroup config, quint32 ip) {
            config.MutableExtension(OstEmul::ip4)->set_address(ip);
            return config;
        };
        for (uint id = 1; id <= 5; id++)
            QVERIFY(add(manager, id));
        QVERIFY(modify(manager, withIp(group(1, 3), 0x0a000100)));
        QVERIFY(modify(manager, withIp(group(2, 3), 0x0a000200)));
        for (uint id : {3, 4, 5}) { // vlans 99 to 101, with the IPs of group 2
            OstProto::DeviceGroup config = withIp(group(id, 3, {1}), 0x0a000200);
            config.mutable_encap()->MutableExtension(OstEmul::vlan)
                ->mutable_stack(0)->set_vlan_tag(96 + id);
            QVERIFY(modify(manager, config));
        }

        const auto checkOthers = [&] {
            for (quint32 i = 0; i < 3; i++) {
                const quint32 ip = 0x0a000200 + i;
                QCOMPARE(originMac(manager, ip), (quint64(2) << 32) + i);
                QCOMPARE(originMac(manager, ip, 100), (quint64(4) << 32) + i);
            }
        };
        checkOthers();
        QCOMPARE(originMac(manager, 0x0a000102), (quint64(1) << 32) + 2);

        QVERIFY(modify(manager, withIp(group(1, 2), 0x0a000100)));
        checkOthers();
        QCOMPARE(originMac(manager, 0x0a000101), (quint64(1) << 32) + 1);
        QCOMPARE(originMac(manager, 0x0a000102), quint64(0));

        QVERIFY(manager->deleteDeviceGroup(1));
        checkOthers();
        QCOMPARE(originMac(manager, 0x0a000100), quint64(0));
        QCOMPARE(originMac(manager, 0x0a000200, 102), quint64(0));
    }

    // The products of the other counts do not fit in an int
    void zeroVlanCountIsNoDevice_data()
    {
        QTest::addColumn<quint32>("devices");
        QTest::addColumn<QList<quint32>>("vlans");
        QTest::newRow("outer 0") << 1u << QList<quint32>{0, 65536, 65536};
        QTest::newRow("inner 0") << 1u << QList<quint32>{65536, 65536, 0};
        QTest::newRow("no device")
            << 0u << QList<quint32>{65536, 65536, 65536, 65536};
    }

    void zeroVlanCountIsNoDevice()
    {
        QFETCH(quint32, devices);
        QFETCH(QList<quint32>, vlans);
        BenchPort port;
        DeviceManager *manager = port.deviceManager();
        QVERIFY(add(manager, 1));
        QVERIFY(modify(manager, group(1, devices, vlans)));
        QCOMPARE(manager->deviceCount(), 0);
        QVERIFY(manager->deleteDeviceGroup(1));
        QCOMPARE(manager->deviceCount(), 0);
    }
};

QTEST_GUILESS_MAIN(TestDeviceManager)
#include "tst_devicemanager.moc"
