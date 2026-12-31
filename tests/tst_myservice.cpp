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
#include "hexdump.pb.h"
#include "mac.pb.h"
#include "myservice.h"
#include "pbrpccommon.h"
#include "pbrpccontroller.h"
#include "pcapbackend.h"
#include "portmanager.h"
#include "protocolmanager.h"
#include "rpcserver.h"
#include "rpctoken.h"
#include "streamtiming.h"
#include "userscript.pb.h"
#include "version.h"

#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QScopeGuard>
#include <QSemaphore>
#include <QSysInfo>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>
#include <QTimeZone>
#include <QtEndian>

#include <algorithm>
#include <atomic>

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

// Both ports are of one server with TCP connections, as those of TRex: only
// for the tests of them
std::atomic<bool> astfServer{false};
// The port whose connections were started last
std::atomic<int> astfJob{-1};

// The port whose connections take the server now, or -1
int astfOwner();

// A port of that server shows the connections of the other one as its transmit
struct ServerPort : BenchPort
{
    using BenchPort::BenchPort;
    bool isTransmitOn() override
    {
        const int owner = astfOwner();
        return (owner >= 0 && owner != id()) || BenchPort::isTransmitOn();
    }
};

// A BenchPort named as an interface of this computer, for its nics entry
struct NamedPort : ServerPort
{
    NamedPort(int id, const char *name) : ServerPort(id)
    {
        data_.set_name(name);
    }
};

// The engine of the port is still starting, for as long as the test says so
std::atomic<bool> engineStarting{false};
// The engine of this port ends its transmit as soon as it is asked to stop
std::atomic<int> stopsWhenAsked{-1};
// The engine of every port refuses to start, or broke after it started
std::atomic<bool> engineRefusesStart{false}, engineBroke{false};
// The engine of every port still says it is preparing after all that
std::atomic<bool> engineStaysPreparing{false};
// Called with the port by the stop() of its engine, before it stops
std::function<void(int)> engineStopping;
// The engine of every port does not start, with nothing else to show for it
std::atomic<bool> startFails{false};
// The transmit of this port ends right after the next look at its state
std::atomic<int> endsAfterALook{-1};
// Called by the start() of an engine, and how often one was asked to stop
std::function<void()> engineStartingUp;
std::atomic<int> stopRequests{0};

// PcapBackend, which is never "starting", as an external engine can be
class SlowBackend : public TrafficBackend
{
public:
    explicit SlowBackend(AbstractPort *port)
        : port_(static_cast<BenchPort*>(port)), pcap_(port) {}
    bool requestStop() override
    {
        stopRequests++;
        const bool on = port_->isTransmitOn();
        if (stopsWhenAsked == port_->id())
            port_->finishTransmit();
        return on;
    }
    EngineCapabilities capabilities() const override
    {
        return pcap_.capabilities();
    }
    QList<ValidationIssue> validate() const override { return pcap_.validate(); }
    BackendResult prepare() override
    {
        connections_ = false;
        return pcap_.prepare();
    }
    BackendResult start() override
    {
        if (engineStartingUp)
            engineStartingUp();
        if (engineRefusesStart || startFails)
            return {false, "the engine said no", {}};
        const BackendResult result = pcap_.start();
        if (result.ok && connections_)
            astfJob = port_->id();
        return result;
    }
    // Its connections are a transmit of the BenchPort
    BackendResult prepareAstf(const OstProto::AstfProfile &profile) override
    {
        if (!astfServer)
            return TrafficBackend::prepareAstf(profile);
        connections_ = true;
        return pcap_.prepare();
    }
    QList<int> astfPorts() const override
    {
        return astfServer ? QList<int>{0, 1} : QList<int>();
    }
    int astfPort() const override { return astfOwner(); }
    std::optional<OstProto::AstfStats> astfStats() const override
    {
        if (!connections_)
            return std::nullopt;
        OstProto::AstfStats stats;
        stats.set_attempted(7);
        return stats;
    }
    BackendResult stop() override
    {
        if (engineStopping)
            engineStopping(port_->id());
        return pcap_.stop();
    }
    BackendStats snapshot() const override { return pcap_.snapshot(); }
    JobState state() const override
    {
        if (engineStaysPreparing)
            return JobState::Preparing;
        const JobState seen = engineRefusesStart || engineBroke
            ? JobState::Failed : pcap_.state();
        if (endsAfterALook == port_->id()) {
            endsAfterALook = -1;
            port_->finishTransmit();
        }
        return seen;
    }
    void cleanup() override { pcap_.cleanup(); }
    bool isStarting() const override { return engineStarting; }
    QString failure() const override
    {
        return engineBroke ? "the engine broke" : QString();
    }

private:
    BenchPort *port_;
    PcapBackend pcap_;
    bool connections_ = false;  // prepared last
};

int astfOwner()
{
    const int job = astfJob;
    if (!astfServer || job < 0)
        return -1;
    auto *port = static_cast<BenchPort*>(PortManager::instance()->port(job));
    return port->BenchPort::isTransmitOn() ? job : -1;
}

} // namespace

