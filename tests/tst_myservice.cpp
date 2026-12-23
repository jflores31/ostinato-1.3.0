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

// MyService called directly, with no RPC and no adapter: the PortManager here
// replaces server/portmanager.cpp, which opens them, and holds two BenchPort
// with ids 0 and 1.

#include "benchport.h"
#include "drone.h"
#include "enginecapabilities.h"
#include "myservice.h"
#include "portmanager.h"
#include "protocolmanager.h"
#include "version.h"

#include <QSysInfo>
#include <QTest>

extern ProtocolManager *OstProtocolManager;

// Only the MAC address hooks of myservice.cpp use Drone. UBSan checks the type
// at their call and so needs its typeinfo: drone.h is moc'ed, and what that moc
// refers to is here.
Drone *drone = nullptr;
MyService *Drone::rpcService() { return nullptr; }
Drone::Drone(QObject *) {}
Drone::~Drone() {}
void Drone::onLastClientDisconnected() {}

PortManager *PortManager::instance_ = nullptr;

PortManager::PortManager()
{
    portList_ << new BenchPort(0) << new BenchPort(1);
}

// ~MyService() deletes the instance: the next service gets new ports
PortManager::~PortManager()
{
    qDeleteAll(portList_);
    instance_ = nullptr;
}

PortManager *PortManager::instance()
{
    if (!instance_)
        instance_ = new PortManager;
    return instance_;
}

namespace {

void nothing() {}

OstProto::PortConfigList portConfig(MyService &service, const QList<uint> &ids)
{
    OstProto::PortIdList request;
    OstProto::PortConfigList response;
    for (uint id : ids)
        request.add_port_id()->set_id(id);
    service.getPortConfig(nullptr, &request, &response,
                          google::protobuf::NewCallback(&nothing));
    return response;
}

struct ModifyResult
{
    OstProto::Ack ack;
    QList<uint> notified;   // port ids of the notification
};

// Sets the user name "tester" on each port
ModifyResult modifyPorts(MyService &service, const QList<uint> &ids)
{
    OstProto::PortConfigList request;
    for (uint id : ids) {
        OstProto::Port *port = request.add_port();
        port->mutable_port_id()->set_id(id);
        port->set_user_name("tester");
    }

    ModifyResult result;
    QObject context;
    QObject::connect(&service, &MyService::notification, &context,
        [&result](int, SharedProtobufMessage data) {
            auto *notification =
                static_cast<OstProto::Notification*>(data.operator->());
            for (const auto &portId : notification->port_id_list().port_id())
                result.notified.append(portId.id());
        });
    service.modifyPort(nullptr, &request, &result.ack,
                       google::protobuf::NewCallback(&nothing));
    return result;
}

// Everything a stream of 1.3.0 can ask of an engine: each length mode, each
// field modifier and every protocol, the signature among them
OstProto::StreamConfigList streamsOf130()
{
    using Core = OstProto::StreamCore;
    OstProto::StreamConfigList list;
    list.mutable_port_id()->set_id(0);
    OstProto::Stream *stream = nullptr;
    for (auto mode : {Core::e_fl_fixed, Core::e_fl_inc, Core::e_fl_dec,
                      Core::e_fl_random, Core::e_fl_imix}) {
        stream = list.add_stream();
        stream->mutable_stream_id()->set_id(quint32(list.stream_size()));
        stream->mutable_core()->set_is_enabled(true);
        stream->mutable_core()->set_len_mode(mode);
    }
    for (int protocol : legacyCapabilities().protocols)
        stream->add_protocol()->mutable_protocol_id()->set_id(
            quint32(protocol));
    for (auto mode : {OstProto::VariableField::kIncrement,
                      OstProto::VariableField::kDecrement,
                      OstProto::VariableField::kRandom})
        stream->mutable_protocol(0)->add_variable_field()->set_mode(mode);
    return list;
}

void addInvalidIdRows()
{
    QTest::addColumn<uint>("id");
    // Negative as an int
    QTest::newRow("0xFFFFFFFF") << 0xFFFFFFFFu;
    QTest::newRow("0x80000000") << 0x80000000u;
    // Past the last port
    QTest::newRow("0x7FFFFFFF") << 0x7FFFFFFFu;
    QTest::newRow("2") << 2u;
}

} // namespace

