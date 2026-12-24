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
#include "devicemanager.h"
#include "drone.h"
#include "emulproto.pb.h"
#include "enginecapabilities.h"
#include "mac.pb.h"
#include "myservice.h"
#include "pcapbackend.h"
#include "portmanager.h"
#include "protocolmanager.h"
#include "streamtiming.h"
#include "version.h"

#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QScopeGuard>
#include <QSysInfo>
#include <QTest>
#include <QTimeZone>

#include <algorithm>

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

namespace {

// What the next PortManager says a dead drone left running
int interruptedCount = 30;

// A BenchPort named as an interface of this computer, for its nics entry
struct NamedPort : BenchPort
{
    NamedPort(int id, const char *name) : BenchPort(id)
    {
        data_.set_name(name);
    }
};

} // namespace

PortManager::PortManager()
{
    portList_ << new BenchPort(0) << new NamedPort(1, "lo");
    for (AbstractPort *port : std::as_const(portList_))
        backendList_ << new PcapBackend(port);

    // what the start of drone would have found, for agent_json
    excluded_ = {{"docker0", "", "filtered"},
                 {"eth9", "a card", "cannot_be_opened"}};
    problems_ = {"No TRex ports: Engines/TRex/Server is not a host name"};
    const QStringList programs{R"(C:\Users\ana\trex\python.exe)",
        "C:/Users/ana/MoonGen/moongen", "/home/ana/bin/python3"};
    const QDateTime at(QDate(2026, 12, 23), QTime(22, 40), QTimeZone::UTC);
    for (int i = 0; i < interruptedCount; i++) {
        if (i == 0)
            interrupted_.append(InterruptedJob());  // a damaged record
        else
            interrupted_.append({"trex:0", programs.at((i - 1) % 3), at});
    }
}