PortManager::PortManager()
{
    portList_ << new ServerPort(0) << new NamedPort(1, "lo");
    for (AbstractPort *port : std::as_const(portList_))
        backendList_ << new SlowBackend(port);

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

// The clock of the leases, in ms: no test waits for a term
std::atomic<qint64> testNow{0};
qint64 clockNow() { return testNow; }

// The controller of a connection, as the server gives one to each call
struct Caller
{
    explicit Caller(quint64 id)
    {
        controller.setPeer({id, "127.0.0.1", quint16(50000 + id)});
    }
    PbRpcController controller{new OstProto::Void, new OstProto::Void};
};

const std::string kLeasedNote = "Port 0: leased by \"ana\"\n";
const std::string kLostNote = "Port 0: the lease expired or was taken away\n";

const google::protobuf::MethodDescriptor *method(const char *name)
{
    return OstProto::OstService::descriptor()->FindMethodByName(name);
}

OstProto::PortIdList ids(const QList<uint> &ports)
{
    OstProto::PortIdList list;
    for (uint port : ports)
        list.add_port_id()->set_id(port);
    return list;
}

// A method that answers with an Ack, called as the server calls it
OstProto::Ack ackOf(MyService &service, Caller &caller, const char *name,
                    const google::protobuf::Message &request)
{
    OstProto::Ack ack;
    service.CallMethod(method(name), &caller.controller, &request, &ack,
                       google::protobuf::NewCallback(&nothing));
    return ack;
}

OstProto::LeaseRequest leaseOf(const QList<uint> &ports, quint32 ttl = 10000)
{
    OstProto::LeaseRequest request;
    for (uint port : ports)
        request.add_port_id()->set_id(port);
    request.set_owner("ana");
    request.set_ttl_ms(ttl);
    return request;
}

OstProto::LeaseReply leaseReply(MyService &service, Caller &caller,
                                const OstProto::LeaseRequest &request)
{
    OstProto::LeaseReply reply;
    service.CallMethod(method("acquireLease"), &caller.controller, &request,
                       &reply, google::protobuf::NewCallback(&nothing));
    return reply;
}

OstProto::LeaseReply acquire(MyService &service, Caller &caller,
                             const QList<uint> &ports)
{
    return leaseReply(service, caller, leaseOf(ports));
}

OstProto::LeaseReply renew(MyService &service, Caller &caller,
                           const std::string &id)
{
    OstProto::LeaseRequest request;
    request.set_lease_id(id);
    return leaseReply(service, caller, request);
}

OstProto::Ack release(MyService &service, Caller &caller,
                      const std::string &id)
{
    OstProto::LeaseRequest request;
    request.set_lease_id(id);
    return ackOf(service, caller, "releaseLease", request);
}

OstProto::Ack takeAway(MyService &service, Caller &caller,
                       const QList<uint> &ports)
{
    OstProto::LeaseRequest request = leaseOf(ports);
    request.set_take_away(true);
    return ackOf(service, caller, "releaseLease", request);
}

// A request of each method that writes port 0, which has stream 1 and device
// group 1
std::unique_ptr<google::protobuf::Message> writeRequest(const QByteArray &name)
{
    std::unique_ptr<google::protobuf::Message> request(
        google::protobuf::MessageFactory::generated_factory()
            ->GetPrototype(method(name)->input_type())->New());
    if (name == "modifyPort") {
        auto *port = static_cast<OstProto::PortConfigList&>(*request)
                         .add_port();
        port->mutable_port_id()->set_id(0);
        port->set_user_name("intruder");
    } else if (name == "addStream" || name == "deleteStream") {
        auto &list = static_cast<OstProto::StreamIdList&>(*request);
        list.mutable_port_id()->set_id(0);
        list.add_stream_id()->set_id(name == "addStream" ? 2 : 1);
    } else if (name == "modifyStream") {
        auto &list = static_cast<OstProto::StreamConfigList&>(*request);
        list.mutable_port_id()->set_id(0);
        OstProto::Stream *stream = list.add_stream();
        stream->mutable_stream_id()->set_id(1);
        stream->mutable_core()->set_frame_len(128);
    } else if (name == "addDeviceGroup" || name == "deleteDeviceGroup") {
        auto &list = static_cast<OstProto::DeviceGroupIdList&>(*request);
        list.mutable_port_id()->set_id(0);
        list.add_device_group_id()->set_id(name == "addDeviceGroup" ? 2 : 1);
    } else if (name == "modifyDeviceGroup") {
        auto &list = static_cast<OstProto::DeviceGroupConfigList&>(*request);
        list.mutable_port_id()->set_id(0);
        addConfig(list, 1, 3);
    } else if (name == "clearStreamStats") {
        static_cast<OstProto::StreamGuidList&>(*request)
            .mutable_port_id_list()->add_port_id()->set_id(0);
    } else if (name == "build") {
        static_cast<OstProto::BuildConfig&>(*request)
            .mutable_port_id()->set_id(0);
    } else {
        static_cast<OstProto::PortIdList&>(*request).add_port_id()->set_id(0);
    }
    return request;
}

// All that a write may change of port 0
std::string stateOf(MyService &service)
{
    OstProto::StreamIdList streams;
    streams.mutable_port_id()->set_id(0);
    OstProto::DeviceGroupIdList groups;
    groups.mutable_port_id()->set_id(0);
    for (uint id : {1, 2}) {
        streams.add_stream_id()->set_id(id);
        groups.add_device_group_id()->set_id(id);
    }
    OstProto::StreamConfigList streamConfigs;
    service.getStreamConfig(nullptr, &streams, &streamConfigs,
                            google::protobuf::NewCallback(&nothing));
    OstProto::DeviceGroupConfigList groupConfigs;
    service.getDeviceGroupConfig(nullptr, &groups, &groupConfigs,
                                 google::protobuf::NewCallback(&nothing));
    return portConfig(service, {0}).DebugString() + streamConfigs.DebugString()
        + groupConfigs.DebugString() + portStats(service, 0).DebugString()
        + streamStats(service, 0).DebugString()
        + std::to_string(benchPort(0)->startCalls());
}

// A limit on how long a port may transmit, and nothing else
SafetyPolicy lasting(int seconds)
{
    SafetyPolicy policy;
    policy.maxTransmitSeconds = seconds;
    return policy;
}

void stopOne(MyService &service, uint port)
{
    OstProto::PortIdList request = ids({port});
    OstProto::Ack ack;
    service.stopTransmit(nullptr, &request, &ack,
                         google::protobuf::NewCallback(&nothing));
}

// Holds the thread that calls the hook of a port, the first time only. The
// port outlives it: the hook goes with the gate
struct Gate
{
    explicit Gate(BenchPort *gated,
                  std::function<void()> BenchPort::*which = &BenchPort::hook)
        : port(gated), hook(which)
    {
        port->*hook = [this]() {
            if (!used.exchange(true)) {
                entered.release();
                go.acquire();
            }
        };
    }
    ~Gate() { port->*hook = nullptr; }
    Q_DISABLE_COPY_MOVE(Gate)

    BenchPort *port;
    std::function<void()> BenchPort::*hook;
    QSemaphore entered, go;
    std::atomic<bool> used{false};
};

// While it lives, both ports are of one server with TCP connections, and the
// transmit of each one goes on
struct AstfServer
{
    AstfServer()
    {
        astfServer = true;
        for (int port : {0, 1})
            benchPort(port)->keepTransmitting(true);
    }
    ~AstfServer()
    {
        astfServer = false;
        astfJob = -1;
        engineStartingUp = nullptr;
        engineStopping = nullptr;
        engineStarting = false;
    }
    Q_DISABLE_COPY_MOVE(AstfServer)
};

OstProto::Ack startAstf(MyService &service, Caller &caller, uint port = 0)
{
    OstProto::AstfRequest request;
    request.mutable_port_id()->set_id(port);
    OstProto::AstfProfile *profile = request.mutable_profile();
    profile->set_client_net("16.0.0.0/24");
    profile->set_server_net("48.0.0.0/24");
    profile->set_connections_per_sec(100);
    profile->set_duration_sec(10);
    profile->set_request_bytes(100);
    profile->set_response_bytes(1000);
    profile->set_server_port(80);
    return ackOf(service, caller, "startAstf", request);
}

// Another client reads the port: its read lock is held until leave()
struct Reader
{
    Reader(MyService &service, uint port)
        : gate(benchPort(int(port)), &BenchPort::statsHook),
          thread(QThread::create(
              [&service, port]() { streamStats(service, port); }))
    {
        thread->start();
    }
    ~Reader() { leave(); }
    Q_DISABLE_COPY_MOVE(Reader)

    bool isIn() { return gate.entered.tryAcquire(1, 5000); }
    void leave()
    {
        gate.go.release();
        thread->wait();
    }

    Gate gate;
    std::unique_ptr<QThread> thread;
};

OstProto::BuildConfig buildOf(uint port)
{
    OstProto::BuildConfig request;
    request.mutable_port_id()->set_id(port);
    return request;
}

// The port gets a stream of one packet whose script takes 50 ms for each of its
// 200 frames: what resolving its neighbors goes through
void addSlowStream(MyService &service, uint port)
{
    addStream(service, port);
    OstProto::StreamConfigList streams;
    streams.mutable_port_id()->set_id(port);
    OstProto::Stream *stream = streams.add_stream();
    stream->mutable_stream_id()->set_id(1);
    stream->mutable_core()->set_is_enabled(true);
    stream->mutable_control()->set_num_packets(1);
    OstProto::Protocol *protocol = stream->add_protocol();
    protocol->mutable_protocol_id()->set_id(
        OstProto::Protocol::kUserScriptFieldNumber);
    protocol->MutableExtension(OstProto::userScript)->set_program(
        "protocol.protocolFrameVariableCount = 200;\n"
        "protocol.protocolFrameSize = function() { return 4; }\n"
        "protocol.protocolFrameValue = function(i) {\n"
        "    var start = Date.now();\n"
        "    while (Date.now() - start < 50);\n"
        "    return [0, 0, 0, 0];\n"
        "}\n");
    OstProto::Ack ack;
    service.modifyStream(nullptr, &streams, &ack,
                         google::protobuf::NewCallback(&nothing));
}

const char *const kLogFile = "audit-000001.jsonl";

// A log in 'dir', with no free space asked for: the disk of the test decides
// nothing
std::unique_ptr<AuditLog> logIn(const QTemporaryDir &dir,
                                std::function<qint64()> nowMs = {})
{
    auto log = std::make_unique<AuditLog>(16 * 1024 * 1024, 0,
                                          std::move(nowMs));
    QString error;
    if (!log->open(dir.path(), &error))
        qWarning("%s", qPrintable(error));
    return log;
}

QByteArray logBytes(const QTemporaryDir &dir)
{
    QFile file(dir.filePath(kLogFile));
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

// The entries of the log, all of them or those of one event
QList<QJsonObject> entries(const QTemporaryDir &dir,
                           const QString &event = {})
{
    QList<QJsonObject> list;
    for (const QByteArray &line : logBytes(dir).split('\n')) {
        const QJsonObject entry = QJsonDocument::fromJson(line).object();
        if (!entry.isEmpty()
                && (event.isEmpty() || entry.value("event") == event))
            list.append(entry);
    }
    return list;
}

QStringList events(const QTemporaryDir &dir)
{
    QStringList list;
    for (const QJsonObject &entry : entries(dir))
        list.append(entry.value("event").toString());
    return list;
}

// The log goes away, so that nothing can be written; 'saved' puts it back
bool breakLog(const QTemporaryDir &dir, QByteArray *saved)
{
    *saved = logBytes(dir);
    return QFile::remove(dir.filePath(kLogFile));
}

bool mendLog(const QTemporaryDir &dir, const QByteArray &saved)
{
    QFile file(dir.filePath(kLogFile));
    return file.open(QIODevice::WriteOnly) && file.write(saved) == saved.size();
}

// The connection logs in with this token and version; returns drone's reply
OstProto::VersionCompatibility logInWith(MyService &service, Caller &caller,
    const QByteArray &token, const char *clientVersion = version)
{
    OstProto::VersionInfo request;
    request.set_version(clientVersion);
    if (!token.isEmpty())
        request.set_auth_token(token.toStdString());
    OstProto::VersionCompatibility reply;
    service.CallMethod(method("checkVersion"), &caller.controller, &request,
                       &reply, google::protobuf::NewCallback(&nothing));
    return reply;
}

// What drone 1.3.0 answers without the token, as it goes on the wire
std::string refusalOfMissingToken()
{
    OstProto::VersionCompatibility reply;
    reply.set_result(OstProto::VersionCompatibility::kIncompatible);
    reply.set_auth_failed(true);
    reply.set_notes(kRpcAuthFailedNote);
    return reply.SerializeAsString();
}

// The connection downloads the capture of a port; BenchPort has no data
bool download(MyService &service, Caller &caller, uint port)
{
    OstProto::PortId request;
    request.set_id(port);
    OstProto::CaptureBuffer response;
    service.CallMethod(method("getCaptureBuffer"), &caller.controller,
                       &request, &response,
                       google::protobuf::NewCallback(&nothing));
    return !caller.controller.Failed();
}

// An Ethernet frame of an IPv4 packet to 'destination' (8 hex digits), with
// 'type' as its EtherType
QByteArray frameTo(const char *destination, const char *type = "0800")
{
    return QByteArray::fromHex("020000000001020000000002") + QByteArray::fromHex(type)
        + QByteArray::fromHex("4500002e00000000401100000a000001")
        + QByteArray::fromHex(destination);
}

// Stream 'id' of the port, also its ordinal, sends 'frame'
void addFrameStream(MyService &service, uint port, uint id,
                    const QByteArray &frame, bool enabled = true)
{
    OstProto::StreamIdList list;
    list.mutable_port_id()->set_id(port);
    list.add_stream_id()->set_id(id);
    OstProto::StreamConfigList streams;
    streams.mutable_port_id()->set_id(port);
    OstProto::Stream *stream = streams.add_stream();
    stream->mutable_stream_id()->set_id(id);
    stream->mutable_core()->set_is_enabled(enabled);
    stream->mutable_core()->set_ordinal(id);
    OstProto::Protocol *protocol = stream->add_protocol();
    protocol->mutable_protocol_id()->set_id(
        OstProto::Protocol::kHexDumpFieldNumber);
    protocol->MutableExtension(OstProto::hexDump)->set_content(
        frame.toStdString());
    OstProto::Ack ack;
    service.addStream(nullptr, &list, &ack,
                      google::protobuf::NewCallback(&nothing));
    service.modifyStream(nullptr, &streams, &ack,
                         google::protobuf::NewCallback(&nothing));
}

// The streams_sha256 of what these streams of port 0 send
QString hashOfStreams(MyService &service, const QList<uint> &ids)
{
    OstProto::StreamIdList request;
    request.mutable_port_id()->set_id(0);
    for (uint id : ids)
        request.add_stream_id()->set_id(id);
    OstProto::StreamConfigList streams;
    service.getStreamConfig(nullptr, &request, &streams,
                            google::protobuf::NewCallback(&nothing));
    std::string bytes;
    {
        google::protobuf::io::StringOutputStream output(&bytes);
        google::protobuf::io::CodedOutputStream coded(&output);
        coded.SetSerializationDeterministic(true);
        if (!streams.SerializeToCodedStream(&coded))
            return {};
    }
    return QString::fromLatin1(QCryptographicHash::hash(
        QByteArray::fromStdString(bytes), QCryptographicHash::Sha256).toHex());
}

// A v1 client of a server: the frames as they are on the wire
struct WireClient
{
    QTcpSocket socket;

    // The whole frame of the reply; empty if none came
    QByteArray call(const char *name,
                    const google::protobuf::Message &request)
    {
        const std::string body = request.SerializeAsString();
        QByteArray frame(PB_HDR_SIZE, 0);
        qToBigEndian<quint16>(PB_MSG_TYPE_REQUEST, frame.data());
        qToBigEndian<quint16>(quint16(method(name)->index()), frame.data() + 2);
        qToBigEndian<quint32>(quint32(body.size()), frame.data() + 4);
        socket.write(frame + QByteArray::fromStdString(body));

        QByteArray reply;
        const bool complete = QTest::qWaitFor([&]() {
            reply += socket.readAll();
            return reply.size() >= PB_HDR_SIZE
                && reply.size() >= qsizetype(PB_HDR_SIZE
                        + qFromBigEndian<quint32>(reply.constData() + 4));
        }, 5000);
        return complete ? reply : QByteArray();
    }

    template <typename Reply>
    Reply reply(const char *name, const google::protobuf::Message &request)
    {
        const QByteArray frame = call(name, request);
        Reply message;
        if (frame.size() >= PB_HDR_SIZE
                && !message.ParseFromArray(frame.constData() + PB_HDR_SIZE,
                                           int(frame.size() - PB_HDR_SIZE)))
            message.Clear();
        return message;
    }

    // With no rpc_features, as 1.3.0
    bool connectTo(const RpcServer &server)
    {
        socket.connectToHost(QHostAddress::LocalHost, server.serverPort());
        if (!socket.waitForConnected(5000))
            return false;
        OstProto::VersionInfo info;
        info.set_version(version);
        const auto compat =
            reply<OstProto::VersionCompatibility>("checkVersion", info);
        return compat.result() == OstProto::VersionCompatibility::kCompatible
            && compat.has_result();
    }
};

// drone's server for a service, told of the end of each connection
struct Served
{
    RpcServer server{false};
    int closed = 0;

    bool serve(MyService &service)
    {
        QObject::connect(&server, &RpcServer::connectionClosed, &service,
            [this, &service](quint64 id) {
                service.connectionClosed(id);
                closed++;
            });
        return server.registerService(&service, QHostAddress::LocalHost, 0);
    }

    // Before the service goes: no connection thread is left
    bool close(const QList<WireClient*> &clients)
    {
        const int open = int(std::count_if(clients.begin(), clients.end(),
            [](WireClient *c) {
                return c->socket.state() != QAbstractSocket::UnconnectedState;
            }));
        const int before = closed;
        for (WireClient *client : clients)
            client->socket.abort();
        return QTest::qWaitFor([&]() { return closed >= before + open; }, 5000);
    }
};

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

    // A list the build call did not make is not sent by the next transmit
    void buildDoesNotHideTheRefusal()
    {
        MyService service;
        SafetyPolicy policy;
        policy.maxPacketsPerSec = 0.5;
        service.setSafetyPolicy(policy);
        addStream(service, 0);      // 1 packet/s
        const std::string refusal(
            "Port 0: stream 1 would send 1 packets/s, over the 0.5 of "
            "Safety/MaxPacketRate in drone.ini\n");

        OstProto::BuildConfig request;
        request.mutable_port_id()->set_id(0);
        OstProto::Ack built;
        service.build(nullptr, &request, &built,
                      google::protobuf::NewCallback(&nothing));

        QCOMPARE(built.status(), OstProto::Ack::kRpcError);
        QCOMPARE(built.notes(), refusal);
        const OstProto::Ack started = startTransmit(service, 0);
        QCOMPARE(started.status(), OstProto::Ack::kRpcError);
        QCOMPARE(started.notes(), refusal);
        QCOMPARE(benchPort(0)->startCalls(), 0);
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

    void writesNeedTheLease_data()
    {
        QTest::addColumn<QByteArray>("name");
        QTest::addColumn<bool>("lost");
        for (const char *name : {"modifyPort", "addStream", "deleteStream",
                 "modifyStream", "startTransmit", "clearStats",
                 "addDeviceGroup", "deleteDeviceGroup", "modifyDeviceGroup",
                 "resolveDeviceNeighbors", "clearDeviceNeighbors",
                 "clearStreamStats", "build"}) {
            QTest::addRow("%s, leased", name) << QByteArray(name) << false;
            QTest::addRow("%s, lost", name) << QByteArray(name) << true;
        }
    }

    void writesNeedTheLease()
    {
        QFETCH(QByteArray, name);
        QFETCH(bool, lost);
        testNow = 0;
        MyService service(clockNow);
        Caller a(1), b(2);
        addStream(service, 0);
        addGroups(service, {1});
        receive(0, 1, {}, 1);
        QCOMPARE(startTransmit(service, 0).status(),
                 OstProto::Ack::kRpcSuccess);
        // The stream again: the port is dirty, so a build would show
        ackOf(service, a, "modifyStream", [] {
            auto request = writeRequest("modifyStream");
            static_cast<OstProto::StreamConfigList&>(*request)
                .mutable_stream(0)->mutable_core()->set_frame_len(64);
            return std::move(*static_cast<OstProto::StreamConfigList*>(
                                 request.get()));
        }());

        Caller &holder = lost ? b : a;
        QVERIFY(acquire(service, holder, {0}).has_lease_id());
        if (lost) {
            testNow = 10000;
            service.expireLeases();
        }
        int builds = 0;
        benchPort(0)->hook = [&builds]() { builds++; };
        const std::string before = stateOf(service);

        const OstProto::Ack ack = ackOf(service, b, name, *writeRequest(name));

        QCOMPARE(ack.status(), OstProto::Ack::kRpcError);
        QCOMPARE(ack.error_code(),
                 std::string(lost ? "lease_expired" : "port_leased"));
        QCOMPARE(ack.notes(), lost ? kLostNote : kLeasedNote);
        QVERIFY(!b.controller.Failed());
        QCOMPARE(stateOf(service), before);
        QCOMPARE(builds, 0);
    }

    void readsStopsAndCapturesNeedNone()
    {
        testNow = 0;
        MyService service(clockNow);
        Caller a(1), b(2);
        benchPort(0)->keepTransmitting(true);
        addStream(service, 0);
        QVERIFY(acquire(service, a, {0}).has_lease_id());
        QCOMPARE(ackOf(service, a, "startTransmit", ids({0})).status(),
                 OstProto::Ack::kRpcSuccess);

        QCOMPARE(ackOf(service, b, "startCapture", ids({0})).status(),
                 OstProto::Ack::kRpcSuccess);
        QVERIFY(benchPort(0)->isCaptureOn());
        QCOMPARE(ackOf(service, b, "stopCapture", ids({0})).status(),
                 OstProto::Ack::kRpcSuccess);
        QVERIFY(!benchPort(0)->isCaptureOn());
        OstProto::PortId port;
        port.set_id(0);
        OstProto::CaptureBuffer buffer;
        service.getCaptureBuffer(&b.controller, &port, &buffer,
                                 google::protobuf::NewCallback(&nothing));
        QVERIFY(!b.controller.Failed());
        QVERIFY(benchPort(0)->isTransmitOn());

        QCOMPARE(ackOf(service, b, "stopTransmit", ids({0})).status(),
                 OstProto::Ack::kRpcSuccess);
        QVERIFY(!benchPort(0)->isTransmitOn());
    }

    void otherPortsOfTheCallGoOn()
    {
        testNow = 0;
        MyService service(clockNow);
        Caller a(1), b(2);
        addStream(service, 0);
        addStream(service, 1);
        QVERIFY(acquire(service, a, {0}).has_lease_id());

        OstProto::PortConfigList config;
        for (uint id : {0, 1}) {
            OstProto::Port *port = config.add_port();
            port->mutable_port_id()->set_id(id);
            port->set_user_name("tester");
        }
        OstProto::Ack ack = ackOf(service, b, "modifyPort", config);
        QCOMPARE(ack.error_code(), std::string("port_leased"));
        QCOMPARE(ack.notes(), kLeasedNote);
        QCOMPARE(portConfig(service, {0}).port(0).user_name(), std::string());
        QCOMPARE(portConfig(service, {1}).port(0).user_name(),
                 std::string("tester"));

        ack = ackOf(service, b, "startTransmit", ids({0, 1}));
        QCOMPARE(ack.status(), OstProto::Ack::kRpcError);
        QCOMPARE(ack.notes(), kLeasedNote);     // once, for its two passes
        QCOMPARE(benchPort(0)->startCalls(), 0);
        QCOMPARE(benchPort(1)->startCalls(), 1);

        ack = ackOf(service, b, "clearStats", ids({0, 1}));
        QCOMPARE(ack.notes(), kLeasedNote);
        QCOMPARE(portStats(service, 1).tx_pkts(), quint64(0));

        // A lease that was lost is what the code tells, whatever comes after
        QVERIFY(acquire(service, b, {1}).has_lease_id());
        testNow = 10000;
        service.expireLeases();
        Caller c(3);
        QVERIFY(acquire(service, c, {0}).has_lease_id());
        QVERIFY(acquire(service, c, {1}).has_lease_id());
        ack = ackOf(service, b, "clearStats", ids({1, 0}));
        QCOMPARE(ack.error_code(), std::string("lease_expired"));
        QCOMPARE(ack.notes(),
                 "Port 1: the lease expired or was taken away\n" + kLeasedNote);
    }

    void expiryStopsTransmitAndTheOwnersCapture()
    {
        testNow = 0;
        MyService service(clockNow);
        Caller a(1);
        benchPort(0)->keepTransmitting(true);
        addStream(service, 0);
        const OstProto::LeaseReply lease = acquire(service, a, {0, 1});
        QVERIFY(lease.has_lease_id());
        QCOMPARE(lease.ttl_ms(), 10000u);
        QCOMPARE(portStats(service, 0).state().lease_owner(),
                 std::string("ana"));
        QCOMPARE(portStats(service, 0).state().lease_ttl_ms(), 10000u);
        ackOf(service, a, "startTransmit", ids({0}));
        ackOf(service, a, "startCapture", ids({1}));

        testNow = 9999;
        service.expireLeases();
        QVERIFY(benchPort(0)->isTransmitOn());
        QVERIFY(benchPort(1)->isCaptureOn());

        testNow = 10000;
        service.expireLeases();
        QVERIFY(!benchPort(0)->isTransmitOn());
        QVERIFY(!benchPort(1)->isCaptureOn());
        const OstProto::PortState state = portStats(service, 0).state();
        QVERIFY(!state.has_lease_owner() && !state.has_lease_ttl_ms());
        QCOMPARE(ackOf(service, a, "clearStats", ids({0})).error_code(),
                 std::string("lease_expired"));
        QCOMPARE(renew(service, a, lease.lease_id()).error_code(),
                 std::string("lease_expired"));
    }

    void expiryLeavesTheCaptureOfOthers()
    {
        testNow = 0;
        MyService service(clockNow);
        Caller a(1), b(2);
        QVERIFY(acquire(service, a, {0}).has_lease_id());
        ackOf(service, b, "startCapture", ids({0}));
        // Already running: still not the owner's
        ackOf(service, a, "startCapture", ids({0}));

        testNow = 10000;
        service.expireLeases();

        QVERIFY(benchPort(0)->isCaptureOn());
    }

    void captureOfAnOldOwnerIsNotStopped()
    {
        testNow = 0;
        MyService service(clockNow);
        Caller a(1), b(2);
        const OstProto::LeaseReply lease = acquire(service, a, {0});
        ackOf(service, a, "startCapture", ids({0}));
        QCOMPARE(release(service, a, lease.lease_id()).status(),
                 OstProto::Ack::kRpcSuccess);
        QVERIFY(benchPort(0)->isCaptureOn());   // releasing stops nothing
        QVERIFY(acquire(service, b, {0}).has_lease_id());

        testNow = 10000;
        service.expireLeases();

        QVERIFY(benchPort(0)->isCaptureOn());
    }

    void takeAwayStopsAndTellsTheOwner()
    {
        testNow = 0;
        MyService service(clockNow);
        Caller a(1), b(2);
        benchPort(0)->keepTransmitting(true);
        addStream(service, 0);
        const OstProto::LeaseReply lease = acquire(service, a, {0, 1});
        ackOf(service, a, "startTransmit", ids({0}));

        // The whole lease, by one of its ports
        QCOMPARE(takeAway(service, b, {1}).status(),
                 OstProto::Ack::kRpcSuccess);

        QVERIFY(!benchPort(0)->isTransmitOn());
        QCOMPARE(ackOf(service, a, "clearStats", ids({0})).error_code(),
                 std::string("lease_expired"));
        QCOMPARE(renew(service, a, lease.lease_id()).error_code(),
                 std::string("lease_expired"));
        QVERIFY(acquire(service, b, {0, 1}).has_lease_id());
    }

    void expiryDuringStartLeavesNoTraffic_data()
    {
        QTest::addColumn<QByteArray>("when");
        QTest::newRow("expired before") << QByteArray("before");
        QTest::newRow("overdue during") << QByteArray("during");
        QTest::newRow("taken away during") << QByteArray("taken");
        QTest::newRow("expired after") << QByteArray("after");
    }

    void expiryDuringStartLeavesNoTraffic()
    {
        QFETCH(QByteArray, when);
        testNow = 0;
        MyService service(clockNow);
        Caller a(1), b(2), c(3);
        BenchPort *bench = benchPort(0);
        bench->keepTransmitting(true);
        addStream(service, 0);
        QVERIFY(acquire(service, a, {0}).has_lease_id());

        OstProto::Ack ack;
        const auto start = [&]() {
            ack = ackOf(service, a, "startTransmit", ids({0}));
        };
        if (when == "before") {
            testNow = 10000;
            service.expireLeases();
            start();
            QCOMPARE(ack.error_code(), std::string("lease_expired"));
            QCOMPARE(bench->startCalls(), 0);
        } else if (when == "after") {
            start();
            QVERIFY(bench->isTransmitOn());
        } else {
            Gate gate(bench);  // prepare() of the start stays in it
            std::unique_ptr<QThread> starter(QThread::create(start)), other;
            const auto join = qScopeGuard([&]() {
                gate.go.release();
                starter->wait();
                if (other)
                    other->wait();
            });
            starter->start();
            QVERIFY(gate.entered.tryAcquire(1, 5000));
            if (when == "during") {
                // A call in progress keeps its lease: nothing to stop
                testNow = 60000;
                other.reset(QThread::create([&]() { service.expireLeases(); }));
                other->start();
                QVERIFY(other->wait(5000));
            } else {
                other.reset(QThread::create([&]() {
                    takeAway(service, b, {0});
                }));
                other->start();
                // Broken in the table, and waiting for the port
                QTRY_VERIFY(acquire(service, c, {0}).notes().find(
                                "being stopped") != std::string::npos);
            }
            gate.go.release();
            QVERIFY(starter->wait(5000));
            QVERIFY(other->wait(5000));
            QCOMPARE(ack.status(), OstProto::Ack::kRpcSuccess);
            QCOMPARE(bench->isTransmitOn(), when == "during");
        }

        testNow += 10000;
        service.expireLeases();
        QVERIFY(!bench->isTransmitOn());
    }

    void newOwnerIsNotStoppedByTheOldExpiry()
    {
        testNow = 0;
        MyService service(clockNow);
        Caller a(1), b(2);
        BenchPort *bench = benchPort(0);
        bench->keepTransmitting(true);
        addStream(service, 0);
        QVERIFY(acquire(service, a, {0}).has_lease_id());
        ackOf(service, a, "startTransmit", ids({0}));

        testNow = 10000;
        Gate gate(bench);  // the stop of the expiry stays in it
        std::unique_ptr<QThread> expiry(QThread::create(
            [&]() { service.expireLeases(); }));
        const auto join = qScopeGuard([&]() {
            gate.go.release();
            expiry->wait();
        });
        expiry->start();
        QVERIFY(gate.entered.tryAcquire(1, 5000));
        QCOMPARE(acquire(service, b, {0}).error_code(),
                 std::string("port_leased"));
        gate.go.release();
        QVERIFY(expiry->wait(5000));

        QVERIFY(acquire(service, b, {0}).has_lease_id());
        QCOMPARE(ackOf(service, b, "startTransmit", ids({0})).status(),
                 OstProto::Ack::kRpcSuccess);
        testNow += 9999;
        service.expireLeases();
        QVERIFY(bench->isTransmitOn());
    }

    void transmittingPortIsNotLeased()
    {
        testNow = 0;
        MyService service(clockNow);
        Caller a(1), b(2);
        benchPort(1)->keepTransmitting(true);
        addStream(service, 1);
        QCOMPARE(startTransmit(service, 1).status(),
                 OstProto::Ack::kRpcSuccess);

        const OstProto::LeaseReply reply = acquire(service, a, {0, 1});

        QCOMPARE(reply.error_code(), std::string("port_busy"));
        QCOMPARE(reply.notes(),
                 std::string("Port 1: transmitting without a lease"));
        QVERIFY(!reply.has_lease_id());
        QVERIFY(!portStats(service, 0).state().has_lease_owner());
        QVERIFY(!portStats(service, 1).state().has_lease_owner());
        testNow = 60000;
        service.expireLeases();
        QVERIFY(benchPort(1)->isTransmitOn());
        QVERIFY(acquire(service, b, {0}).has_lease_id());
    }

    // Asking for a lease and not getting it makes nobody a client without one
    void refusedLeaseStaysLost()
    {
        testNow = 0;
        MyService service(clockNow);
        Caller a(1), b(2);
        benchPort(0)->keepTransmitting(true);
        benchPort(1)->keepTransmitting(true);
        addStream(service, 0);
        addStream(service, 1);
        QVERIFY(acquire(service, a, {0, 1}).has_lease_id());
        testNow = 10000;
        service.expireLeases();
        QCOMPARE(ackOf(service, b, "startTransmit", ids({1})).status(),
                 OstProto::Ack::kRpcSuccess);

        QCOMPARE(acquire(service, a, {0, 1}).error_code(),
                 std::string("port_busy"));

        QCOMPARE(ackOf(service, a, "startTransmit", ids({0})).error_code(),
                 std::string("lease_expired"));
        QVERIFY(!benchPort(0)->isTransmitOn());

        // With one it is the owner, and after giving it back, anybody
        const std::string id = acquire(service, a, {0}).lease_id();
        QVERIFY(!id.empty());
        QCOMPARE(release(service, a, id).status(),
                 OstProto::Ack::kRpcSuccess);
        QCOMPARE(ackOf(service, a, "startTransmit", ids({0})).status(),
                 OstProto::Ack::kRpcSuccess);
    }

    void capturingPortIsLeased()
    {
        testNow = 0;
        MyService service(clockNow);
        Caller a(1), b(2);
        ackOf(service, b, "startCapture", ids({0}));

        QVERIFY(acquire(service, a, {0}).has_lease_id());
        QVERIFY(benchPort(0)->isCaptureOn());
    }

    void lostCallerStopsNobody_data()
    {
        QTest::addColumn<bool>("hadLease");
        QTest::newRow("taken away") << true;
        QTest::newRow("never had one") << false;
    }

    // While a start waits for its engine the port goes to someone else: what
    // the new owner sends is left alone
    void lostCallerStopsNobody()
    {
        QFETCH(bool, hadLease);
        testNow = 0;
        MyService service(clockNow);
        service.setEngineStartTimeout(1000);
        Caller a(1), b(2);
        BenchPort *bench = benchPort(0);
        bench->keepTransmitting(hadLease);  // else it ends, and can be leased
        addStream(service, 0);
        if (hadLease)
            QVERIFY(acquire(service, a, {0}).has_lease_id());
        engineStarting = true;
        const auto restore = qScopeGuard([]() { engineStarting = false; });

        OstProto::Ack ack;
        std::unique_ptr<QThread> starter(QThread::create([&]() {
            ack = ackOf(service, a, "startTransmit", ids({0}));
        }));
        const auto join = qScopeGuard([&]() { starter->wait(); });
        starter->start();
        QTRY_COMPARE(bench->startCalls(), 1);
        QTRY_COMPARE(bench->isTransmitOn(), hadLease);
        if (hadLease)
            QCOMPARE(takeAway(service, b, {0}).status(),
                     OstProto::Ack::kRpcSuccess);
        const int stops = bench->stopCalls();
        QVERIFY(acquire(service, b, {0}).has_lease_id());
        // The new owner's start does not wait; then its engine is "starting"
        // again while the deadline of the old one passes
        bench->keepTransmitting(true);
        engineStarting = false;
        QCOMPARE(ackOf(service, b, "startTransmit", ids({0})).status(),
                 OstProto::Ack::kRpcSuccess);
        engineStarting = true;
        QVERIFY(starter->wait(5000));

        QVERIFY(bench->isTransmitOn());
        QCOMPARE(bench->stopCalls(), stops);
        QCOMPARE(ack.error_code(),
                 std::string(hadLease ? "lease_expired" : "port_leased"));
        QCOMPARE(ack.notes(), hadLease ? kLostNote : kLeasedNote);
    }

    void leaseRequestsAreChecked()
    {
        testNow = 0;
        MyService service(clockNow);
        Caller a(1);

        for (const QList<uint> &ports :
             {QList<uint>{0, 9}, QList<uint>{0xFFFFFFFFu}, QList<uint>{}}) {
            const OstProto::LeaseReply reply = acquire(service, a, ports);
            QCOMPARE(reply.error_code(), std::string("invalid_request"));
            QVERIFY(!reply.notes().empty());
            QVERIFY(!reply.has_lease_id());
        }
        QCOMPARE(acquire(service, a, {0, 9}).notes(),
                 std::string("Port 9: no such port"));
        QVERIFY(!portStats(service, 0).state().has_lease_owner());

        // Missing, 0, too short and too long
        const std::pair<std::optional<quint32>, quint32> terms[] = {
            {std::nullopt, 30000}, {0, 30000}, {1, 5000},
            {4000000000u, 300000}};
        for (const auto &[asked, granted] : terms) {
            OstProto::LeaseRequest request = leaseOf({0});
            if (asked)
                request.set_ttl_ms(*asked);
            else
                request.clear_ttl_ms();
            const OstProto::LeaseReply reply = leaseReply(service, a, request);
            QCOMPARE(reply.ttl_ms(), granted);
            QCOMPARE(release(service, a, reply.lease_id()).status(),
                     OstProto::Ack::kRpcSuccess);
        }

        const OstProto::LeaseReply wrong = renew(service, a, "not a lease");
        QCOMPARE(wrong.error_code(), std::string("lease_expired"));
        QVERIFY(!wrong.has_lease_id());
        OstProto::Ack ack = release(service, a, "not a lease");
        QCOMPARE(ack.status(), OstProto::Ack::kRpcError);
        QCOMPARE(ack.error_code(), std::string("lease_expired"));

        // No lease to take away: nothing to do
        QCOMPARE(takeAway(service, a, {0}).status(),
                 OstProto::Ack::kRpcSuccess);
        ack = takeAway(service, a, {9});
        QCOMPARE(ack.status(), OstProto::Ack::kRpcError);
        QCOMPARE(ack.notes(), std::string("Port 9: no such port\n"));
        QVERIFY(!ack.has_error_code());
    }

    // The lease is of who knows its id, on whatever connection
    void leaseSurvivesReconnect()
    {
        testNow = 0;
        MyService service(clockNow);
        Served served;
        QVERIFY(served.serve(service));
        WireClient a, b, c;
        QVERIFY(a.connectTo(served.server));
        const auto lease =
            a.reply<OstProto::LeaseReply>("acquireLease", leaseOf({0}));
        QVERIFY(lease.has_lease_id());
        QVERIFY(served.close({&a}));

        QVERIFY(b.connectTo(served.server));
        QCOMPARE(b.reply<OstProto::Ack>("clearStats", ids({0})).error_code(),
                 std::string("port_leased"));
        OstProto::LeaseRequest renewal;
        renewal.set_lease_id(lease.lease_id());
        QCOMPARE(b.reply<OstProto::LeaseReply>("acquireLease", renewal)
                     .lease_id(), lease.lease_id());
        QCOMPARE(b.reply<OstProto::Ack>("clearStats", ids({0})).status(),
                 OstProto::Ack::kRpcSuccess);
        QVERIFY(c.connectTo(served.server));
        QCOMPARE(c.reply<OstProto::Ack>("clearStats", ids({0})).error_code(),
                 std::string("port_leased"));

        QVERIFY(served.close({&b, &c}));
    }

    void clientWithoutTheBitSeesTodaysFrames()
    {
        testNow = 0;
        MyService service(clockNow);
        Served served;
        QVERIFY(served.serve(service));
        WireClient old, owner;
        QVERIFY(old.connectTo(served.server));

        // With no lease: an Ack of success is its status and nothing else
        QByteArray expected = QByteArray::fromHex("00020000000000020800");
        qToBigEndian<quint16>(quint16(method("clearStats")->index()),
                              expected.data() + 2);
        QCOMPARE(old.call("clearStats", ids({0})), expected);
        const auto state = old.reply<OstProto::PortStatsList>("getStats",
            ids({0})).port_stats(0).state();
        QVERIFY(!state.has_lease_owner() && !state.has_lease_ttl_ms());

        QVERIFY(owner.connectTo(served.server));
        QVERIFY(owner.reply<OstProto::LeaseReply>("acquireLease",
                    leaseOf({0})).has_lease_id());
        const auto ack = old.reply<OstProto::Ack>("clearStats", ids({0}));
        QCOMPARE(ack.status(), OstProto::Ack::kRpcError);
        QCOMPARE(ack.notes(), kLeasedNote);

        QVERIFY(served.close({&old, &owner}));
    }

    void leaseIdIsNotLogged()
    {
        static QMutex mutex;
        static QStringList logged;
        logged.clear();
        const auto previous = qInstallMessageHandler(
            [](QtMsgType, const QMessageLogContext &, const QString &text) {
                QMutexLocker lock(&mutex);
                logged << text;
            });
        const auto restore = qScopeGuard([previous]() {
            qInstallMessageHandler(previous);
        });

        testNow = 0;
        MyService service(clockNow);
        Served served;
        QVERIFY(served.serve(service));
        WireClient client;
        QVERIFY(client.connectTo(served.server));
        const auto lease =
            client.reply<OstProto::LeaseReply>("acquireLease", leaseOf({0}));
        QVERIFY(lease.has_lease_id());
        OstProto::LeaseRequest request;
        request.set_lease_id(lease.lease_id());
        client.reply<OstProto::LeaseReply>("acquireLease", request);
        QCOMPARE(client.reply<OstProto::Ack>("releaseLease", request).status(),
                 OstProto::Ack::kRpcSuccess);
        QVERIFY(served.close({&client}));

        QMutexLocker lock(&mutex);
        const QString all = logged.join('\n');
        // Two replies and two requests carry it
        QCOMPARE(all.count("lease_id: "), 4);
        QCOMPARE(all.count("lease_id: \"<redacted>\""), 4);
    }

    void durationStopsContinuousStream_data()
    {
        QTest::addColumn<int>("limit");     // Safety/MaxDuration, 0: none
        QTest::newRow("5 s") << 5;
        QTest::newRow("no limit") << 0;
    }

    void durationStopsContinuousStream()
    {
        QFETCH(int, limit);
        testNow = 0;
        MyService service(clockNow);
        service.setSafetyPolicy(lasting(limit));
        BenchPort *bench = benchPort(0);
        bench->keepTransmitting(true);
        addStream(service, 0);
        QCOMPARE(startTransmit(service, 0).status(),
                 OstProto::Ack::kRpcSuccess);

        testNow = 4999;
        service.everySecond();
        QVERIFY(bench->isTransmitOn());

        testNow = 5000;
        service.everySecond();
        QCOMPARE(bench->isTransmitOn(), limit == 0);

        testNow = 3600000;
        service.everySecond();
        QCOMPARE(bench->isTransmitOn(), limit == 0);
        QCOMPARE(bench->stopCalls(), limit ? 1 : 0);
    }

    void repeatedStartDoesNotExtendIt()
    {
        testNow = 0;
        MyService service(clockNow);
        service.setSafetyPolicy(lasting(5));
        benchPort(0)->keepTransmitting(true);
        addStream(service, 0);
        QCOMPARE(startTransmit(service, 0).status(),
                 OstProto::Ack::kRpcSuccess);

        testNow = 4000;
        QCOMPARE(startTransmit(service, 0).status(),
                 OstProto::Ack::kRpcSuccess);
        testNow = 5000;
        service.everySecond();

        QVERIFY(!benchPort(0)->isTransmitOn());
    }

    void durationSparesTheNextTransmit()
    {
        testNow = 0;
        MyService service(clockNow);
        service.setSafetyPolicy(lasting(5));
        for (int id = 0; id < 2; id++) {
            benchPort(id)->keepTransmitting(true);
            addStream(service, uint(id));
            QCOMPARE(startTransmit(service, uint(id)).status(),
                     OstProto::Ack::kRpcSuccess);
        }

        // Stopped and started again: the new transmit has its own term
        testNow = 4000;
        stopOne(service, 0);
        QCOMPARE(startTransmit(service, 0).status(),
                 OstProto::Ack::kRpcSuccess);
        testNow = 5000;
        service.everySecond();
        QVERIFY(benchPort(0)->isTransmitOn());
        QVERIFY(!benchPort(1)->isTransmitOn());

        // A port that ends and starts again while another one is being
        // stopped, after all were asked to stop, is left alone
        QCOMPARE(startTransmit(service, 1).status(),
                 OstProto::Ack::kRpcSuccess);
        const int stops = benchPort(1)->stopCalls();
        testNow = 10000;    // both are due
        Gate gate(benchPort(0));    // its stop stays in it
        std::unique_ptr<QThread> tick(QThread::create(
            [&]() { service.everySecond(); }));
        const auto join = qScopeGuard([&]() {
            gate.go.release();
            tick->wait();
        });
        tick->start();
        QVERIFY(gate.entered.tryAcquire(1, 5000));
        benchPort(1)->finishTransmit();
        QCOMPARE(startTransmit(service, 1).status(),
                 OstProto::Ack::kRpcSuccess);
        gate.go.release();
        QVERIFY(tick->wait(5000));

        QVERIFY(!benchPort(0)->isTransmitOn());
        QVERIFY(benchPort(1)->isTransmitOn());
        QCOMPARE(benchPort(1)->stopCalls(), stops);
        QCOMPARE(portStats(service, 1).tx_error(), std::string());
    }

    void durationLeavesTheLease()
    {
        testNow = 0;
        MyService service(clockNow);
        service.setSafetyPolicy(lasting(5));
        Caller a(1), b(2);
        benchPort(0)->keepTransmitting(true);
        addStream(service, 0);
        QVERIFY(acquire(service, a, {0}).has_lease_id());   // for 10 s
        ackOf(service, a, "startTransmit", ids({0}));
        ackOf(service, a, "startCapture", ids({0}));

        testNow = 5000;
        service.everySecond();

        QVERIFY(!benchPort(0)->isTransmitOn());
        QVERIFY(benchPort(0)->isCaptureOn());   // only the transmit is cut
        QCOMPARE(portStats(service, 0).state().lease_owner(),
                 std::string("ana"));
        QCOMPARE(ackOf(service, b, "startTransmit", ids({0})).error_code(),
                 std::string("port_leased"));
        QCOMPARE(ackOf(service, a, "startTransmit", ids({0})).status(),
                 OstProto::Ack::kRpcSuccess);
        QVERIFY(benchPort(0)->isTransmitOn());

        testNow = 20000;    // the same timer expires the leases
        service.everySecond();
        QVERIFY(!portStats(service, 0).state().has_lease_owner());
    }

    void startingEngineIsNotCounted()
    {
        testNow = 0;
        MyService service(clockNow);
        service.setSafetyPolicy(lasting(5));
        benchPort(0)->keepTransmitting(true);
        addStream(service, 0);
        QCOMPARE(startTransmit(service, 0).status(),
                 OstProto::Ack::kRpcSuccess);

        engineStarting = true;
        const auto restore = qScopeGuard([]() { engineStarting = false; });
        testNow = 100000;
        service.everySecond();
        QVERIFY(benchPort(0)->isTransmitOn());

        engineStarting = false;
        testNow = 104999;
        service.everySecond();
        QVERIFY(benchPort(0)->isTransmitOn());
        testNow = 105000;
        service.everySecond();
        QVERIFY(!benchPort(0)->isTransmitOn());
    }

    void cutTransmitTellsWhy()
    {
        testNow = 0;
        MyService service(clockNow);
        service.setSafetyPolicy(lasting(5));
        BenchPort *bench = benchPort(0);
        bench->keepTransmitting(true);
        addStream(service, 0);
        QCOMPARE(startTransmit(service, 0).status(),
                 OstProto::Ack::kRpcSuccess);
        QVERIFY(!portStats(service, 0).has_tx_error());

        testNow = 5000;
        service.everySecond();

        const std::string why =
            "stopped after 5 s, the limit of Safety/MaxDuration";
        QCOMPARE(portStats(service, 0).tx_error(), why);
        QVERIFY(!portStats(service, 1).has_tx_error());
        // Neither clearing the counters nor a refused start takes it away
        OstProto::PortIdList request = ids({0});
        OstProto::Ack cleared;
        service.clearStats(nullptr, &request, &cleared,
                           google::protobuf::NewCallback(&nothing));
        QCOMPARE(portStats(service, 0).tx_error(), why);
        bench->setPacketListMemoryLimit(1);
        bench->setDirty();
        QCOMPARE(startTransmit(service, 0).status(),
                 OstProto::Ack::kRpcError);
        QCOMPARE(portStats(service, 0).tx_error(), why);

        bench->setPacketListMemoryLimit(0);
        QCOMPARE(startTransmit(service, 0).status(),
                 OstProto::Ack::kRpcSuccess);
        QVERIFY(!portStats(service, 0).has_tx_error());
    }

    // It ended on its own before its term: nothing was cut
    void finishedTransmitIsNotMarkedAsCut()
    {
        testNow = 0;
        MyService service(clockNow);
        service.setSafetyPolicy(lasting(5));
        BenchPort *bench = benchPort(0);
        bench->keepTransmitting(true);
        addStream(service, 0);
        QCOMPARE(startTransmit(service, 0).status(),
                 OstProto::Ack::kRpcSuccess);
        bench->finishTransmit();

        testNow = 5000;
        service.everySecond();

        QVERIFY(!portStats(service, 0).has_tx_error());
        QCOMPARE(bench->stopCalls(), 0);
    }

    void startingEngineShorterThanTheLimitIsNotCounted()
    {
        testNow = 0;
        MyService service(clockNow);
        service.setSafetyPolicy(lasting(5));
        benchPort(0)->keepTransmitting(true);
        addStream(service, 0);
        QCOMPARE(startTransmit(service, 0).status(),
                 OstProto::Ack::kRpcSuccess);
        const auto restore = qScopeGuard([]() { engineStarting = false; });

        engineStarting = true;
        testNow = 3000;
        service.everySecond();
        engineStarting = false;
        testNow = 7999;
        service.everySecond();
        QVERIFY(benchPort(0)->isTransmitOn());
        testNow = 8000;
        service.everySecond();
        QVERIFY(!benchPort(0)->isTransmitOn());
    }

    // A build holds its port for as long as its scripts take: the other ports
    // are still cut, without waiting for it
    void buildDoesNotDelayTheCut()
    {
        testNow = 0;
        MyService service(clockNow);
        service.setSafetyPolicy(lasting(5));
        for (int id = 0; id < 2; id++) {
            benchPort(id)->keepTransmitting(true);
            addStream(service, uint(id));
            QCOMPARE(startTransmit(service, uint(id)).status(),
                     OstProto::Ack::kRpcSuccess);
        }
        benchPort(0)->finishTransmit();     // on its own, before its term
        benchPort(0)->setDirty();
        testNow = 5000;

        Gate gate(benchPort(0));    // the build stays in it
        const OstProto::BuildConfig request = buildOf(0);
        OstProto::Ack built;
        std::unique_ptr<QThread> builder(QThread::create([&]() {
            service.build(nullptr, &request, &built,
                          google::protobuf::NewCallback(&nothing));
        }));
        std::unique_ptr<QThread> tick(QThread::create(
            [&]() { service.everySecond(); }));
        const auto join = qScopeGuard([&]() {
            gate.go.release();
            builder->wait();
            tick->wait();
        });
        builder->start();
        QVERIFY(gate.entered.tryAcquire(1, 5000));
        tick->start();
        QVERIFY2(tick->wait(2000), "everySecond() waits for the build");
        QVERIFY(!benchPort(1)->isTransmitOn());
        QVERIFY(benchPort(0)->stopWanted());    // drone could not look yet

        gate.go.release();
        QVERIFY(builder->wait(5000));
        service.everySecond();
        QVERIFY(!benchPort(0)->stopWanted());
        QCOMPARE(benchPort(0)->stopCalls(), 0);
    }

    // Resolving neighbors is allowed while the port transmits, and can go
    // through its frames for long: it gives way to the cut
    void resolveGivesWayToTheCut()
    {
        testNow = 0;
        MyService service(clockNow);
        service.setSafetyPolicy(lasting(5));
        benchPort(0)->keepTransmitting(true);
        addSlowStream(service, 0);
        QCOMPARE(startTransmit(service, 0).status(),
                 OstProto::Ack::kRpcSuccess);

        const OstProto::PortIdList request = ids({0});
        OstProto::Ack ack;
        std::unique_ptr<QThread> resolver(QThread::create([&]() {
            service.resolveDeviceNeighbors(nullptr, &request, &ack,
                google::protobuf::NewCallback(&nothing));
        }));
        const auto join = qScopeGuard([&]() { resolver->wait(); });
        resolver->start();
        QThread::msleep(1000);      // of the 10 s of its frames

        testNow = 5000;
        QElapsedTimer timer;
        timer.start();
        while (benchPort(0)->isTransmitOn() && timer.elapsed() < 15000) {
            service.everySecond();
            QThread::msleep(100);
        }
        QVERIFY2(timer.elapsed() < 4000, qPrintable(
            QString("cut after %1 ms").arg(timer.elapsed())));
        QVERIFY(!benchPort(0)->isTransmitOn());
        QVERIFY(resolver->wait(5000));
        QCOMPARE(ack.status(), OstProto::Ack::kRpcError);
        QCOMPARE(ack.notes(), std::string("Port 0: neighbors not resolved: "
                                          "the port is being stopped\n"));
        QVERIFY(!benchPort(0)->stopWanted());
    }

    void expiryDoesNotDelayTheCut_data()
    {
        QTest::addColumn<QList<uint>>("leased");
        QTest::newRow("lease of the built port") << QList<uint>{1};
        QTest::newRow("lease of both ports") << QList<uint>{0, 1};
    }

    void expiryDoesNotDelayTheCut()
    {
        QFETCH(QList<uint>, leased);
        testNow = 0;
        MyService service(clockNow);
        service.setSafetyPolicy(lasting(5));
        Caller a(1), b(2), c(3);
        addStream(service, 0);
        addStream(service, 1);
        const OstProto::LeaseReply lease = acquire(service, a, leased);
        QVERIFY(lease.has_lease_id());
        benchPort(0)->keepTransmitting(true);
        QCOMPARE(ackOf(service, a, "startTransmit", ids({0})).status(),
                 OstProto::Ack::kRpcSuccess);
        ackOf(service, a, "startCapture", ids({1}));
        QVERIFY(benchPort(1)->isCaptureOn());

        Gate gate(benchPort(1));    // the build stays in it
        std::unique_ptr<QThread> builder(QThread::create(
            [&]() { ackOf(service, a, "build", buildOf(1)); }));
        std::unique_ptr<QThread> tick(QThread::create(
            [&]() { service.everySecond(); }));
        const auto join = qScopeGuard([&]() {
            gate.go.release();
            builder->wait();
            tick->wait();
        });
        builder->start();
        QVERIFY(gate.entered.tryAcquire(1, 5000));
        // The lease moves to a connection with no call running, so it expires
        QVERIFY(renew(service, b, lease.lease_id()).has_lease_id());
        testNow = 30000;    // a renewal with no term asked gets 30 s
        tick->start();
        QVERIFY2(tick->wait(2000), "everySecond() waits for the build");

        QVERIFY(!benchPort(0)->isTransmitOn());
        QVERIFY(acquire(service, c, {0}).has_lease_id());
        service.everySecond();      // tried again, and still not waited for
        QVERIFY(acquire(service, c, {1}).notes().find("being stopped")
                != std::string::npos);
        QVERIFY(benchPort(1)->isCaptureOn());

        gate.go.release();
        QVERIFY(builder->wait(5000));
        service.everySecond();
        QVERIFY(!benchPort(1)->isCaptureOn());
        QVERIFY(!benchPort(1)->stopWanted());
        QVERIFY(acquire(service, c, {1}).has_lease_id());
    }

    // Asked to stop, and stopped by the time its lock is free again: it was
    // still cut
    void cutRetriedStillTellsWhy()
    {
        testNow = 0;
        MyService service(clockNow);
        service.setSafetyPolicy(lasting(5));
        for (int id = 0; id < 2; id++) {
            benchPort(id)->keepTransmitting(true);
            addStream(service, uint(id));
            QCOMPARE(startTransmit(service, uint(id)).status(),
                     OstProto::Ack::kRpcSuccess);
        }
        stopsWhenAsked = 1;
        const auto restore = qScopeGuard([]() { stopsWhenAsked = -1; });
        testNow = 5000;

        Gate stopping(benchPort(0));    // its stop stays in it
        Gate building(benchPort(1));    // and then a build of the other one
        const OstProto::BuildConfig request = buildOf(1);
        OstProto::Ack built;
        std::unique_ptr<QThread> tick(QThread::create(
            [&]() { service.everySecond(); }));
        std::unique_ptr<QThread> builder(QThread::create([&]() {
            service.build(nullptr, &request, &built,
                          google::protobuf::NewCallback(&nothing));
        }));
        const auto join = qScopeGuard([&]() {
            stopping.go.release();
            building.go.release();
            tick->wait();
            builder->wait();
        });
        tick->start();
        QVERIFY(stopping.entered.tryAcquire(1, 5000));
        benchPort(1)->setDirty();
        builder->start();
        QVERIFY(building.entered.tryAcquire(1, 5000));
        stopping.go.release();
        QVERIFY2(tick->wait(2000), "everySecond() waits for the build");
        building.go.release();
        QVERIFY(builder->wait(5000));
        service.everySecond();

        QCOMPARE(portStats(service, 1).tx_error(), std::string(
            "stopped after 5 s, the limit of Safety/MaxDuration"));
        QVERIFY(!benchPort(1)->stopWanted());
    }

    // As above: the cut that was tried twice is written once
    void cutRetriedIsLoggedOnce()
    {
        testNow = 0;
        QTemporaryDir dir;
        MyService service(clockNow);
        service.setAuditLog(logIn(dir));
        service.setSafetyPolicy(lasting(5));
        for (int id = 0; id < 2; id++) {
            benchPort(id)->keepTransmitting(true);
            addStream(service, uint(id));
            QCOMPARE(startTransmit(service, uint(id)).status(),
                     OstProto::Ack::kRpcSuccess);
        }
        stopsWhenAsked = 1;
        const auto restore = qScopeGuard([]() { stopsWhenAsked = -1; });
        testNow = 5000;

        Gate stopping(benchPort(0));
        Gate building(benchPort(1));
        const OstProto::BuildConfig request = buildOf(1);
        OstProto::Ack built;
        std::unique_ptr<QThread> tick(QThread::create(
            [&]() { service.everySecond(); }));
        std::unique_ptr<QThread> builder(QThread::create([&]() {
            service.build(nullptr, &request, &built,
                          google::protobuf::NewCallback(&nothing));
        }));
        const auto join = qScopeGuard([&]() {
            stopping.go.release();
            building.go.release();
            tick->wait();
            builder->wait();
        });
        tick->start();
        QVERIFY(stopping.entered.tryAcquire(1, 5000));
        benchPort(1)->setDirty();
        builder->start();
        QVERIFY(building.entered.tryAcquire(1, 5000));
        stopping.go.release();
        QVERIFY2(tick->wait(2000), "everySecond() waits for the build");
        building.go.release();
        QVERIFY(builder->wait(5000));
        service.everySecond();
        service.everySecond();

        const QList<QJsonObject> stops = entries(dir, "stop");
        QCOMPARE(stops.size(), 2);
        for (const QJsonObject &stop : stops)
            QCOMPARE(stop.value("result").toString(), QString("limit"));
        QCOMPARE(stops.at(0).value("port").toInt()
                     + stops.at(1).value("port").toInt(), 1);
        QVERIFY(AuditLog::verify(dir.path()).ok);
    }

    // A port is cut while another client holds its lock: only what is written
    // about it waits for the lock
    void cutDoesNotNeedTheLock()
    {
        testNow = 0;
        QTemporaryDir dir;
        MyService service(clockNow);
        service.setAuditLog(logIn(dir));
        service.setSafetyPolicy(lasting(5));
        benchPort(0)->keepTransmitting(true);
        addStream(service, 0);
        QCOMPARE(startTransmit(service, 0).status(),
                 OstProto::Ack::kRpcSuccess);
        stopsWhenAsked = 0;
        const auto restore = qScopeGuard([]() { stopsWhenAsked = -1; });

        Reader reader(service, 0);
        QVERIFY(reader.isIn());
        testNow = 5000;
        service.everySecond();

        QVERIFY(!benchPort(0)->isTransmitOn());
        QCOMPARE(portStats(service, 0).tx_error(), std::string(
            "stopped after 5 s, the limit of Safety/MaxDuration"));
        QVERIFY(entries(dir, "stop").isEmpty());

        reader.leave();
        service.everySecond();
        service.everySecond();
        QCOMPARE(entries(dir, "stop").size(), 1);
        QCOMPARE(entries(dir, "stop").first().value("result").toString(),
                 QString("limit"));
        QCOMPARE(portStats(service, 0).tx_error(), std::string(
            "stopped after 5 s, the limit of Safety/MaxDuration"));
        QVERIFY(AuditLog::verify(dir.path()).ok);
    }

    void expiryDoesNotNeedTheLock()
    {
        testNow = 0;
        QTemporaryDir dir;
        MyService service(clockNow);
        service.setAuditLog(logIn(dir));
        Caller a(1);
        benchPort(0)->keepTransmitting(true);
        addStream(service, 0);
        QVERIFY(acquire(service, a, {0}).has_lease_id());
        QCOMPARE(ackOf(service, a, "startTransmit", ids({0})).status(),
                 OstProto::Ack::kRpcSuccess);
        stopsWhenAsked = 0;
        const auto restore = qScopeGuard([]() { stopsWhenAsked = -1; });

        Reader reader(service, 0);
        QVERIFY(reader.isIn());
        testNow = 10000;
        service.everySecond();

        QVERIFY(!benchPort(0)->isTransmitOn());
        QVERIFY(!portStats(service, 0).has_tx_error());
        QVERIFY(entries(dir, "stop").isEmpty());

        reader.leave();
        service.everySecond();
        QCOMPARE(entries(dir, "stop").size(), 1);
        QCOMPARE(entries(dir, "stop").first().value("result").toString(),
                 QString("lease_expired"));
        QVERIFY(!portStats(service, 0).has_tx_error());
        QVERIFY(AuditLog::verify(dir.path()).ok);
    }

    void takenLeaseSaysWhoWithoutTheLock()
    {
        testNow = 0;
        QTemporaryDir dir;
        MyService service(clockNow);
        service.setAuditLog(logIn(dir));
        Caller a(1), b(2);
        benchPort(0)->keepTransmitting(true);
        addStream(service, 0);
        QVERIFY(acquire(service, a, {0}).has_lease_id());
        QCOMPARE(ackOf(service, a, "startTransmit", ids({0})).status(),
                 OstProto::Ack::kRpcSuccess);
        stopsWhenAsked = 0;
        const auto restore = qScopeGuard([]() { stopsWhenAsked = -1; });

        Reader reader(service, 0);
        QVERIFY(reader.isIn());
        std::unique_ptr<QThread> taker(QThread::create(
            [&]() { takeAway(service, b, {0}); }));
        const auto join = qScopeGuard([&]() {
            reader.leave();
            taker->wait();
        });
        taker->start();     // it waits for the lock of the port
        QTRY_VERIFY(!benchPort(0)->isTransmitOn());

        reader.leave();
        QVERIFY(taker->wait(5000));
        const QList<QJsonObject> stops = entries(dir, "stop");
        QCOMPARE(stops.size(), 1);
        QCOMPARE(stops.first().value("result").toString(),
                 QString("lease_taken"));
        QCOMPARE(stops.first().value("client").toString(),
                 QString("127.0.0.1:50002"));
        QVERIFY(AuditLog::verify(dir.path()).ok);
    }

    // The term of the transmit before ends while the next one is being built
    void lateRequestDoesNotStopANewTransmit()
    {
        testNow = 0;
        MyService service(clockNow);
        service.setSafetyPolicy(lasting(5));
        BenchPort *bench = benchPort(0);
        bench->keepTransmitting(true);
        addStream(service, 0);
        QCOMPARE(startTransmit(service, 0).status(),
                 OstProto::Ack::kRpcSuccess);
        bench->finishTransmit();
        bench->setDirty();

        Gate gate(bench);       // the build of the start stays in it
        OstProto::Ack ack;
        std::unique_ptr<QThread> starter(QThread::create(
            [&]() { ack = startTransmit(service, 0); }));
        const auto join = qScopeGuard([&]() {
            gate.go.release();
            starter->wait();
        });
        starter->start();
        QVERIFY(gate.entered.tryAcquire(1, 5000));
        testNow = 5000;
        service.everySecond();
        gate.go.release();
        QVERIFY(starter->wait(5000));
        QCOMPARE(ack.status(), OstProto::Ack::kRpcSuccess);
        QVERIFY(!bench->stopWanted());

        service.everySecond();
        QVERIFY(bench->isTransmitOn());
        QVERIFY(!portStats(service, 0).has_tx_error());
        testNow = 9999;
        service.everySecond();
        QVERIFY(bench->isTransmitOn());
        testNow = 10000;
        service.everySecond();
        QVERIFY(!bench->isTransmitOn());
    }

    void startRightAfterTheCutKeepsItsTrace_data()
    {
        QTest::addColumn<bool>("fails");    // the engine, to start again
        QTest::newRow("starts") << false;
        QTest::newRow("the start fails") << true;
    }

    void startRightAfterTheCutKeepsItsTrace()
    {
        QFETCH(bool, fails);
        testNow = 0;
        QTemporaryDir dir;
        MyService service(clockNow);
        service.setAuditLog(logIn(dir));
        service.setSafetyPolicy(lasting(5));
        BenchPort *bench = benchPort(0);
        bench->keepTransmitting(true);
        addStream(service, 0);
        QCOMPARE(startTransmit(service, 0).status(),
                 OstProto::Ack::kRpcSuccess);
        stopsWhenAsked = 0;
        const auto restore = qScopeGuard([]() {
            stopsWhenAsked = -1;
            startFails = false;
        });

        Reader reader(service, 0);
        QVERIFY(reader.isIn());
        testNow = 5000;
        service.everySecond();      // asked to stop, with nothing written
        reader.leave();
        startFails = fails;
        QCOMPARE(startTransmit(service, 0).status(),
                 fails ? OstProto::Ack::kRpcError
                       : OstProto::Ack::kRpcSuccess);

        QStringList expected{"start", "stop", "start"};
        if (fails)
            expected << "stop";
        QCOMPARE(events(dir), expected);
        QCOMPARE(entries(dir, "stop").first().value("result").toString(),
                 QString("limit"));
        QCOMPARE(portStats(service, 0).tx_error(), std::string(fails
            ? "stopped after 5 s, the limit of Safety/MaxDuration" : ""));
        testNow = 9999;
        service.everySecond();
        QCOMPARE(bench->isTransmitOn(), !fails);
        QVERIFY(AuditLog::verify(dir.path()).ok);
    }

    // Asked to stop and not stopped yet: a start leaves its term and why
    void startOfARunningPortKeepsItsDeadline()
    {
        testNow = 0;
        QTemporaryDir dir;
        MyService service(clockNow);
        service.setAuditLog(logIn(dir));
        service.setSafetyPolicy(lasting(5));
        benchPort(0)->keepTransmitting(true);
        addStream(service, 0);
        QCOMPARE(startTransmit(service, 0).status(),
                 OstProto::Ack::kRpcSuccess);

        Reader reader(service, 0);
        QVERIFY(reader.isIn());
        testNow = 5000;
        service.everySecond();      // the engine takes its time to stop
        reader.leave();
        QVERIFY(benchPort(0)->isTransmitOn());
        QVERIFY(!portStats(service, 0).has_tx_error());
        QCOMPARE(startTransmit(service, 0).status(),
                 OstProto::Ack::kRpcSuccess);
        QCOMPARE(events(dir), QStringList{"start"});
        service.everySecond();

        QVERIFY(!benchPort(0)->isTransmitOn());
        QCOMPARE(events(dir), (QStringList{"start", "stop"}));
        QCOMPARE(entries(dir, "stop").first().value("result").toString(),
                 QString("limit"));
    }

    // The transmit ends right after a start looks at the port: every start in
    // the log has its stop
    void endedBeforeTheStartIsLogged()
    {
        QTemporaryDir dir;
        MyService service;
        service.setAuditLog(logIn(dir));
        benchPort(0)->keepTransmitting(true);
        addStream(service, 0);
        QCOMPARE(startTransmit(service, 0).status(),
                 OstProto::Ack::kRpcSuccess);

        endsAfterALook = 0;
        const auto restore = qScopeGuard([]() { endsAfterALook = -1; });
        QCOMPARE(startTransmit(service, 0).status(),
                 OstProto::Ack::kRpcSuccess);
        QCOMPARE(endsAfterALook.load(), -1);
        service.everySecond();

        const QStringList written = events(dir);
        for (int i = 0; i < written.size(); i++)
            QCOMPARE(written.at(i), QString(i % 2 ? "stop" : "start"));
        QCOMPARE(written.size() % 2, benchPort(0)->isTransmitOn() ? 1 : 0);
        QVERIFY(AuditLog::verify(dir.path()).ok);
    }

    void resolveGivesWayBeforeTheDevices()
    {
        MyService service;
        const OstProto::PortIdList request = ids({0});
        OstProto::Ack ack;
        // The ARP request of emuldevice.cpp (upstream) stores misaligned words,
        // where UBSan stops: with it, no device is added
#ifndef __SANITIZE_ADDRESS__
        OstProto::DeviceGroupIdList groupIds;
        groupIds.mutable_port_id()->set_id(0);
        groupIds.add_device_group_id()->set_id(1);
        OstProto::Ack added;
        service.addDeviceGroup(nullptr, &groupIds, &added,
                               google::protobuf::NewCallback(&nothing));
        OstProto::DeviceGroupConfigList groups;
        groups.mutable_port_id()->set_id(0);
        addConfig(groups, 1, 1);
        OstEmul::Ip4Emulation *ip4 =
            groups.mutable_device_group(0)->MutableExtension(OstEmul::ip4);
        ip4->set_address(0x0a000002);
        ip4->set_default_gateway(0x0a000001);
        QCOMPARE(modifyGroups(service, groups).status(),
                 OstProto::Ack::kRpcSuccess);
        service.resolveDeviceNeighbors(nullptr, &request, &ack,
            google::protobuf::NewCallback(&nothing));
        QVERIFY(benchPort(0)->emulationPackets() > 0);  // the gateway is asked
#endif
        const int sent = benchPort(0)->emulationPackets();

        benchPort(0)->setStopWanted(true);
        service.resolveDeviceNeighbors(nullptr, &request, &ack,
            google::protobuf::NewCallback(&nothing));

        QCOMPARE(benchPort(0)->emulationPackets(), sent);
        QCOMPARE(ack.status(), OstProto::Ack::kRpcError);
        QCOMPARE(ack.notes(), std::string("Port 0: neighbors not resolved: "
                                          "the port is being stopped\n"));
    }

    // An engine that did not start in time ends before drone is done with it,
    // and another client has the port transmit again
    void lateEngineDoesNotStopANewTransmit()
    {
        QTemporaryDir dir;
        MyService service;
        service.setAuditLog(logIn(dir));
        service.setEngineStartTimeout(100);
        Caller a(1), b(2);
        for (int id = 0; id < 2; id++) {
            benchPort(id)->keepTransmitting(true);
            addStream(service, uint(id));
        }
        const auto restore = qScopeGuard([]() {
            engineStarting = false;
            engineStopping = nullptr;
        });
        engineStarting = true;
        // In the stop of port 0: port 1 has been asked to stop, not yet stopped
        bool restarted = false;
        engineStopping = [&](int portId) {
            if (portId != 0 || restarted)
                return;
            restarted = true;
            engineStarting = false;
            benchPort(1)->finishTransmit();
            ackOf(service, b, "startTransmit", ids({1}));
        };

        const OstProto::Ack ack =
            ackOf(service, a, "startTransmit", ids({0, 1}));

        QVERIFY(restarted);
        QVERIFY(benchPort(1)->isTransmitOn());
        QCOMPARE(benchPort(1)->stopCalls(), 0);
        QCOMPARE(ack.notes(), std::string(
            "Port 0: the engine did not start in 0.1 s\n"
            "Port 1: the engine did not start in 0.1 s\n"));
        QList<QJsonObject> ofPort = entries(dir);
        ofPort.removeIf([](const QJsonObject &entry) {
            return entry.value("port").toInt() != 1;
        });
        QCOMPARE(ofPort.size(), 3);     // start, stop, start
        QCOMPARE(ofPort.at(1).value("result").toString(), QString("failed"));
        QCOMPARE(ofPort.at(2).value("event").toString(), QString("start"));
        QVERIFY(AuditLog::verify(dir.path()).ok);
    }

    // A lease breaks while the engine of its port starts: no engine is asked to
    // stop while it starts, and the port is stopped afterwards
    void requestDuringAStartWaits()
    {
        testNow = 0;
        QTemporaryDir dir;
        MyService service(clockNow);
        service.setAuditLog(logIn(dir));
        Caller a(1), b(2);
        benchPort(0)->keepTransmitting(true);
        addStream(service, 0);
        const OstProto::LeaseReply lease = acquire(service, a, {0});
        QVERIFY(lease.has_lease_id());
        const auto restore = qScopeGuard(
            []() { engineStartingUp = nullptr; });
        int asked = -1;
        engineStartingUp = [&]() {
            // Moved to a connection with no call running, so it expires
            renew(service, b, lease.lease_id());
            testNow = 30000;
            stopRequests = 0;
            std::unique_ptr<QThread> tick(QThread::create(
                [&]() { service.everySecond(); }));
            tick->start();
            tick->wait();
            asked = stopRequests;
        };

        ackOf(service, a, "startTransmit", ids({0}));
        QCOMPARE(asked, 0);
        service.everySecond();

        QVERIFY(!benchPort(0)->isTransmitOn());
        QCOMPARE(entries(dir, "stop").size(), 1);
        QCOMPARE(entries(dir, "stop").first().value("result").toString(),
                 QString("lease_expired"));
    }

    void startAndStopAreLogged_data()
    {
        QTest::addColumn<QString>("result");
        for (const char *result : {"completed", "stopped", "failed", "limit",
                                   "lease_expired", "lease_taken",
                                   "last_client", "drone_exit"})
            QTest::newRow(result) << QString(result);
    }

    void startAndStopAreLogged()
    {
        QFETCH(QString, result);
        testNow = 0;
        QTemporaryDir dir;
        const auto restore = qScopeGuard([]() { engineBroke = false; });
        {
            MyService service(clockNow);
            service.setAuditLog(logIn(dir));
            if (result == "limit")
                service.setSafetyPolicy(lasting(5));
            Caller a(1), b(2);
            BenchPort *bench = benchPort(0);
            bench->keepTransmitting(true);
            addStream(service, 0);
            if (result.startsWith("lease"))
                QVERIFY(acquire(service, a, {0}).has_lease_id());
            QCOMPARE(ackOf(service, a, "startTransmit", ids({0})).status(),
                     OstProto::Ack::kRpcSuccess);
            service.everySecond();
            QCOMPARE(events(dir), result.startsWith("lease")
                ? (QStringList{"lease", "start"}) : QStringList{"start"});

            if (result == "completed") {
                bench->finishTransmit();
                service.everySecond();
            } else if (result == "stopped") {
                QCOMPARE(ackOf(service, a, "stopTransmit", ids({0})).status(),
                         OstProto::Ack::kRpcSuccess);
            } else if (result == "failed") {
                engineBroke = true;
                service.everySecond();
            } else if (result == "limit") {
                testNow = 5000;
                service.everySecond();
            } else if (result == "lease_expired") {
                testNow = 10000;
                service.everySecond();
            } else if (result == "lease_taken") {
                QCOMPARE(takeAway(service, b, {0}).status(),
                         OstProto::Ack::kRpcSuccess);
            } else if (result == "last_client") {
                QCOMPARE(service.stopTransmitOnAllPorts(), 1);
            }
            if (result != "drone_exit")
                QCOMPARE(entries(dir, "stop").size(), 1);
            service.everySecond();
        }

        const QList<QJsonObject> stops = entries(dir, "stop");
        QCOMPARE(stops.size(), 1);
        const QJsonObject stop = stops.first();
        QCOMPARE(stop.value("result").toString(), result);
        QCOMPARE(stop.value("port").toInt(-1), 0);
        const QString client = result == "stopped" ? "127.0.0.1:50001"
            : result == "lease_taken" ? "127.0.0.1:50002" : "";
        QCOMPARE(stop.value("client").toString(), client);
        QCOMPARE(stop.contains("client"), !client.isEmpty());
        QCOMPARE(stop.value("error").toString(),
                 QString(result == "failed" ? "the engine broke" : ""));
        // A lease that broke is logged before anything of it is stopped
        QCOMPARE(events(dir), result.startsWith("lease")
            ? (QStringList{"lease", "start", result, "stop", "closed"})
            : (QStringList{"start", "stop", "closed"}));
        QCOMPARE(entries(dir, "closed").first().value("version").toString(),
                 QString(version));
        QVERIFY(AuditLog::verify(dir.path()).ok);
    }

    void startSaysWhatIsSent_data()
    {
        QTest::addColumn<bool>("builtFirst");
        QTest::addColumn<bool>("interleaved");
        QTest::addColumn<bool>("ethernet");
        QTest::newRow("sequential") << false << false << true;
        QTest::newRow("built before") << true << false << true;
        QTest::newRow("interleaved") << false << true << true;
        QTest::newRow("not Ethernet") << false << false << false;
    }

    void startSaysWhatIsSent()
    {
        QFETCH(bool, builtFirst);
        QFETCH(bool, interleaved);
        QFETCH(bool, ethernet);
        testNow = 0;
        QTemporaryDir dir;
        MyService service(clockNow);
        service.setAuditLog(logIn(dir));
        Caller a(1);
        if (interleaved)
            a.controller.setPeer({1, "::1", 50001});
        benchPort(0)->ethernet = ethernet;
        addFrameStream(service, 0, 1, frameTo("0a010203"));
        addFrameStream(service, 0, 2, frameTo("0a010204"));
        addFrameStream(service, 0, 3, frameTo("0a010203"));
        addFrameStream(service, 0, 4, frameTo("0a010205", "88cc"));
        // An IPv4 packet that says it is IPv6: nothing to read
        addFrameStream(service, 0, 5, frameTo("0a010206", "86dd"));
        addFrameStream(service, 0, 6, frameTo("0a010207"), false);
        if (interleaved) {
            OstProto::PortConfigList config;
            OstProto::Port *port = config.add_port();
            port->mutable_port_id()->set_id(0);
            port->set_transmit_mode(OstProto::kInterleavedTransmit);
            OstProto::Ack ack;
            service.modifyPort(nullptr, &config, &ack,
                               google::protobuf::NewCallback(&nothing));
        }
        QVERIFY(acquire(service, a, {0}).has_lease_id());
        if (builtFirst)
            QCOMPARE(ackOf(service, a, "build", buildOf(0)).status(),
                     OstProto::Ack::kRpcSuccess);
        const OstProto::Ack ack =
            ackOf(service, a, "startTransmit", ids({0}));
        QVERIFY2(ack.status() == OstProto::Ack::kRpcSuccess,
                 ack.notes().c_str());

        const QList<QJsonObject> starts = entries(dir, "start");
        QCOMPARE(starts.size(), 1);
        const QJsonObject start = starts.first();
        QCOMPARE(start.value("port").toInt(-1), 0);
        QCOMPARE(start.value("port_name").toString(),
                 QString(benchPort(0)->name()));
        QCOMPARE(start.value("engine").toString(),
                 pcapCapabilities().engineId);
        QCOMPARE(start.value("client").toString(),
                 QString(interleaved ? "[::1]:50001" : "127.0.0.1:50001"));
        QCOMPARE(start.value("owner").toString(), QString("ana"));
        QCOMPARE(start.value("mode").toString(),
                 QString(interleaved ? "interleaved" : "sequential"));
        QCOMPARE(start.value("streams").toInt(), 5);
        QCOMPARE(start.value("streams_sha256").toString(),
                 hashOfStreams(service, {1, 2, 3, 4, 5}));
        for (const char *key : {"first_target", "targets", "more_targets",
                                "non_ip", "unreadable"}) {
            QVERIFY2(start.contains(key), key);
            QCOMPARE(start.value(key).isNull(), !ethernet);
        }
        if (!ethernet)
            return;
        QCOMPARE(start.value("first_target").toString(), QString("10.1.2.3"));
        QCOMPARE(start.value("targets").toInt(), 2);
        QCOMPARE(start.value("more_targets").toBool(true), false);
        QCOMPARE(start.value("non_ip").toInt(), 1);
        QCOMPARE(start.value("unreadable").toInt(), 1);
        QVERIFY(AuditLog::verify(dir.path()).ok);
    }

    void unwritableLogRefusesStart()
    {
        QTemporaryDir dir;
        MyService service;
        service.setAuditLog(logIn(dir));
        BenchPort *bench = benchPort(0);
        bench->keepTransmitting(true);
        addStream(service, 0);
        QByteArray saved;
        QVERIFY(breakLog(dir, &saved));

        const OstProto::Ack ack = startTransmit(service, 0);

        QCOMPARE(ack.status(), OstProto::Ack::kRpcError);
        QCOMPARE(ack.notes(), std::string(
            "Port 0: the audit log cannot be written (the log file cannot be "
            "opened): nothing is sent\n"));
        QCOMPARE(bench->startCalls(), 0);
        QVERIFY(!bench->isTransmitOn());

        QVERIFY(mendLog(dir, saved));
        QCOMPARE(startTransmit(service, 0).status(),
                 OstProto::Ack::kRpcSuccess);
        QCOMPARE(bench->startCalls(), 1);
        QCOMPARE(events(dir), QStringList{"start"});
        QCOMPARE(entries(dir).first().value("lost").toInt(), 1);
        QVERIFY(AuditLog::verify(dir.path()).ok);
    }

    void stopWorksWithoutTheLog()
    {
        QTemporaryDir dir;
        MyService service;
        service.setAuditLog(logIn(dir));
        BenchPort *bench = benchPort(0);
        bench->keepTransmitting(true);
        addStream(service, 0);
        QCOMPARE(startTransmit(service, 0).status(),
                 OstProto::Ack::kRpcSuccess);
        QByteArray saved;
        QVERIFY(breakLog(dir, &saved));

        stopOne(service, 0);

        QVERIFY(!bench->isTransmitOn());
        QVERIFY(mendLog(dir, saved));
        service.everySecond();  // the lost stop is not tried again
        QCOMPARE(events(dir), QStringList{"start"});
        QCOMPARE(startTransmit(service, 0).status(),
                 OstProto::Ack::kRpcSuccess);
        QCOMPARE(events(dir), (QStringList{"start", "start"}));
        QCOMPARE(entries(dir).last().value("lost").toInt(), 1);
        QVERIFY(AuditLog::verify(dir.path()).ok);
    }

    // What ended on its own is not put down to who stopped it afterwards
    void lateStopIsNotTheCause_data()
    {
        QTest::addColumn<QString>("late");
        for (const char *late : {"client", "last_client", "lease_taken",
                                 "lease_expired", "limit"})
            QTest::newRow(late) << QString(late);
    }

    void lateStopIsNotTheCause()
    {
        QFETCH(QString, late);
        testNow = 0;
        QTemporaryDir dir;
        MyService service(clockNow);
        service.setAuditLog(logIn(dir));
        if (late == "limit")
            service.setSafetyPolicy(lasting(5));
        Caller a(1), b(2);
        benchPort(0)->keepTransmitting(true);
        addStream(service, 0);
        if (late.startsWith("lease"))
            QVERIFY(acquire(service, a, {0}).has_lease_id());
        QCOMPARE(ackOf(service, a, "startTransmit", ids({0})).status(),
                 OstProto::Ack::kRpcSuccess);
        benchPort(0)->finishTransmit();

        if (late == "client")
            ackOf(service, a, "stopTransmit", ids({0}));
        else if (late == "last_client")
            service.stopTransmitOnAllPorts();
        else if (late == "lease_taken")
            takeAway(service, b, {0});
        else {
            testNow = 10000;
            service.everySecond();
        }

        const QList<QJsonObject> stops = entries(dir, "stop");
        QCOMPARE(stops.size(), 1);
        QCOMPARE(stops.first().value("result").toString(),
                 QString("completed"));
        QVERIFY(!stops.first().contains("client"));
        QVERIFY(AuditLog::verify(dir.path()).ok);
    }

    void failedStartIsClosed_data()
    {
        QTest::addColumn<bool>("refuses");  // or else never gets going
        QTest::addColumn<bool>("preparing"); // as it stays after failing
        QTest::addColumn<QString>("error");
        QTest::newRow("start fails")
            << true << false << QString("the engine said no");
        QTest::newRow("start fails and stays preparing")
            << true << true << QString("the engine said no");
        QTest::newRow("engine does not start in time")
            << false << false << QString("the engine did not start in 0.1 s");
    }

    void failedStartIsClosed()
    {
        QFETCH(bool, refuses);
        QFETCH(bool, preparing);
        QFETCH(QString, error);
        QTemporaryDir dir;
        MyService service;
        service.setAuditLog(logIn(dir));
        service.setEngineStartTimeout(100);
        benchPort(0)->keepTransmitting(true);
        addStream(service, 0);
        const auto restore = qScopeGuard([]() {
            engineRefusesStart = false;
            engineStarting = false;
            engineStaysPreparing = false;
        });
        engineRefusesStart = refuses;
        engineStarting = !refuses;
        engineStaysPreparing = preparing;

        QCOMPARE(startTransmit(service, 0).status(),
                 OstProto::Ack::kRpcError);

        QCOMPARE(events(dir), (QStringList{"start", "stop"}));
        const QJsonObject stop = entries(dir, "stop").first();
        QCOMPARE(stop.value("result").toString(), QString("failed"));
        QCOMPARE(stop.value("error").toString(), error);
        QVERIFY(AuditLog::verify(dir.path()).ok);
    }

    void runningPortIsNotLoggedTwice()
    {
        QTemporaryDir dir;
        MyService service;
        service.setAuditLog(logIn(dir));
        BenchPort *bench = benchPort(0);
        bench->keepTransmitting(true);
        addStream(service, 0);
        QCOMPARE(startTransmit(service, 0).status(),
                 OstProto::Ack::kRpcSuccess);
        QCOMPARE(startTransmit(service, 0).status(),
                 OstProto::Ack::kRpcSuccess);
        QCOMPARE(events(dir), QStringList{"start"});

        // Ended and started again before the timer looked
        bench->finishTransmit();
        QCOMPARE(startTransmit(service, 0).status(),
                 OstProto::Ack::kRpcSuccess);

        QCOMPARE(events(dir), (QStringList{"start", "stop", "start"}));
        QCOMPARE(entries(dir, "stop").first().value("result").toString(),
                 QString("completed"));
        QVERIFY(AuditLog::verify(dir.path()).ok);
    }

    void refusalsAreLogged_data()
    {
        QTest::addColumn<QString>("cause");
        QTest::addColumn<QString>("prefix");    // of what the client gets
        QTest::addColumn<QString>("reason");    // empty: whatever follows it
        QTest::newRow("no port") << QString("no port")
            << QString("Port 9 start transmit: ") << QString("invalid port");
        // The owner may hold what ends a prefix
        QTest::newRow("leased") << QString("leased") << QString("Port 0: ")
            << QString("leased by \"ana: port 2\"");
        QTest::newRow("lost") << QString("lost") << QString("Port 0: ")
            << QString("the lease expired or was taken away");
        QTest::newRow("limit") << QString("limit") << QString("Port 0: ")
            << QString();
    }

    void refusalsAreLogged()
    {
        QFETCH(QString, cause);
        QFETCH(QString, prefix);
        QFETCH(QString, reason);
        testNow = 0;
        QTemporaryDir dir;
        MyService service(clockNow);
        service.setAuditLog(logIn(dir));
        if (cause == "limit") {
            SafetyPolicy policy;
            policy.maxPacketsPerSec = 0.5;  // the stream sends 1
            service.setSafetyPolicy(policy);
        }
        Caller a(1), b(2);
        addStream(service, 0);
        if (cause == "leased" || cause == "lost") {
            OstProto::LeaseRequest request = leaseOf({0});
            request.set_owner("ana: port 2");
            QVERIFY(leaseReply(service, a, request).has_lease_id());
        }
        if (cause == "lost")
            takeAway(service, b, {0});
        Caller &caller = cause == "lost" ? a : b;
        const uint port = cause == "no port" ? 9 : 0;

        // The port twice in one call: one entry
        const OstProto::Ack ack =
            ackOf(service, caller, "startTransmit", ids({port, port}));

        QCOMPARE(ack.status(), OstProto::Ack::kRpcError);
        const QString notes = QString::fromStdString(ack.notes());
        QVERIFY2(notes.startsWith(prefix), ack.notes().c_str());
        if (reason.isEmpty()) {
            reason = notes.mid(prefix.size()).chopped(1);
            QVERIFY2(reason.contains("Safety/"), ack.notes().c_str());
        }
        QCOMPARE(notes, prefix + reason + "\n");
        const QList<QJsonObject> refusals = entries(dir, "refused");
        QCOMPARE(refusals.size(), 1);
        const QJsonObject refused = refusals.first();
        QCOMPARE(refused.value("port").toInt(-1), int(port));
        QCOMPARE(refused.value("client").toString(),
                 QString(cause == "lost" ? "127.0.0.1:50001"
                                         : "127.0.0.1:50002"));
        QCOMPARE(refused.value("reason").toString(), reason);
        QVERIFY(entries(dir, "start").isEmpty());
        QVERIFY(AuditLog::verify(dir.path()).ok);
    }

    // The clients of this repository build the list before they start: what a
    // limit refuses is seen there first
    void refusedBuildIsLogged_data()
    {
        QTest::addColumn<QString>("cause");
        QTest::addColumn<QString>("logged");    // in the reason; empty: not
        QTest::newRow("rate") << QString("rate")
            << QString("Safety/MaxPacketRate");
        QTest::newRow("target") << QString("target")
            << QString("192.0.2.2, which is not in Safety/AllowedTargets");
        QTest::newRow("memory") << QString("memory") << QString();
        QTest::newRow("leased") << QString("leased") << QString();
    }

    void refusedBuildIsLogged()
    {
        QFETCH(QString, cause);
        QFETCH(QString, logged);
        testNow = 0;
        QTemporaryDir dir;
        MyService service(clockNow);
        service.setAuditLog(logIn(dir));
        SafetyPolicy policy;
        if (cause == "rate")
            policy.maxPacketsPerSec = 0.5;  // the stream sends 1
        if (cause == "target")
            policy.targets.append(QHostAddress::parseSubnet("10.0.0.0/8"));
        service.setSafetyPolicy(policy);
        if (cause == "memory")
            benchPort(0)->setPacketListMemoryLimit(1);
        Caller a(1), b(2);
        addFrameStream(service, 0, 1, frameTo("c0000202"));
        if (cause == "leased")
            QVERIFY(leaseReply(service, a, leaseOf({0})).has_lease_id());

        const OstProto::Ack ack = ackOf(service, b, "build", buildOf(0));

        QCOMPARE(ack.status(), OstProto::Ack::kRpcError);
        const QList<QJsonObject> refusals = entries(dir, "refused");
        if (logged.isEmpty()) {
            QVERIFY(refusals.isEmpty());
            return;
        }
        QCOMPARE(refusals.size(), 1);
        const QJsonObject refused = refusals.first();
        QCOMPARE(refused.value("port").toInt(-1), 0);
        QCOMPARE(refused.value("client").toString(),
                 QString("127.0.0.1:50002"));
        const QString reason = refused.value("reason").toString();
        QVERIFY2(reason.contains(logged), qPrintable(reason));
        QCOMPARE(QString::fromStdString(ack.notes()),
                 "Port 0: " + reason + "\n");

        // A start after it is another try
        startTransmit(service, 0);
        QCOMPARE(entries(dir, "refused").size(), 2);
        QVERIFY(entries(dir, "start").isEmpty());
        QVERIFY(AuditLog::verify(dir.path()).ok);
    }

    void repeatedRefusalsAreCounted()
    {
        testNow = 0;
        QTemporaryDir dir;
        MyService service(clockNow);
        service.setAuditLog(logIn(dir, clockNow));
        for (int i = 0; i < 70; i++)
            startTransmit(service, 9);
        QCOMPARE(entries(dir, "refused").size(), 60);

        testNow = 60000;
        service.everySecond();

        QCOMPARE(entries(dir, "refused").size(), 61);
        QCOMPARE(entries(dir, "refused").last().value("skipped").toInt(), 10);
        QVERIFY(AuditLog::verify(dir.path()).ok);
    }

    // The limit is per address, not per connection (auditlog.h)
    void newPortIsNotANewClient()
    {
        testNow = 0;
        QTemporaryDir dir;
        MyService service(clockNow);
        service.setAuditLog(logIn(dir, clockNow));
        quint64 connection = 0;
        const auto refuse = [&](const QString &address, int times) {
            for (int i = 0; i < times; i++) {
                Caller caller(++connection);
                caller.controller.setPeer(
                    {connection, address, quint16(50000 + connection)});
                ackOf(service, caller, "startTransmit", ids({9}));
            }
        };

        refuse("192.0.2.1", 70);
        QCOMPARE(entries(dir, "refused").size(), 60);

        // Two addresses of one /64, one of them with its scope
        refuse("2001:db8::1", 40);
        refuse("2001:db8::2%1", 40);
        QCOMPARE(entries(dir, "refused").size(), 120);

        refuse("2001:db8:0:1::1", 1);
        QCOMPARE(entries(dir, "refused").size(), 121);
        QVERIFY(AuditLog::verify(dir.path()).ok);
    }

    // Who has no token may try from any number of addresses
    void failedLoginsShareOneCount()
    {
        testNow = 0;
        QTemporaryDir dir;
        MyService service(clockNow);
        service.setAuditLog(logIn(dir, clockNow));
        service.setRpcTokens({"s3cret"});

        for (int i = 1; i <= 70; i++) {
            Caller caller(i);
            caller.controller.setPeer(
                {quint64(i), QString("192.0.2.%1").arg(i), 50000});
            QVERIFY(logInWith(service, caller, "guess").auth_failed());
        }

        QCOMPARE(entries(dir, "auth_failed").size(), 60);
        QCOMPARE(entries(dir, "auth_failed").first().value("client").toString(),
                 QString("192.0.2.1:50000"));
    }

    // A stop asks all its ports first and completes them one by one
    void stopOfANewTransmitSaysWho_data()
    {
        QTest::addColumn<bool>("lastClient");   // or else client A
        QTest::newRow("client") << false;
        QTest::newRow("last client") << true;
    }

    void stopOfANewTransmitSaysWho()
    {
        QFETCH(bool, lastClient);
        QTemporaryDir dir;
        MyService service;
        service.setAuditLog(logIn(dir));
        Caller a(1), b(2);
        for (int id = 0; id < 2; id++) {
            benchPort(id)->keepTransmitting(true);
            addStream(service, uint(id));
        }
        QCOMPARE(ackOf(service, a, "startTransmit", ids({0, 1})).status(),
                 OstProto::Ack::kRpcSuccess);

        // While port 0 completes its stop, port 1 ends on its own and B
        // starts it again
        bool restarted = false;
        const auto restore = qScopeGuard([]() { engineStopping = nullptr; });
        engineStopping = [&](int portId) {
            if (portId != 0 || restarted)
                return;
            restarted = true;
            benchPort(1)->finishTransmit();
            ackOf(service, b, "startTransmit", ids({1}));
        };
        if (lastClient)
            service.stopTransmitOnAllPorts();
        else
            ackOf(service, a, "stopTransmit", ids({0, 1}));

        QVERIFY(restarted);
        QCOMPARE(benchPort(1)->startCalls(), 2);
        QList<QJsonObject> stops = entries(dir, "stop");
        stops.removeIf([](const QJsonObject &stop) {
            return stop.value("port").toInt() != 1;
        });
        QCOMPARE(stops.size(), 2);
        QCOMPARE(stops.last().value("result").toString(),
                 QString(lastClient ? "last_client" : "stopped"));
        QCOMPARE(stops.last().value("client").toString(),
                 QString(lastClient ? "" : "127.0.0.1:50001"));
        QVERIFY(AuditLog::verify(dir.path()).ok);
    }

    void leasesAreLogged()
    {
        testNow = 0;
        QTemporaryDir dir;
        MyService service(clockNow);
        service.setAuditLog(logIn(dir));
        Caller a(1), b(2);

        const std::string id = acquire(service, a, {0, 1}).lease_id();
        QVERIFY(!id.empty());
        QVERIFY(renew(service, a, id).has_lease_id());  // not a new one
        QCOMPARE(release(service, a, id).status(), OstProto::Ack::kRpcSuccess);
        QCOMPARE(release(service, a, id).status(), OstProto::Ack::kRpcError);
        QVERIFY(acquire(service, a, {1}).has_lease_id());
        QCOMPARE(acquire(service, b, {1}).error_code(),
                 std::string("port_leased"));
        testNow = 10000;
        service.everySecond();
        QVERIFY(acquire(service, a, {0}).has_lease_id());
        QCOMPARE(takeAway(service, b, {0}).status(),
                 OstProto::Ack::kRpcSuccess);

        const QStringList expected{"lease", "lease_released", "lease",
            "lease_expired", "lease", "lease_taken"};
        QCOMPARE(events(dir), expected);
        const QList<QJsonArray> ports{{0, 1}, {0, 1}, {1}, {1}, {0}, {0}};
        const QStringList clients{"127.0.0.1:50001", "127.0.0.1:50001",
            "127.0.0.1:50001", "", "127.0.0.1:50001", "127.0.0.1:50002"};
        const QList<QJsonObject> all = entries(dir);
        for (int i = 0; i < all.size(); i++) {
            const QJsonObject &entry = all.at(i);
            QCOMPARE(entry.value("ports").toArray(), ports.at(i));
            QCOMPARE(entry.value("owner").toString(), QString("ana"));
            QCOMPARE(entry.value("client").toString(), clients.at(i));
            QCOMPARE(entry.contains("client"), !clients.at(i).isEmpty());
            QCOMPARE(entry.value("ttl_ms").toInt(),
                     expected.at(i) == "lease" ? 10000 : 0);
        }

        // Granted and taken back at once: never a lease
        benchPort(0)->keepTransmitting(true);
        addStream(service, 0);
        QCOMPARE(startTransmit(service, 0).status(),
                 OstProto::Ack::kRpcSuccess);
        QCOMPARE(acquire(service, a, {0}).error_code(),
                 std::string("port_busy"));
        QCOMPARE(events(dir), expected + QStringList{"start"});
        QVERIFY(AuditLog::verify(dir.path()).ok);
    }

    void failedLoginIsLogged_data()
    {
        QTest::addColumn<QByteArray>("token");
        QTest::addColumn<QString>("clientVersion");
        QTest::addColumn<bool>("logged");
        QTest::newRow("wrong token")
            << QByteArray("guess") << QString(version) << true;
        QTest::newRow("no token") << QByteArray() << QString(version) << true;
        QTest::newRow("right token")
            << QByteArray("s3cret") << QString(version) << false;
        QTest::newRow("right token, wrong version")
            << QByteArray("s3cret") << QString("99.0") << false;
    }

    void failedLoginIsLogged()
    {
        QFETCH(QByteArray, token);
        QFETCH(QString, clientVersion);
        QFETCH(bool, logged);
        QTemporaryDir dir;
        MyService service;
        service.setAuditLog(logIn(dir));
        service.setRpcTokens({"s3cret"});
        Caller a(1);

        logInWith(service, a, token, qPrintable(clientVersion));

        QCOMPARE(events(dir), logged ? QStringList{"auth_failed"}
                                     : QStringList());
        if (logged)
            QCOMPARE(entries(dir).first().value("client").toString(),
                     QString("127.0.0.1:50001"));
    }

    // The pause after a wrong token (rpc/authpause.h)
    void rightTokenDuringThePauseIsRefused()
    {
        testNow = 0;
        QTemporaryDir dir;
        MyService service(clockNow);
        service.setAuditLog(logIn(dir, clockNow));
        service.setRpcTokens({"s3cret"});
        Caller a(1);

        for (qint64 now : {0, 1000, 3000, 7000}) {  // pauses of 1, 2, 4, 8 s
            testNow = now;
            const auto reply = logInWith(service, a, "guess");
            QVERIFY(reply.auth_failed());
            QVERIFY(!reply.has_retry_after_sec());
        }

        Caller b(2);
        const auto refused = logInWith(service, b, "s3cret");
        QCOMPARE(refused.result(),
                 OstProto::VersionCompatibility::kIncompatible);
        QVERIFY(refused.auth_failed());
        QCOMPARE(refused.retry_after_sec(), 8u);
        QCOMPARE(refused.notes(), std::string(
            "Too many wrong tokens from this address: wait 8 s"));
        QVERIFY(b.controller.Disconnect());

        // Another address does not wait
        Caller other(3);
        other.controller.setPeer({3, "192.0.2.1", quint16(50003)});
        QCOMPARE(logInWith(service, other, "s3cret").result(),
                 OstProto::VersionCompatibility::kCompatible);

        testNow = 15000;
        Caller c(4);
        QCOMPARE(logInWith(service, c, "s3cret").result(),
                 OstProto::VersionCompatibility::kCompatible);

        // Only the refusal for the pause says how long it was
        const QList<QJsonObject> failures = entries(dir, "auth_failed");
        QCOMPARE(failures.size(), 5);
        for (int i = 0; i < 4; i++)
            QVERIFY(!failures.at(i).contains("wait_s"));
        QCOMPARE(failures.at(4).value("wait_s").toInt(), 8);
    }

    void missingTokenIsNotAFailure()
    {
        testNow = 0;
        MyService service(clockNow);
        service.setRpcTokens({"s3cret"});
        Caller a(1);
        const auto withoutToken = [&]() {
            return logInWith(service, a, {}).SerializeAsString();
        };

        for (int i = 0; i < 3; i++)
            QCOMPARE(withoutToken(), refusalOfMissingToken());
        QCOMPARE(logInWith(service, a, "s3cret").result(),
                 OstProto::VersionCompatibility::kCompatible);

        for (int i = 0; i < 3; i++)
            QCOMPARE(withoutToken(), refusalOfMissingToken());
        QVERIFY(!logInWith(service, a, "guess").has_retry_after_sec());
        // During the pause: the same reply, and it neither adds nor clears
        QCOMPARE(withoutToken(), refusalOfMissingToken());
        QCOMPARE(logInWith(service, a, "s3cret").retry_after_sec(), 1u);
        testNow = 1000;
        QCOMPARE(logInWith(service, a, "s3cret").result(),
                 OstProto::VersionCompatibility::kCompatible);
    }

    // Each connection has its thread: only one guess is looked at per pause
    void parallelGuessesCountOne()
    {
        testNow = 0;
        MyService service(clockNow);
        service.setRpcTokens({"s3cret"});
        std::atomic<int> looked{0}, paused{0};
        QSemaphore go;
        QList<QThread*> threads;
        for (int i = 0; i < 32; i++)
            threads.append(QThread::create([&, i]() {
                Caller caller(i + 1);
                go.acquire();
                const auto reply = logInWith(service, caller,
                    "guess-" + QByteArray::number(i));
                if (reply.has_retry_after_sec())
                    paused++;
                else if (reply.auth_failed())
                    looked++;
            }));
        for (QThread *thread : std::as_const(threads))
            thread->start();
        go.release(int(threads.size()));
        for (QThread *thread : std::as_const(threads))
            thread->wait();
        qDeleteAll(threads);

        QCOMPARE(looked.load(), 1);
        QCOMPARE(paused.load(), 31);
    }

    void noTokenNoPause()
    {
        testNow = 0;
        MyService service(clockNow);
        Caller a(1);
        for (const QByteArray &token : {QByteArray("guess"),
                 QByteArray("another guess"), QByteArray()}) {
            const auto reply = logInWith(service, a, token);
            QCOMPARE(reply.result(),
                     OstProto::VersionCompatibility::kCompatible);
            QVERIFY(!reply.has_retry_after_sec());
        }
    }

    // Any client may download what another one captured
    void capturesAreLogged()
    {
        testNow = 0;
        QTemporaryDir dir;
        MyService service(clockNow);
        service.setAuditLog(logIn(dir));
        Caller a(1), b(2), c(3);

        ackOf(service, a, "startCapture", ids({0}));
        ackOf(service, b, "startCapture", ids({0}));    // running already
        QVERIFY(download(service, b, 0));
        QVERIFY(!download(service, c, 9));
        QVERIFY(acquire(service, a, {0}).has_lease_id());
        ackOf(service, a, "startCapture", ids({0}));
        QVERIFY(download(service, a, 0));
        ackOf(service, b, "startCapture", ids({0}));
        QVERIFY(download(service, b, 0));

        QCOMPARE(events(dir), (QStringList{"capture_start", "capture_read",
            "lease", "capture_start", "capture_read", "capture_start",
            "capture_read"}));
        QList<QJsonObject> captures = entries(dir);
        captures.removeAt(2);   // the lease
        const QList<int> connections{1, 2, 1, 1, 2, 2};
        for (int i = 0; i < captures.size(); i++) {
            const QJsonObject &entry = captures.at(i);
            QCOMPARE(entry.value("port").toInt(-1), 0);
            QCOMPARE(entry.value("client").toString(),
                     QString("127.0.0.1:%1").arg(50000 + connections.at(i)));
            // Of another one's lease only
            QCOMPARE(entry.value("owner").toString(),
                     QString(i >= 4 ? "ana" : ""));
            QCOMPARE(entry.contains("owner"), i >= 4);
        }
        QVERIFY(AuditLog::verify(dir.path()).ok);

        // The log does not stand in the way of a capture
        QByteArray saved;
        QVERIFY(breakLog(dir, &saved));
        QCOMPARE(ackOf(service, a, "startCapture", ids({0})).status(),
                 OstProto::Ack::kRpcSuccess);
        QVERIFY(benchPort(0)->isCaptureOn());
        QVERIFY(download(service, a, 0));
        QVERIFY(!benchPort(0)->isCaptureOn());
    }

    void tokenAndLeaseIdNeverWritten()
    {
        testNow = 0;
        QTemporaryDir dir;
        MyService service(clockNow);
        service.setAuditLog(logIn(dir));
        const QByteArray token = "s3cret-of-this-test";
        const QByteArray guess = "guess-of-this-test";
        service.setRpcTokens({token});
        Caller a(1), b(2);
        benchPort(0)->keepTransmitting(true);
        addStream(service, 0);

        logInWith(service, b, guess);
        logInWith(service, a, token);   // refused: the pause
        testNow = 1000;
        logInWith(service, a, token);
        const std::string id = acquire(service, a, {0}).lease_id();
        QVERIFY(!id.empty());
        QVERIFY(renew(service, a, id).has_lease_id());
        ackOf(service, a, "startTransmit", ids({0}));
        ackOf(service, b, "startTransmit", ids({0}));
        ackOf(service, a, "startCapture", ids({0}));
        QVERIFY(download(service, a, 0));
        release(service, a, id);
        release(service, a, id);    // no such lease by now

        QCOMPARE(events(dir), (QStringList{"auth_failed", "auth_failed",
            "lease", "start", "refused", "capture_start", "capture_read",
            "lease_released"}));
        const QByteArray bytes = logBytes(dir);
        for (const QByteArray &secret :
                 {token, guess, QByteArray::fromStdString(id)}) {
            for (const QByteArray &form : {secret, secret.toHex(),
                     secret.toHex().toUpper(),
                     secret.toBase64(QByteArray::OmitTrailingEquals),
                     secret.toBase64(QByteArray::Base64UrlEncoding
                                     | QByteArray::OmitTrailingEquals)})
                QVERIFY2(!bytes.contains(form), form.toHex().constData());
        }
    }

    void noLogChangesNothing()
    {
        MyService service;
        benchPort(0)->keepTransmitting(true);
        addFrameStream(service, 0, 1, frameTo("0a010203"));
        QCOMPARE(startTransmit(service, 0).status(),
                 OstProto::Ack::kRpcSuccess);
        QVERIFY(!benchPort(0)->targetSummary());
        service.everySecond();
        stopOne(service, 0);
        QVERIFY(!benchPort(0)->isTransmitOn());
    }

    void astfNeedsALease()
    {
        QTemporaryDir dir;
        MyService service;
        AstfServer server;
        service.setAuditLog(logIn(dir));
        Caller a(1);

        const OstProto::Ack ack = startAstf(service, a);

        QCOMPARE(ack.status(), OstProto::Ack::kRpcError);
        QCOMPARE(ack.error_code(), "lease_required");
        QCOMPARE(ack.notes(), "Port 0: TCP connections need a lease of the "
                              "port\n");
        QCOMPARE(benchPort(0)->startCalls(), 0);
        QCOMPARE(events(dir), QStringList{"refused"});
    }

    void astfNeedsTheWholeServer_data()
    {
        QTest::addColumn<QString>("how");
        QTest::addColumn<QString>("code");
        QTest::addColumn<QString>("note");

        const QString release("Port 0: TCP connections take the whole server: "
                              "port 1 has to be released\n");
        QTest::newRow("the other one leased")
            << "leased" << "port_leased" << release;
        QTest::newRow("the other one of the caller")
            << "own" << "port_leased" << release;
        QTest::newRow("the other one transmits")
            << "transmits" << "" << "Port 0: port 1 is transmitting\n";
        QTest::newRow("the other one starts")
            << "starts" << "" << "Port 0: port 1 is transmitting\n";
        QTest::newRow("the named one transmits")
            << "named" << "" << "Port 0: port 0 is transmitting\n";
        // and not that port 1, which shows them too, transmits
        QTest::newRow("the named one has connections")
            << "connections" << "" << "Port 0: the TCP connections of port 0 "
                                      "take the whole server\n";
    }

    void astfNeedsTheWholeServer()
    {
        QFETCH(QString, how);
        QFETCH(QString, code);
        QFETCH(QString, note);
        QTemporaryDir dir;
        MyService service;
        AstfServer server;
        service.setAuditLog(logIn(dir));
        Caller a(1), b(2);
        const uint busy = how == "named" || how == "connections" ? 0 : 1;
        addStream(service, busy);
        QVERIFY(acquire(service, a, {0}).has_lease_id());
        if (how == "connections")
            QCOMPARE(startAstf(service, a).status(),
                     OstProto::Ack::kRpcSuccess);
        else if (how == "leased")
            QVERIFY(acquire(service, b, {1}).has_lease_id());
        else if (how == "own")
            QVERIFY(acquire(service, a, {1}).has_lease_id());
        else if (how != "starts")
            QCOMPARE(ackOf(service, a, "startTransmit", ids({busy})).status(),
                     OstProto::Ack::kRpcSuccess);
        std::unique_ptr<QThread> starting;
        if (how == "starts") {
            engineStarting = true;
            starting.reset(QThread::create(
                [&service]() { startTransmit(service, 1); }));
            starting->start();
            QTRY_COMPARE(benchPort(1)->startCalls(), 1);
        }
        const auto restore = qScopeGuard([&]() {
            engineStarting = false;
            if (starting)
                starting->wait();
        });
        const int starts = benchPort(int(busy))->startCalls();
        const qsizetype logged = entries(dir, "start").size();

        const OstProto::Ack ack = startAstf(service, a);

        QCOMPARE(ack.status(), OstProto::Ack::kRpcError);
        QCOMPARE(QString::fromStdString(ack.error_code()), code);
        QCOMPARE(QString::fromStdString(ack.notes()), note);
        QCOMPARE(benchPort(int(busy))->startCalls(), starts);
        QCOMPARE(entries(dir, "start").size(), logged);
        QCOMPARE(entries(dir, "refused").size(), 1);
    }

    void astfAfterALostLease()
    {
        testNow = 0;
        MyService service(clockNow);
        AstfServer server;
        Caller a(1);
        QVERIFY(acquire(service, a, {0, 1}).has_lease_id());
        testNow = 10000;
        service.expireLeases();
        QVERIFY(acquire(service, a, {0}).has_lease_id());

        const OstProto::Ack ack = startAstf(service, a);

        QVERIFY2(ack.status() == OstProto::Ack::kRpcSuccess,
                 ack.notes().c_str());
    }

    void astfWaitsForNobodyToSlipIn()
    {
        MyService service;
        AstfServer server;
        Caller a(1), b(2);
        QVERIFY(acquire(service, a, {0}).has_lease_id());
        std::unique_ptr<QThread> other;
        OstProto::LeaseReply reply;
        bool waited = false;
        engineStartingUp = [&]() {
            other.reset(QThread::create(
                [&]() { reply = acquire(service, b, {1}); }));
            other->start();
            waited = !other->wait(300);
        };

        const OstProto::Ack ack = startAstf(service, a);

        QVERIFY2(ack.status() == OstProto::Ack::kRpcSuccess,
                 ack.notes().c_str());
        QVERIFY(other && other->wait(5000));
        QVERIFY(waited);
        QCOMPARE(reply.error_code(), "port_busy");
    }

    void stlWhileAstfRefused_data()
    {
        QTest::addColumn<uint>("port");
        QTest::addColumn<bool>("starting");
        for (uint port : {0u, 1u}) {
            QTest::addRow("port %u, running", port) << port << false;
            QTest::addRow("port %u, starting", port) << port << true;
        }
    }

    void stlWhileAstfRefused()
    {
        QFETCH(uint, port);
        QFETCH(bool, starting);
        QTemporaryDir dir;
        MyService service;
        AstfServer server;
        service.setAuditLog(logIn(dir));
        Caller a(1);
        addStream(service, port);
        QVERIFY(acquire(service, a, {0}).has_lease_id());
        engineStarting = starting;
        OstProto::Ack connections;
        std::unique_ptr<QThread> astf(QThread::create(
            [&]() { connections = startAstf(service, a); }));
        astf->start();
        const auto restore = qScopeGuard([&]() {
            engineStarting = false;
            astf->wait();
        });
        QTRY_VERIFY(benchPort(0)->isTransmitOn());
        if (!starting)
            QVERIFY(astf->wait(5000));
        const int starts = benchPort(int(port))->startCalls();

        const OstProto::Ack ack = ackOf(service, a, "startTransmit",
                                        ids({port}));

        QCOMPARE(ack.status(), OstProto::Ack::kRpcError);
        QCOMPARE(ack.notes(), "Port " + std::to_string(port) + ": the TCP "
                 "connections of port 0 take the whole server\n");
        QCOMPARE(benchPort(int(port))->startCalls(), starts);
        QCOMPARE(entries(dir, "start").size(), 1);
        QCOMPARE(entries(dir, "stop").size(), 0);
    }

    void stopOnAnyPortStopsAstf_data()
    {
        QTest::addColumn<uint>("port");
        QTest::newRow("its own") << 0u;
        QTest::newRow("another one of the server") << 1u;
    }

    void stopOnAnyPortStopsAstf()
    {
        QFETCH(uint, port);
        QTemporaryDir dir;
        MyService service;
        AstfServer server;
        service.setAuditLog(logIn(dir));
        Caller a(1), b(2);
        QVERIFY(acquire(service, a, {0}).has_lease_id());
        QCOMPARE(startAstf(service, a).status(), OstProto::Ack::kRpcSuccess);
        QVERIFY(portStats(service, 1).state().is_transmit_on());
        QCOMPARE(portStats(service, 0).astf().attempted(), 7u);
        QVERIFY(!portStats(service, 1).has_astf());

        QCOMPARE(ackOf(service, b, "stopTransmit", ids({port})).status(),
                 OstProto::Ack::kRpcSuccess);

        QVERIFY(!benchPort(0)->isTransmitOn());
        QVERIFY(!portStats(service, 1).state().is_transmit_on());
        QCOMPARE(events(dir), (QStringList{"lease", "start", "stop"}));
        const QJsonObject start = entries(dir, "start").first();
        QCOMPARE(start.value("port").toInt(), 0);
        QCOMPARE(start.value("engine").toString(), "trex-astf");
        QCOMPARE(start.value("ports").toArray(), (QJsonArray{0, 1}));
        QCOMPARE(start.value("astf").toObject(), (QJsonObject{
            {"client_net", "16.0.0.0/24"}, {"server_net", "48.0.0.0/24"},
            {"connections_per_sec", 100}, {"duration_sec", 10},
            {"request_bytes", 100}, {"response_bytes", 1000},
            {"server_port", 80}}));
        for (const char *none : {"mode", "streams", "streams_sha256",
                 "first_target", "targets", "more_targets", "non_ip",
                 "unreadable"})
            QVERIFY2(start.value(none).isNull(), none);
        const QJsonObject stop = entries(dir, "stop").first();
        QCOMPARE(stop.value("port").toInt(), 0);
        QCOMPARE(stop.value("result").toString(), "stopped");
        QCOMPARE(stop.value("client").toString(), "127.0.0.1:50002");
        QVERIFY(AuditLog::verify(dir.path()).ok);
    }

    // A stop through another port is of the start it found, not of a later one
    void stopThroughAnotherPortCutsNothingElse()
    {
        MyService service;
        AstfServer server;
        Caller a(1), b(2);
        addStream(service, 0);
        QVERIFY(acquire(service, a, {0}).has_lease_id());
        QCOMPARE(startAstf(service, a).status(), OstProto::Ack::kRpcSuccess);
        OstProto::Ack streams;
        bool restarted = false;     // the hook cannot remove itself
        engineStopping = [&](int port) {
            if (port != 1 || restarted)
                return;
            restarted = true;
            benchPort(0)->finishTransmit();
            streams = ackOf(service, a, "startTransmit", ids({0}));
        };

        ackOf(service, b, "stopTransmit", ids({1}));

        QCOMPARE(streams.status(), OstProto::Ack::kRpcSuccess);
        QVERIFY(benchPort(0)->isTransmitOn());
    }

    // A transmit that is over may still have its process: the connections wait
    // for it, and its stop goes in the log before their start
    void astfClosesWhatTheOtherPortLeft()
    {
        QTemporaryDir dir;
        MyService service;
        AstfServer server;
        service.setAuditLog(logIn(dir));
        Caller a(1);
        addStream(service, 1);
        QCOMPARE(startTransmit(service, 1).status(),
                 OstProto::Ack::kRpcSuccess);
        benchPort(1)->finishTransmit();
        QVERIFY(acquire(service, a, {0}).has_lease_id());
        QStringList done;
        engineStopping = [&](int port) {
            done.append(QString("stop %1").arg(port));
        };
        engineStartingUp = [&]() { done.append("start"); };

        QCOMPARE(startAstf(service, a).status(), OstProto::Ack::kRpcSuccess);

        QCOMPARE(done, (QStringList{"stop 1", "start"}));
        QCOMPARE(events(dir),
                 (QStringList{"start", "lease", "stop", "start"}));
        QCOMPARE(entries(dir, "stop").first().value("port").toInt(), 1);
        QCOMPARE(entries(dir, "stop").first().value("result").toString(),
                 "completed");
    }

    // The time limit of an ended transmit of the other port is not of the
    // connections, which make that port look busy again
    void astfIsNotACutOfTheOtherPort()
    {
        testNow = 0;
        MyService service(clockNow);
        service.setSafetyPolicy(lasting(5));
        AstfServer server;
        Caller a(1);
        addStream(service, 1);
        QCOMPARE(startTransmit(service, 1).status(),
                 OstProto::Ack::kRpcSuccess);
        benchPort(1)->finishTransmit();
        testNow = 1000;
        QVERIFY(acquire(service, a, {0}).has_lease_id());
        QCOMPARE(startAstf(service, a).status(), OstProto::Ack::kRpcSuccess);

        testNow = 5500;     // past the one of port 1, not the one of port 0
        service.everySecond();

        QVERIFY(benchPort(0)->isTransmitOn());
        QVERIFY(!portStats(service, 1).has_tx_error());
    }

    void leaseExpiryStopsAstf()
    {
        testNow = 0;
        QTemporaryDir dir;
        MyService service(clockNow);
        AstfServer server;
        service.setAuditLog(logIn(dir));
        Caller a(1);
        QVERIFY(acquire(service, a, {0}).has_lease_id());
        QCOMPARE(startAstf(service, a).status(), OstProto::Ack::kRpcSuccess);

        testNow = 10000;
        service.expireLeases();

        QVERIFY(!benchPort(0)->isTransmitOn());
        QVERIFY(!portStats(service, 1).state().is_transmit_on());
        QCOMPARE(entries(dir, "stop").size(), 1);
        QCOMPARE(entries(dir, "stop").first().value("result").toString(),
                 "lease_expired");
    }

    void lastClientStopsAstf()
    {
        QTemporaryDir dir;
        MyService service;
        AstfServer server;
        service.setAuditLog(logIn(dir));
        Caller a(1);
        QVERIFY(acquire(service, a, {0}).has_lease_id());
        QCOMPARE(startAstf(service, a).status(), OstProto::Ack::kRpcSuccess);

        service.stopTransmitOnAllPorts();

        QVERIFY(!benchPort(0)->isTransmitOn());
        QCOMPARE(entries(dir, "stop").size(), 1);
        QCOMPARE(entries(dir, "stop").first().value("result").toString(),
                 "last_client");
    }

    void astfNotSentWithoutALog()
    {
        QTemporaryDir dir;
        MyService service;
        AstfServer server;
        service.setAuditLog(logIn(dir));
        Caller a(1);
        QVERIFY(acquire(service, a, {0}).has_lease_id());
        QByteArray saved;
        QVERIFY(breakLog(dir, &saved));

        const OstProto::Ack ack = startAstf(service, a);

        QCOMPARE(ack.status(), OstProto::Ack::kRpcError);
        QVERIFY2(ack.notes().find("the audit log cannot be written")
                     != std::string::npos, ack.notes().c_str());
        QCOMPARE(benchPort(0)->startCalls(), 0);
    }

    void astfOnAnotherEngineIsRefused()
    {
        QTemporaryDir dir;
        MyService service;
        service.setAuditLog(logIn(dir));
        Caller a(1);
        QVERIFY(acquire(service, a, {0}).has_lease_id());

        const OstProto::Ack ack = startAstf(service, a);

        QCOMPARE(ack.status(), OstProto::Ack::kRpcError);
        QCOMPARE(ack.notes(), "Port 0: its engine has no TCP connections\n");
        QCOMPARE(benchPort(0)->startCalls(), 0);
        QCOMPARE(events(dir), (QStringList{"lease", "refused"}));
    }
};

QTEST_GUILESS_MAIN(TestMyService)

#include "tst_myservice.moc"