class TestMyService : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase() { OstProtocolManager = new ProtocolManager(); }

    void getCapabilitiesSkipsInvalidPorts_data() { addInvalidIdRows(); }
    void getCapabilitiesSkipsInvalidPorts()
    {
        QFETCH(uint, id);
        MyService service;
        OstProto::PortIdList request;
        OstProto::PortCapabilitiesList response;
        for (uint port : {0u, id, 1u})
            request.add_port_id()->set_id(port);

        service.getCapabilities(nullptr, &request, &response,
                                google::protobuf::NewCallback(&nothing));

        QCOMPARE(response.port_capabilities_size(), 2);
        for (uint port : {0u, 1u}) {
            QCOMPARE(response.port_capabilities(int(port)).port_id().id(),
                     port);
            QString warning;
            const EngineCapabilities caps =
                portCapabilities(response, port, &warning);
            QVERIFY2(warning.isEmpty(), qPrintable(warning));
            QCOMPARE(caps.engineId, "pcap");
            QCOMPARE(caps.engineVersion, QString(version));
#ifdef Q_OS_WIN
            const QString os = "windows-";
#else
            const QString os = "linux-";
#endif
            QCOMPARE(caps.platforms,
                     QStringList{os + QSysInfo::buildCpuArchitecture()});
            for (int protocol : legacyCapabilities().protocols)
                QVERIFY(caps.protocols.contains(protocol));
            QCOMPARE(validateStreams(caps, streamsOf130()).size(), 0);
        }
    }

    // A manifest is much longer than the id that asks for it
    void getCapabilitiesAnswersEachPortOnce()
    {
        MyService service;
        OstProto::PortIdList request;
        OstProto::PortCapabilitiesList response;
        for (uint port : {1u, 0u, 1u, 1u, 0u})
            request.add_port_id()->set_id(port);

        service.getCapabilities(nullptr, &request, &response,
                                google::protobuf::NewCallback(&nothing));

        QCOMPARE(response.port_capabilities_size(), 2);
        QCOMPARE(response.port_capabilities(0).port_id().id(), 1u);
        QCOMPARE(response.port_capabilities(1).port_id().id(), 0u);
    }

    void getPortConfigSkipsInvalidPorts_data() { addInvalidIdRows(); }
    void getPortConfigSkipsInvalidPorts()
    {
        QFETCH(uint, id);
        MyService service;

        const OstProto::PortConfigList config =
            portConfig(service, {0, id, 1});

        QCOMPARE(config.port_size(), 2);
        QCOMPARE(config.port(0).port_id().id(), 0u);
        QCOMPARE(config.port(1).port_id().id(), 1u);
    }

    void modifyPortRefusesInvalidPorts_data() { addInvalidIdRows(); }
    void modifyPortRefusesInvalidPorts()
    {
        QFETCH(uint, id);
        MyService service;

        // The valid port comes last: it must still be reached
        const ModifyResult result = modifyPorts(service, {id, 0});

        QCOMPARE(result.ack.status(), OstProto::Ack::kRpcError);
        QVERIFY(QString::fromStdString(result.ack.notes())
                    .contains("invalid port"));
        QCOMPARE(result.notified, QList<uint>{0});
        const OstProto::PortConfigList config = portConfig(service, {0});
        QCOMPARE(config.port_size(), 1);
        QCOMPARE(QString::fromStdString(config.port(0).user_name()),
                 QString("tester"));
    }

    void modifyPortAcceptsValidPorts()
    {
        MyService service;

        const ModifyResult result = modifyPorts(service, {0, 1});

        QCOMPARE(result.ack.status(), OstProto::Ack::kRpcSuccess);
        QCOMPARE(result.notified, (QList<uint>{0, 1}));
    }
};

QTEST_GUILESS_MAIN(TestMyService)

#include "tst_myservice.moc"