// ~MyService() deletes the instance: the next service gets new ports
PortManager::~PortManager()
{
    qDeleteAll(backendList_);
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

OstProto::StreamStatsList streamStats(MyService &service, uint port,
                                      const QList<uint> &guids = {})
{
    OstProto::StreamGuidList request;
    request.mutable_port_id_list()->add_port_id()->set_id(port);
    for (uint guid : guids)
        request.add_stream_guid()->set_id(guid);
    OstProto::StreamStatsList response;
    service.getStreamStats(nullptr, &request, &response,
                           google::protobuf::NewCallback(&nothing));
    return response;
}

// The element of `guid`, or nullptr
const OstProto::StreamStats *ofGuid(const OstProto::StreamStatsList &list,
                                    uint guid)
{
    for (const OstProto::StreamStats &s : list.stream_stats())
        if (s.stream_guid().id() == guid)
            return &s;
    return nullptr;
}

void clearStreamStats(MyService &service, uint port,
                      const QList<uint> &guids)
{
    OstProto::StreamGuidList request;
    request.mutable_port_id_list()->add_port_id()->set_id(port);
    for (uint guid : guids)
        request.add_stream_guid()->set_id(guid);
    OstProto::Ack ack;
    service.clearStreamStats(nullptr, &request, &ack,
                             google::protobuf::NewCallback(&nothing));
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

BenchPort *benchPort(int id)
{
    return static_cast<BenchPort*>(PortManager::instance()->port(id));
}

// What the RX thread of a port counts of `guid`: one packet for each number,
// or `packets` with no number
void receive(uint port, uint guid, const QList<quint32> &numbers,
             int packets = 0)
{
    BenchPort *bench = benchPort(port);
    bench->pendingRx[guid].rx_pkts += quint64(numbers.size() + packets);
    for (quint32 seq : numbers)
        bench->rxSequences.add(guid, 0, seq, 1);
}

// 'count' latency samples of `guid`, of 1, 2, ... us, from txPort to rxPort
void timePackets(uint txPort, uint rxPort, uint guid, int count)
{
    StreamTiming *timing = StreamTiming::instance();
    for (int i = 0; i < count; i++) {
        const uint ttagId = txPort << 8 | uint(i);
        struct timespec sent = {100 + i, 0};
        struct timespec received = {100 + i, long(i + 1) * 1000};
        timing->recordTxTime(txPort, guid, ttagId, sent);
        timing->recordRxTime(rxPort, guid, ttagId, received);
    }
}

// Gives the port an enabled stream of one 64 byte packet, with stream id 1; with
// a MAC mode, a mac protocol whose address has to be resolved
void addStream(MyService &service, uint port,
               const OstProto::Mac *mac = nullptr)
{
    OstProto::StreamIdList ids;
    ids.mutable_port_id()->set_id(port);
    ids.add_stream_id()->set_id(1);
    OstProto::StreamConfigList streams;
    streams.mutable_port_id()->set_id(port);
    OstProto::Stream *stream = streams.add_stream();
    stream->mutable_stream_id()->set_id(1);
    stream->mutable_core()->set_is_enabled(true);
    if (mac) {
        OstProto::Protocol *protocol = stream->add_protocol();
        protocol->mutable_protocol_id()->set_id(
            OstProto::Protocol::kMacFieldNumber);
        protocol->MutableExtension(OstProto::mac)->CopyFrom(*mac);
    }
    OstProto::Ack ack;
    service.addStream(nullptr, &ids, &ack,
                      google::protobuf::NewCallback(&nothing));
    service.modifyStream(nullptr, &streams, &ack,
                         google::protobuf::NewCallback(&nothing));
}

// Port 0, interleaved, gets one stream of 64 bytes at each packet rate
void addRatedStreams(MyService &service, const QList<double> &rates)
{
    OstProto::StreamIdList ids;
    ids.mutable_port_id()->set_id(0);
    OstProto::StreamConfigList streams;
    streams.mutable_port_id()->set_id(0);
    for (double rate : rates) {
        const uint id = uint(streams.stream_size() + 1);
        ids.add_stream_id()->set_id(id);
        OstProto::Stream *stream = streams.add_stream();
        stream->mutable_stream_id()->set_id(id);
        stream->mutable_core()->set_is_enabled(true);
        stream->mutable_core()->set_ordinal(id);
        stream->mutable_control()->set_packets_per_sec(rate);
    }
    OstProto::Ack ack;
    service.addStream(nullptr, &ids, &ack,
                      google::protobuf::NewCallback(&nothing));
    service.modifyStream(nullptr, &streams, &ack,
                         google::protobuf::NewCallback(&nothing));
    OstProto::PortConfigList config;
    OstProto::Port *port = config.add_port();
    port->mutable_port_id()->set_id(0);
    port->set_transmit_mode(OstProto::kInterleavedTransmit);
    service.modifyPort(nullptr, &config, &ack,
                       google::protobuf::NewCallback(&nothing));
}

OstProto::Ack setExactRates(MyService &service, bool on)
{
    OstProto::PortConfigList config;
    OstProto::Port *port = config.add_port();
    port->mutable_port_id()->set_id(0);
    port->set_exact_interleaved_rates(on);
    OstProto::Ack ack;
    service.modifyPort(nullptr, &config, &ack,
                       google::protobuf::NewCallback(&nothing));
    return ack;
}

OstProto::Ack startTransmit(MyService &service, const QList<uint> &ports)
{
    OstProto::PortIdList request;
    for (uint port : ports)
        request.add_port_id()->set_id(port);
    OstProto::Ack ack;
    service.startTransmit(nullptr, &request, &ack,
                          google::protobuf::NewCallback(&nothing));
    return ack;
}

OstProto::Ack startTransmit(MyService &service, uint port)
{
    return startTransmit(service, QList<uint>{port});
}

OstProto::PortCapabilitiesList portCapabilitiesOf(MyService &service,
                                                  const QList<uint> &ports)
{
    OstProto::PortIdList request;
    for (uint port : ports)
        request.add_port_id()->set_id(port);
    OstProto::PortCapabilitiesList response;
    service.getCapabilities(nullptr, &request, &response,
                            google::protobuf::NewCallback(&nothing));
    return response;
}

QJsonObject agentOf(MyService &service)
{
    return QJsonDocument::fromJson(QByteArray::fromStdString(
        portCapabilitiesOf(service, {}).agent_json())).object();
}

// Whether a string of the document, at any depth, is 'text'
bool hasValue(const QJsonValue &value, const QString &text)
{
    if (value.isString())
        return value.toString().compare(text, Qt::CaseInsensitive) == 0;
    const QJsonArray array = value.toArray();
    const QJsonObject object = value.toObject();
    return std::any_of(array.begin(), array.end(), [&](const QJsonValue &item) {
               return hasValue(item, text);
           })
        || std::any_of(object.begin(), object.end(),
                       [&](const QJsonValue &item) {
                           return hasValue(item, text);
                       });
}

// What the request of addDeviceGroup answers for the groups 'ids' of port 0
OstProto::Ack addGroups(MyService &service, const QList<uint> &ids)
{
    OstProto::DeviceGroupIdList request;
    request.mutable_port_id()->set_id(0);
    for (uint id : ids)
        request.add_device_group_id()->set_id(id);
    OstProto::Ack ack;
    service.addDeviceGroup(nullptr, &request, &ack,
                           google::protobuf::NewCallback(&nothing));
    return ack;
}

// A group of 'devices' devices, with its own MAC addresses
void addConfig(OstProto::DeviceGroupConfigList &request, uint id,
               quint32 devices)
{
    OstProto::DeviceGroup *group = request.add_device_group();
    group->mutable_device_group_id()->set_id(id);
    group->set_device_count(devices);
    group->MutableExtension(OstEmul::mac)->set_address(quint64(id) << 32);
}

OstProto::Ack modifyGroups(MyService &service,
                           const OstProto::DeviceGroupConfigList &request)
{
    OstProto::Ack ack;
    service.modifyDeviceGroup(nullptr, &request, &ack,
                              google::protobuf::NewCallback(&nothing));
    return ack;
}

OstProto::PortStats portStats(MyService &service, uint port)
{
    OstProto::PortIdList request;
    request.add_port_id()->set_id(port);
    OstProto::PortStatsList response;
    service.getStats(nullptr, &request, &response,
                     google::protobuf::NewCallback(&nothing));
    return response.port_stats(0);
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

    void agentOnlyWithoutPorts()
    {
        {
            MyService service;
            for (const QList<uint> &ports :
                    {QList<uint>{0}, QList<uint>{0, 1}, QList<uint>{9}})
                QVERIFY(!portCapabilitiesOf(service, ports).has_agent_json());

            const auto response = portCapabilitiesOf(service, {});
            QVERIFY(response.has_agent_json());
            QCOMPARE(response.port_capabilities_size(), 0);
            const QJsonObject agent = agentOf(service);
            QCOMPARE(agent.keys(), QStringList({"arch", "drone_revision",
                "drone_version", "engines", "excluded_ports",
                "interrupted_jobs", "interrupted_jobs_omitted", "kernel",
                "nics", "os", "problems"}));
            QCOMPARE(agent.value("drone_version").toString(),
                     QString(version));
            QCOMPARE(agent.value("drone_revision").toString(),
                     QString(revision));
            QCOMPARE(agent.value("os").toString(),
                     QSysInfo::prettyProductName());
            QCOMPARE(agent.value("kernel").toString(),
                     QSysInfo::kernelVersion());
            QCOMPARE(agent.value("arch").toString(),
                     QSysInfo::currentCpuArchitecture());
            QCOMPARE(agent.value("engines").toArray(),
                     (QJsonArray{QJsonObject{{"engine_id", "pcap"},
                         {"engine_version", version},
                         {"ports", QJsonArray{0, 1}}}}));
            QCOMPARE(agent.value("excluded_ports").toArray(), (QJsonArray{
                QJsonObject{{"name", "docker0"}, {"description", ""},
                            {"reason", "filtered"}},
                QJsonObject{{"name", "eth9"}, {"description", "a card"},
                            {"reason", "cannot_be_opened"}}}));
            QCOMPARE(agent.value("problems").toArray(), (QJsonArray{
                "No TRex ports: Engines/TRex/Server is not a host name"}));
            // a port that nothing is known of is left out
            const QJsonArray nics = agent.value("nics").toArray();
#ifdef Q_OS_LINUX
            QCOMPARE(nics.size(), 1);
            QCOMPARE(nics.at(0).toObject().value("port_id").toInt(-1), 1);
            QCOMPARE(nics.at(0).toObject().value("tx_queues").toInt(), 1);
#else
            QCOMPARE(nics, QJsonArray());
#endif
        }

        // none left out: no count of them; the lists are there even empty
        const auto restore = qScopeGuard([] { interruptedCount = 30; });
        for (int count : {0, 20}) {
            interruptedCount = count;
            MyService service;
            const QJsonObject agent = agentOf(service);
            QVERIFY(agent.value("interrupted_jobs").isArray());
            QCOMPARE(agent.value("interrupted_jobs").toArray().size(), count);
            QVERIFY(!agent.contains("interrupted_jobs_omitted"));
        }
    }

    void agentHasNoPaths()
    {
        MyService service;
        const QByteArray text = QByteArray::fromStdString(
            portCapabilitiesOf(service, {}).agent_json());
        for (const char *part : {"ana", "Users", "/home", "\\"})
            QVERIFY2(!text.contains(part), text.constData());

        const QJsonObject agent = QJsonDocument::fromJson(text).object();
        const QJsonArray jobs = agent.value("interrupted_jobs").toArray();
        QCOMPARE(jobs.size(), 20);
        QCOMPARE(agent.value("interrupted_jobs_omitted").toInt(), 10);
        QCOMPARE(jobs.at(0).toObject(), QJsonObject());     // damaged
        const QStringList names{"python.exe", "moongen", "python3"};
        for (int i = 1; i < jobs.size(); i++)
            QCOMPARE(jobs.at(i).toObject(), (QJsonObject{{"port", "trex:0"},
                {"program", names.at((i - 1) % 3)},
                {"started_at", "2026-12-23T22:40:00Z"}}));

        const QString host = QSysInfo::machineHostName();
        QVERIFY(!host.isEmpty());
        QVERIFY2(!hasValue(agent, host), text.constData());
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

    // With tx_error an answer is much longer than the id that asks for it
    void getStatsAnswersEachPortOnce()
    {
        MyService service;
        OstProto::PortIdList request;
        OstProto::PortStatsList response;
        for (uint port : {1u, 0u, 1u, 1u, 0u})
            request.add_port_id()->set_id(port);

        service.getStats(nullptr, &request, &response,
                         google::protobuf::NewCallback(&nothing));

        QCOMPARE(response.port_stats_size(), 2);
        QCOMPARE(response.port_stats(0).port_id().id(), 1u);
        QCOMPARE(response.port_stats(1).port_id().id(), 0u);
    }

    void getPortConfigAnswersEachPortOnce()
    {
        MyService service;

        const OstProto::PortConfigList config =
            portConfig(service, {1, 0, 1, 1, 0});

        QCOMPARE(config.port_size(), 2);
        QCOMPARE(config.port(0).port_id().id(), 1u);
        QCOMPARE(config.port(1).port_id().id(), 0u);
    }

    void getStreamStatsAnswersEachPortAndGuidOnce_data()
    {
        QTest::addColumn<QList<uint>>("guids");
        QTest::addColumn<QStringList>("expected"); // port:guid
        QTest::newRow("all") << QList<uint>{}
            << QStringList{"1:7", "0:1", "0:2"};
        QTest::newRow("by guid") << QList<uint>{2, 7, 1, 2, 2, 7}
            << QStringList{"1:7", "0:2", "0:1"};
    }
    void getStreamStatsAnswersEachPortAndGuidOnce()
    {
        QFETCH(QList<uint>, guids);
        QFETCH(QStringList, expected);
        MyService service;
        receive(0, 1, {}, 1);
        receive(0, 2, {}, 1);
        receive(1, 7, {}, 1);
        OstProto::StreamGuidList request;
        for (uint port : {1u, 0u, 1u, 1u, 0u})
            request.mutable_port_id_list()->add_port_id()->set_id(port);
        for (uint guid : guids)
            request.add_stream_guid()->set_id(guid);

        OstProto::StreamStatsList response;
        service.getStreamStats(nullptr, &request, &response,
                               google::protobuf::NewCallback(&nothing));

        QStringList answered;
        for (const OstProto::StreamStats &stats : response.stream_stats())
            answered << QString("%1:%2").arg(stats.port_id().id())
                                        .arg(stats.stream_guid().id());
        if (guids.isEmpty()) {  // streamStatsAll(): in no order within a port
            std::sort(answered.begin(), answered.end());
            std::sort(expected.begin(), expected.end());
        }
        QCOMPARE(answered, expected);
    }

    void getStreamConfigAnswersEachStreamOnce()
    {
        MyService service;
        OstProto::StreamIdList ids;
        ids.mutable_port_id()->set_id(0);
        for (uint id : {1u, 2u})
            ids.add_stream_id()->set_id(id);
        OstProto::Ack ack;
        service.addStream(nullptr, &ids, &ack,
                          google::protobuf::NewCallback(&nothing));
        QCOMPARE(ack.status(), OstProto::Ack::kRpcSuccess);
        ids.clear_stream_id();
        for (uint id : {2u, 9u, 1u, 2u, 2u, 1u})    // no stream 9
            ids.add_stream_id()->set_id(id);

        OstProto::StreamConfigList response;
        service.getStreamConfig(nullptr, &ids, &response,
                                google::protobuf::NewCallback(&nothing));

        QCOMPARE(response.stream_size(), 2);
        QCOMPARE(response.stream(0).stream_id().id(), 2u);
        QCOMPARE(response.stream(1).stream_id().id(), 1u);
    }

    void getDeviceGroupConfigAnswersEachGroupOnce()
    {
        MyService service;
        OstProto::DeviceGroupIdList ids;
        ids.mutable_port_id()->set_id(0);
        for (uint id : {1u, 2u})
            ids.add_device_group_id()->set_id(id);
        OstProto::Ack ack;
        service.addDeviceGroup(nullptr, &ids, &ack,
                               google::protobuf::NewCallback(&nothing));
        QCOMPARE(ack.status(), OstProto::Ack::kRpcSuccess);
        ids.clear_device_group_id();
        for (uint id : {2u, 9u, 1u, 2u, 2u, 1u})    // no group 9
            ids.add_device_group_id()->set_id(id);

        OstProto::DeviceGroupConfigList response;
        service.getDeviceGroupConfig(nullptr, &ids, &response,
                                     google::protobuf::NewCallback(&nothing));

        QCOMPARE(response.device_group_size(), 2);
        QCOMPARE(response.device_group(0).device_group_id().id(), 2u);
        QCOMPARE(response.device_group(1).device_group_id().id(), 1u);
    }

    // Each refused group says why, and the others of the request are applied
    void deviceLimitReachesTheClient()
    {
        QLoggingCategory::setFilterRules("default.debug=false");
        const auto restore = qScopeGuard(
            [] { QLoggingCategory::setFilterRules(QString()); });
        MyService service;
        DeviceManager *manager = benchPort(0)->deviceManager();
        QCOMPARE(addGroups(service, {1}).status(),
                 OstProto::Ack::kRpcSuccess);

        OstProto::Ack ack = addGroups(service, {1, 2});
        QCOMPARE(ack.status(), OstProto::Ack::kRpcError);
        QCOMPARE(QString::fromStdString(ack.notes()),
                 "Port 0 DeviceGroup 1 add device group: device group already "
                 "exists\n");
        QCOMPARE(manager->deviceGroupCount(), 2);

        OstProto::DeviceGroupConfigList request;
        request.mutable_port_id()->set_id(0);
        addConfig(request, 1, 70000);
        addConfig(request, 2, 65535);
        ack = modifyGroups(service, request);
        QCOMPARE(ack.status(), OstProto::Ack::kRpcError);
        QCOMPARE(QString::fromStdString(ack.notes()),
                 "Port 0 DeviceGroup 1 modify device group: more than 65536 "
                 "devices on the port\n");
        QCOMPARE(manager->deviceCount(), 65536);
        QCOMPARE(manager->deviceGroup(2)->device_count(), quint32(65535));

        ack = addGroups(service, {3});
        QCOMPARE(ack.status(), OstProto::Ack::kRpcError);
        QCOMPARE(QString::fromStdString(ack.notes()),
                 "Port 0 DeviceGroup 3 add device group: more than 65536 "
                 "devices on the port\n");
        QCOMPARE(manager->deviceGroupCount(), 2);
    }

    void deviceLimitIsForTheWholeRequest_data()
    {
        QTest::addColumn<bool>("growsFirst");
        QTest::newRow("the one that grows first") << true;
        QTest::newRow("the one that shrinks first") << false;
    }

    // 60000 and 5000 fit, whatever the order; 60000 and the old 20000 do not
    void deviceLimitIsForTheWholeRequest()
    {
        QFETCH(bool, growsFirst);
        QLoggingCategory::setFilterRules("default.debug=false");
        const auto restore = qScopeGuard(
            [] { QLoggingCategory::setFilterRules(QString()); });
        MyService service;
        DeviceManager *manager = benchPort(0)->deviceManager();
        QCOMPARE(addGroups(service, {1, 2}).status(),
                 OstProto::Ack::kRpcSuccess);

        OstProto::DeviceGroupConfigList before;
        before.mutable_port_id()->set_id(0);
        addConfig(before, 1, 40000);
        addConfig(before, 2, 20000);
        QCOMPARE(modifyGroups(service, before).status(),
                 OstProto::Ack::kRpcSuccess);

        OstProto::DeviceGroupConfigList after;
        after.mutable_port_id()->set_id(0);
        if (growsFirst)
            addConfig(after, 1, 60000);
        addConfig(after, 2, 5000);
        if (!growsFirst)
            addConfig(after, 1, 60000);
        const OstProto::Ack ack = modifyGroups(service, after);
        QCOMPARE(QString::fromStdString(ack.notes()), QString());
        QCOMPARE(ack.status(), OstProto::Ack::kRpcSuccess);
        QCOMPARE(manager->deviceGroup(1)->device_count(), quint32(60000));
        QCOMPARE(manager->deviceGroup(2)->device_count(), quint32(5000));
        QCOMPARE(manager->deviceCount(), 65000);
    }

    // Applying each appearance would make and remove 10^9 devices
    void repeatedDeviceGroupIsAppliedOnce()
    {
        QLoggingCategory::setFilterRules("default.debug=false");
        const auto restore = qScopeGuard(
            [] { QLoggingCategory::setFilterRules(QString()); });
        MyService service;
        QCOMPARE(addGroups(service, {1}).status(),
                 OstProto::Ack::kRpcSuccess);

        OstProto::DeviceGroupConfigList request;
        request.mutable_port_id()->set_id(0);
        for (int i = 0; i < 20000; i++)
            addConfig(request, 1, i % 2 ? 59999 : 60000);

        QElapsedTimer timer;
        timer.start();
        QCOMPARE(modifyGroups(service, request).status(),
                 OstProto::Ack::kRpcSuccess);
        QVERIFY2(timer.elapsed() < 10000,
                 qPrintable(QString::number(timer.elapsed())));
        QCOMPARE(benchPort(0)->deviceManager()->deviceCount(), 59999);
    }

    // A port that ends at once would send again for each repetition
    void startTransmitStartsEachPortOnce()
    {
        MyService service;
        addStream(service, 0);
        addStream(service, 1);

        const OstProto::Ack ack = startTransmit(service, {1, 9, 0, 1, 9, 1, 0});

        QCOMPARE(benchPort(0)->startCalls(), 1);
        QCOMPARE(benchPort(1)->startCalls(), 1);
        QCOMPARE(ack.status(), OstProto::Ack::kRpcError);
        QCOMPARE(ack.notes(),
                 std::string("Port 9 start transmit: invalid port\n"));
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

    // The texts are those of 1.3.0, byte for byte
    void startOverMemoryLimitFailsEveryTime()
    {
        MyService service;
        benchPort(0)->setPacketListMemoryLimit(1);
        addStream(service, 0);

        for (int i = 0; i < 2; i++) {
            const OstProto::Ack ack = startTransmit(service, 0);
            QCOMPARE(ack.status(), OstProto::Ack::kRpcError);
            QCOMPARE(ack.notes(), std::string(
                "Port 0: Error building packet buffers - more than 0 MiB "
                "needed, the packet list memory limit (PacketList/MaxMemory "
                "in drone.ini)\n"));
        }
        QCOMPARE(benchPort(0)->startCalls(), 0);
    }

    void unresolvedMacWarnsAndTransmits_data()
    {
        QTest::addColumn<bool>("source");
        QTest::addColumn<QString>("notes");
        QTest::newRow("source") << true
            << "Port 0: Source mac resolve failed for one or more streams - "
               "Device matching stream's source IP not found\n";
        QTest::newRow("destination") << false
            << "Port 0: Destination mac resolve failed for one or more "
               "streams - possible ARP/ND failure\n";
    }
    void unresolvedMacWarnsAndTransmits()
    {
        QFETCH(bool, source);
        QFETCH(QString, notes);
        // The MAC hooks of myservice.cpp: no Drone service, so nothing resolves
        Drone noService;
        drone = &noService;
        // Both addresses are resolved by default; a source one is reported
        OstProto::Mac mac;
        if (!source) {
            mac.set_src_mac_mode(OstProto::Mac::e_mm_fixed);
            mac.set_src_mac(1);
        }
        MyService service;
        addStream(service, 0, &mac);

        const OstProto::Ack ack = startTransmit(service, 0);

        drone = nullptr;
        QCOMPARE(ack.status(), OstProto::Ack::kRpcError);
        QCOMPARE(QString::fromStdString(ack.notes()), notes);
        QCOMPARE(benchPort(0)->startCalls(), 1);
    }

    // It does not build the list again under the feet of the TX thread
    void startWhileTransmittingDoesNothing()
    {
        MyService service;
        benchPort(0)->keepTransmitting(true);
        addStream(service, 0);
        QCOMPARE(startTransmit(service, 0).status(),
                 OstProto::Ack::kRpcSuccess);
        benchPort(0)->setDirty();

        QCOMPARE(startTransmit(service, 0).status(),
                 OstProto::Ack::kRpcSuccess);

        QCOMPARE(benchPort(0)->startCalls(), 1);
        QVERIFY(benchPort(0)->isDirty());

        OstProto::PortIdList request;
        request.add_port_id()->set_id(0);
        OstProto::Ack ack;
        for (int i = 0; i < 2; i++)
            service.stopTransmit(nullptr, &request, &ack,
                                 google::protobuf::NewCallback(&nothing));
        QCOMPARE(benchPort(0)->stopCalls(), 1);
        QCOMPARE(service.stopTransmitOnAllPorts(), 0);
    }

    void exactRatesBuildALongerList()
    {
        MyService service;
        addRatedStreams(service, {1000, 7, 5});
        QCOMPARE(setExactRates(service, false).status(),
                 OstProto::Ack::kRpcSuccess);
        QCOMPARE(startTransmit(service, 0).status(),
                 OstProto::Ack::kRpcSuccess);
        QCOMPARE(benchPort(0)->appendedPackets(), quint64(203)); // 200 ms

        QCOMPARE(setExactRates(service, true).status(),
                 OstProto::Ack::kRpcSuccess);
        QVERIFY(portConfig(service, {0}).port(0).exact_interleaved_rates());
        QCOMPARE(startTransmit(service, 0).status(),
                 OstProto::Ack::kRpcSuccess);
        QCOMPARE(benchPort(0)->appendedPackets(), quint64(1012)); // 1 s

        // The same value again leaves the list as it is
        QVERIFY(!benchPort(0)->isDirty());
        QCOMPARE(setExactRates(service, true).status(),
                 OstProto::Ack::kRpcSuccess);
        QVERIFY(!benchPort(0)->isDirty());
    }

    void exactRatesAreRefusedWhileTransmitting()
    {
        MyService service;
        benchPort(0)->keepTransmitting(true);
        addRatedStreams(service, {1000});
        QCOMPARE(startTransmit(service, 0).status(),
                 OstProto::Ack::kRpcSuccess);

        QCOMPARE(setExactRates(service, true).status(),
                 OstProto::Ack::kRpcError);
        QVERIFY(!portConfig(service, {0}).port(0).exact_interleaved_rates());
    }

    void stopTransmitOnAllPortsCountsThoseThatTransmit()
    {
        MyService service;
        benchPort(1)->keepTransmitting(true);
        addStream(service, 1);
        QCOMPARE(startTransmit(service, 1).status(),
                 OstProto::Ack::kRpcSuccess);

        QCOMPARE(service.stopTransmitOnAllPorts(), 1);
        QCOMPARE(benchPort(1)->stopCalls(), 1);
    }

    // Ports of pcap have nothing to wait for, and are stopped as before
    void pcapStartDoesNotWaitAndStopsInOrder()
    {
        MyService service;
        service.setEngineStartTimeout(60000);
        QStringList stops;
        for (int id = 0; id < 2; id++) {
            benchPort(id)->keepTransmitting(true);
            benchPort(id)->hook = [&stops, id] {
                stops << QString::number(id);
            };
            addStream(service, uint(id));
        }

        OstProto::PortIdList request;
        request.add_port_id()->set_id(1);
        request.add_port_id()->set_id(0);
        OstProto::Ack ack;
        QElapsedTimer clock;
        clock.start();
        service.startTransmit(nullptr, &request, &ack,
                              google::protobuf::NewCallback(&nothing));
        QCOMPARE(ack.status(), OstProto::Ack::kRpcSuccess);
        QVERIFY(clock.elapsed() < 5000);
        QVERIFY(!portStats(service, 0).has_tx_error());

        stops.clear();
        service.stopTransmit(nullptr, &request, &ack,
                             google::protobuf::NewCallback(&nothing));
        QCOMPARE(ack.status(), OstProto::Ack::kRpcSuccess);
        QCOMPARE(stops, (QStringList{"1", "0"}));
        QCOMPARE(benchPort(0)->stopCalls(), 1);
        QCOMPARE(benchPort(1)->stopCalls(), 1);
        QVERIFY(!portStats(service, 0).has_tx_error());
    }

    void getStreamStatsHasSequenceCountsOfNumberedStreams_data()
    {
        QTest::addColumn<bool>("byGuid");
        QTest::newRow("all") << false;
        QTest::newRow("by guid") << true;
    }
    void getStreamStatsHasSequenceCountsOfNumberedStreams()
    {
        QFETCH(bool, byGuid);
        MyService service;
        receive(0, 1, {0, 1, 1, 3, 2, 5});
        receive(0, 2, {}, 4);

        const OstProto::StreamStatsList stats = streamStats(
            service, 0, byGuid ? QList<uint>{1, 2} : QList<uint>{});

        QCOMPARE(stats.stream_stats_size(), 2);
        const OstProto::StreamStats *s = ofGuid(stats, 1);
        QVERIFY(s);
        QCOMPARE(s->rx_pkts(), quint64(6));
        QVERIFY(s->has_rx_unique() && s->has_rx_duplicates()
                && s->has_rx_reordered() && s->has_rx_max_reorder_depth()
                && s->has_rx_late() && s->has_rx_stale());
        QCOMPARE(s->rx_unique(), quint64(5));
        QCOMPARE(s->rx_duplicates(), quint64(1));
        QCOMPARE(s->rx_reordered(), quint64(1));
        QCOMPARE(s->rx_max_reorder_depth(), quint64(1));
        QCOMPARE(s->rx_late(), quint64(0));
        QCOMPARE(s->rx_stale(), quint64(0));
        QCOMPARE(s->rx_gap_histogram_size(), 5);
        QCOMPARE(s->rx_gap_histogram(0), quint64(1)); // number 4
        QCOMPARE(s->rx_gap_histogram(1), quint64(0));

        s = ofGuid(stats, 2);
        QVERIFY(s);
        QCOMPARE(s->rx_pkts(), quint64(4));
        QVERIFY(!s->has_rx_unique() && !s->has_rx_duplicates()
                && !s->has_rx_reordered() && !s->has_rx_max_reorder_depth()
                && !s->has_rx_late() && !s->has_rx_stale());
        QCOMPARE(s->rx_gap_histogram_size(), 0);
    }

    void clearStreamStatsAlsoDropsWhatIsPending_data()
    {
        QTest::addColumn<bool>("byGuid");
        QTest::newRow("all") << false;
        QTest::newRow("by guid") << true;
    }
    void clearStreamStatsAlsoDropsWhatIsPending()
    {
        QFETCH(bool, byGuid);
        MyService service;
        receive(0, 1, {0, 1});
        receive(0, 2, {0});

        clearStreamStats(service, 0,
                         byGuid ? QList<uint>{1} : QList<uint>{});

        OstProto::StreamStatsList stats = streamStats(service, 0);
        QVERIFY(!ofGuid(stats, 1));
        QCOMPARE(ofGuid(stats, 2) != nullptr, byGuid);
        if (byGuid)
            QCOMPARE(ofGuid(stats, 2)->rx_unique(), quint64(1));

        // Its sequences are gone too
        receive(0, 1, {}, 1);
        stats = streamStats(service, 0);
        QVERIFY(ofGuid(stats, 1));
        QCOMPARE(ofGuid(stats, 1)->rx_pkts(), quint64(1));
        QVERIFY(!ofGuid(stats, 1)->has_rx_unique());
    }

    void getStreamStatsHasLatency_data()
    {
        QTest::addColumn<int>("samples");
        for (int n : {0, 1, 100, 101})
            QTest::addRow("%d", n) << n;
    }
    void getStreamStatsHasLatency()
    {
        QFETCH(int, samples);
        MyService service;
        StreamTiming::instance()->clear(1);
        receive(1, 1, {}, 1);
        timePackets(0, 1, 1, samples);

        const OstProto::StreamStatsList stats = streamStats(service, 1);

        const OstProto::StreamStats *s = ofGuid(stats, 1);
        QVERIFY(s);
        QVERIFY(s->has_latency() && s->has_jitter());
        // The mean of 1 to n us, and 1 us between two in a row
        QCOMPARE(s->latency(), quint64(samples ? (samples + 1) * 500 : 0));
        QCOMPARE(s->jitter(), quint64(samples > 1 ? 1000 : 0));
        QCOMPARE(s->has_latency_samples(), samples > 0);
        QCOMPARE(s->has_latency_min(), samples > 0);
        QCOMPARE(s->has_latency_max(), samples > 0);
        QCOMPARE(s->has_latency_stddev(), samples > 0);
        QCOMPARE(s->has_timestamp_source(), samples > 0);
        QCOMPARE(s->has_latency_p50(), samples >= 2);
        QCOMPARE(s->has_latency_p95(), samples >= 20);
        QCOMPARE(s->has_latency_p99(), samples >= 100);
        QVERIFY(!s->has_latency_p999());
        QCOMPARE(s->has_ipdv_min(), samples >= 2);
        QCOMPARE(s->has_ipdv_max(), samples >= 2);
        QCOMPARE(s->has_ipdv_p99_abs(), samples >= 101);
        if (samples) {
            QCOMPARE(s->latency_samples(), quint64(samples));
            QCOMPARE(s->latency_min(), qint64(1000));
            QCOMPARE(s->latency_max(), qint64(samples * 1000));
            QCOMPARE(s->timestamp_source(), std::string("software-pcap"));
        }
    }

    // Latency is that of the last transmit, also on the port that only receives
    void startClearsLatencyOnEveryReceiver()
    {
        MyService service;
        StreamTiming::instance()->clear(1);
        receive(1, 1, {}, 1);
        receive(1, 2, {}, 1);
        timePackets(0, 1, 1, 3);
        timePackets(1, 1, 2, 3);
        addStream(service, 0);

        QCOMPARE(startTransmit(service, 0).status(),
                 OstProto::Ack::kRpcSuccess);

        const OstProto::StreamStatsList stats = streamStats(service, 1);
        const OstProto::StreamStats *s = ofGuid(stats, 1);
        QVERIFY(s);
        QCOMPARE(s->rx_pkts(), quint64(1)); // counters stay, as in 1.3.0
        QCOMPARE(s->latency(), quint64(0));
        QVERIFY(!s->has_latency_samples());
        // Sent by a port that did not start
        QVERIFY(ofGuid(stats, 2));
        QCOMPARE(ofGuid(stats, 2)->latency_samples(), quint64(3));
    }

    void getStatsHasAttemptsAndFailures()
    {
        MyService service;
        benchPort(0)->failSendsFrom(0);
        addStream(service, 0);
        QCOMPARE(startTransmit(service, 0).status(),
                 OstProto::Ack::kRpcSuccess);

        const OstProto::PortStats stats = portStats(service, 0);
        QVERIFY(stats.has_tx_attempts() && stats.has_tx_failures());
        QCOMPARE(stats.tx_attempts(), quint64(1));
        QCOMPARE(stats.tx_failures(), quint64(1));
        QCOMPARE(stats.tx_pkts(), quint64(0));
    }

    void getStatsHasDurationAndWindowsOfTheTransmit()
    {
        MyService service;
        BenchPort *bench = benchPort(0);

        // Never transmitted
        OstProto::PortStats stats = portStats(service, 0);
        QVERIFY(!stats.has_tx_duration() && !stats.has_tx_windows());
        QVERIFY(!stats.has_tx_window_pps_min()
                && !stats.has_tx_window_pps_max());

        // Transmitting: the windows so far, and not the duration of the
        // transmit before
        bench->keepTransmitting(true);
        addStream(service, 0);
        QCOMPARE(startTransmit(service, 0).status(),
                 OstProto::Ack::kRpcSuccess);
        bench->lastDuration = 2.5;
        bench->windows = {2, 998.5, 1001.5};
        stats = portStats(service, 0);
        QVERIFY(!stats.has_tx_duration());
        QCOMPARE(stats.tx_windows(), quint32(2));
        QCOMPARE(stats.tx_window_pps_min(), 998.5);
        QCOMPARE(stats.tx_window_pps_max(), 1001.5);

        bench->finishTransmit();
        stats = portStats(service, 0);
        QCOMPARE(stats.tx_duration(), 2.5);
        QCOMPARE(stats.tx_windows(), quint32(2));
        QCOMPARE(stats.tx_window_pps_min(), 998.5);
        QCOMPARE(stats.tx_window_pps_max(), 1001.5);

        // Too short for a window
        bench->windows = {};
        stats = portStats(service, 0);
        QCOMPARE(stats.tx_duration(), 2.5);
        QVERIFY(!stats.has_tx_windows() && !stats.has_tx_window_pps_min()
                && !stats.has_tx_window_pps_max());
    }
};

QTEST_GUILESS_MAIN(TestMyService)

#include "tst_myservice.moc"
