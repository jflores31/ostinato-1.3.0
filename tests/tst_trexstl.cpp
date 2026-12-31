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

#include "drone.h"
#include "emulproto.pb.h"
#include "engines/trexstl.h"
#include "externaljob.h"
#include "myservice.h"
#include "portmanager.h"
#include "ip4.pb.h"
#include "mac.pb.h"
#include "payload.pb.h"
#include "protocolmanager.h"
#include "../rpc/pbrpccontroller.h"
#include "settings.h"
#include "sign.pb.h"
#include "streambase.h"
#include "udp.pb.h"
#include "userscript.pb.h"

#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QProcess>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>

#include <atomic>
#include <limits>
#include <memory>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#else
#include <signal.h>
#endif

extern ProtocolManager *OstProtocolManager;

// As in tst_myservice: only the MAC address hooks of myservice.cpp use Drone
Drone *drone = nullptr;
MyService *Drone::rpcService() { return nullptr; }
Drone::Drone(QObject *) {}
Drone::~Drone() {}
void Drone::onLastClientDisconnected() {}

// The PortManager of MyService has the ports of this file only
static QString droneIni;

PortManager *PortManager::instance_ = nullptr;

PortManager::PortManager()
{
    const QSettings settings(droneIni, QSettings::IniFormat);
    QString problem;
    const QList<ScriptPort> ports = createTrexPorts(settings,
        QStringLiteral(OST_TREX_SCRIPT), 0, &problem);
    for (const ScriptPort &trex : ports) {
        trex.port->init();
        portList_ << trex.port;
        backendList_ << trex.backend;
    }
}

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

// One stream of each mode, each field op and each kind of checksum
const char *kJob = R"json({"streams": [
  {"packet": "00112233", "mode": "burst", "packets": 100, "pps": 1000.0,
   "isg_us": 0, "self_start": true, "next": 1,
   "fields": [{"offset": 26, "size": 4, "op": "inc", "init": 1, "min": 1,
               "max": 10, "step": 1, "mask": 4294967295}],
   "checksum": {"kind": "l4", "l3": 14, "l4": 34, "type": "udp"}},
  {"packet": "44556677", "mode": "multi_burst", "packets_per_burst": 10,
   "bursts": 5, "ibg_us": 1000.0, "isg_us": 2500.5, "self_start": false,
   "next": 2,
   "fields": [{"offset": 2, "size": 2, "op": "random", "min": 5, "max": 9,
               "mask": 4095},
              {"offset": 0, "size": 1, "op": "list", "values": [3, 1, 2],
               "mask": 255}],
   "checksum": {"kind": "ipv4", "l3": 14}},
  {"packet": "8899aabb", "mode": "continuous", "pps": 500.0,
   "isg_us": 1000.0, "self_start": false, "next": null,
   "fields": [{"offset": 1, "size": 1, "op": "dec", "init": 9, "min": 2,
               "max": 9, "step": 2, "mask": 240}],
   "checksum": {"kind": "l4", "l3": 14, "l4": 34, "type": "tcp"}},
  {"packet": "ccddeeff", "mode": "burst", "packets": 1, "pps": null,
   "isg_us": 0, "self_start": true, "next": null, "fields": [], "checksum": null}
]})json";

// What add_streams() gets for kJob
const char *kStreams = R"json([
  {"STLStream": {"name": "s0", "isg": 0, "self_start": true, "next": "s1",
    "packet": {"STLPktBuilder": {"pkt_buffer": "00112233", "vm": {"STLScVmRaw": [
      {"STLVmFlowVar": {"name": "v0", "size": 4, "op": "inc",
                        "init_value": 1, "min_value": 1, "max_value": 10,
                        "step": 1}},
      {"STLVmWrMaskFlowVar": {"fv_name": "v0", "pkt_offset": 26,
                              "pkt_cast_size": 4, "mask": 4294967295}},
      {"STLVmFixChecksumHw": {"l3_offset": 14, "l4_offset": 34,
                              "l4_type": 11}}]}}},
    "mode": {"STLTXSingleBurst": {"total_pkts": 100, "pps": 1000.0}}}},
  {"STLStream": {"name": "s1", "isg": 2500.5, "self_start": false, "next": "s2",
    "packet": {"STLPktBuilder": {"pkt_buffer": "44556677", "vm": {"STLScVmRaw": [
      {"STLVmFlowVar": {"name": "v0", "size": 2, "op": "random",
                        "min_value": 5, "max_value": 9}},
      {"STLVmWrMaskFlowVar": {"fv_name": "v0", "pkt_offset": 2,
                              "pkt_cast_size": 2, "mask": 4095}},
      {"STLVmFlowVar": {"name": "v1", "size": 1, "op": "inc",
                        "value_list": [3, 1, 2]}},
      {"STLVmWrMaskFlowVar": {"fv_name": "v1", "pkt_offset": 0,
                              "pkt_cast_size": 1, "mask": 255}},
      {"STLVmFixIpv4": {"offset": 14}}]}}},
    "mode": {"STLTXMultiBurst": {"pkts_per_burst": 10, "ibg": 1000.0,
                                 "count": 5, "percentage": 100}}}},
  {"STLStream": {"name": "s2", "isg": 1000.0, "self_start": false, "next": null,
    "packet": {"STLPktBuilder": {"pkt_buffer": "8899aabb", "vm": {"STLScVmRaw": [
      {"STLVmFlowVar": {"name": "v0", "size": 1, "op": "dec",
                        "init_value": 9, "min_value": 2, "max_value": 9,
                        "step": 2}},
      {"STLVmWrMaskFlowVar": {"fv_name": "v0", "pkt_offset": 1,
                              "pkt_cast_size": 1, "mask": 240}},
      {"STLVmFixChecksumHw": {"l3_offset": 14, "l4_offset": 34,
                              "l4_type": 13}}]}}},
    "mode": {"STLTXCont": {"pps": 500.0}}}},
  {"STLStream": {"name": "s3", "isg": 0, "self_start": true, "next": null,
    "packet": {"STLPktBuilder": {"pkt_buffer": "ccddeeff", "vm": null}},
    "mode": {"STLTXSingleBurst": {"total_pkts": 1, "percentage": 100}}}}
])json";

QJsonDocument parse(const QByteArray &json)
{
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(json, &error);
    if (error.error != QJsonParseError::NoError)
        qWarning("%s: %s", qPrintable(error.errorString()), json.constData());
    return document;
}

bool writeFile(const QString &path, const QByteArray &data)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}

// As in tst_externaljob: a zombie, or one that goes away now, is dead
bool processExists(qint64 pid)
{
#ifdef Q_OS_WIN
    HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, DWORD(pid));
    if (!process)
        return false;
    const bool running = WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
    CloseHandle(process);
    return running;
#else
    QFile stat(QStringLiteral("/proc/%1/stat").arg(pid));
    if (stat.open(QIODevice::ReadOnly)) {
        const QByteArray line = stat.readAll();
        const QByteArray state = line.mid(line.lastIndexOf(')') + 2, 1);
        return !state.isEmpty() && state != "Z" && state != "X";
    }
    return ::kill(pid_t(pid), 0) == 0;
#endif
}

QByteArray readFile(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

// Reads 'process' until a line with 'part'; false after 20 s without one
bool waitForLine(QProcess &process, const QByteArray &part)
{
    const QDeadlineTimer deadline(20000);
    for (;;) {
        while (process.canReadLine()) {
            if (process.readLine().contains(part))
                return true;
        }
        if (!process.waitForReadyRead(int(deadline.remainingTime())))
            return false;
    }
}

// ---- the adapter (server/engines/) ----

using Streams = QList<OstProto::Stream>;
using StreamPtr = std::shared_ptr<StreamBase>;

OstProto::Protocol *addProtocol(OstProto::Stream &stream, int number)
{
    OstProto::Protocol *protocol = stream.add_protocol();
    protocol->mutable_protocol_id()->set_id(quint32(number));
    return protocol;
}

// MAC, Ethernet II, IPv4, UDP or TCP (or neither) and a fixed payload
OstProto::Stream frameStream(int l4 = OstProto::Protocol::kUdpFieldNumber,
                             int frameLen = 64)
{
    OstProto::Stream stream;
    stream.mutable_stream_id()->set_id(1);
    stream.mutable_core()->set_is_enabled(true);
    stream.mutable_core()->set_frame_len(quint32(frameLen));

    auto *mac = addProtocol(stream, OstProto::Protocol::kMacFieldNumber)
                    ->MutableExtension(OstProto::mac);
    mac->set_dst_mac_mode(OstProto::Mac::e_mm_fixed);
    mac->set_dst_mac(0x001122334455);
    mac->set_src_mac_mode(OstProto::Mac::e_mm_fixed);
    mac->set_src_mac(0x00aabbccddee);
    addProtocol(stream, OstProto::Protocol::kEth2FieldNumber);
    auto *ip = addProtocol(stream, OstProto::Protocol::kIp4FieldNumber)
                   ->MutableExtension(OstProto::ip4);
    ip->set_src_ip(0x0a000001);
    ip->set_dst_ip(0x0a000002);
    if (l4)
        addProtocol(stream, l4);
    addProtocol(stream, OstProto::Protocol::kPayloadFieldNumber)
        ->MutableExtension(OstProto::payload)->set_pattern(0x12345678);
    return stream;
}

OstProto::Protocol *protocolOf(OstProto::Stream &stream, int number)
{
    for (int i = 0; i < stream.protocol_size(); i++) {
        if (stream.protocol(i).protocol_id().id() == quint32(number))
            return stream.mutable_protocol(i);
    }
    return nullptr;
}

OstProto::VariableField *addField(OstProto::Stream &stream, int number,
    OstProto::VariableField::Type type, int offset,
    OstProto::VariableField::Mode mode, quint32 value = 0, int count = 16,
    int step = 1, quint32 mask = 0xffffffff)
{
    auto *field = protocolOf(stream, number)->add_variable_field();
    field->set_type(type);
    field->set_offset(quint32(offset));
    field->set_mode(mode);
    field->set_value(value);
    field->set_count(quint32(count));
    field->set_step(quint32(step));
    field->set_mask(mask);
    return field;
}

StreamPtr makeStream(const OstProto::Stream &proto)
{
    auto stream = std::make_shared<StreamBase>(0);
    stream->protoDataCopyFrom(proto);
    stream->setId(proto.stream_id().id());
    return stream;
}

QJsonObject jobOf(const Streams &protos, OstProto::TransmitMode mode,
                  QString *problem, QString *code = nullptr)
{
    QList<StreamPtr> owned;
    QList<const StreamBase*> streams;
    for (const OstProto::Stream &proto : protos) {
        owned.append(makeStream(proto));
        streams.append(owned.last().get());
    }
    return trexStlJob(streams, mode, problem, code);
}

// What TRex makes of the fields of a stream of the job: STLVmFlowVar with its
// wrap (the remainder of the step goes on from the other end) and
// STLVmWrMaskFlowVar. Random fields are copied from drone's frame
class FlowVars
{
public:
    explicit FlowVars(const QJsonArray &fields) : fields_(fields)
    {
        for (const QJsonValue &field : fields)
            values_.append(field["init"].toInteger());
    }

    QByteArray next(const QByteArray &packet, const QByteArray &drone, int i)
    {
        QByteArray frame = packet;
        for (int f = 0; f < fields_.size(); f++) {
            const QJsonValue field = fields_.at(f);
            const QString op = field["op"].toString();
            const int offset = int(field["offset"].toInteger());
            const int size = int(field["size"].toInteger());
            const quint64 mask = quint64(field["mask"].toInteger());
            quint64 value = 0;
            if (op == "list") {
                const QJsonArray list = field["values"].toArray();
                value = quint64(list.at(i % list.size()).toInteger());
            } else if (op == "random") {
                for (int b = 0; b < size; b++)
                    value = value << 8 | uchar(drone.at(offset + b));
            } else {
                qint64 &current = values_[f];
                value = quint64(current);
                const qint64 min = field["min"].toInteger();
                const qint64 max = field["max"].toInteger();
                const qint64 step = field["step"].toInteger();
                if (op == "inc") {
                    current = max - current >= step
                        ? current + step
                        : min + (step - (max - current) - 1);
                } else {
                    current = current - min >= step
                        ? current - step
                        : max - (step - (current - min) - 1);
                }
            }
            for (int b = 0; b < size; b++) {
                const int shift = 8 * (size - 1 - b);
                const uchar byteMask = uchar(mask >> shift);
                frame[offset + b] = char((uchar(frame.at(offset + b))
                        & ~byteMask) | (uchar(value >> shift) & byteMask));
            }
        }
        return frame;
    }

private:
    QJsonArray fields_;
    QList<qint64> values_;
};

quint32 sum16(const QByteArray &data, quint32 sum = 0)
{
    for (int i = 0; i < data.size(); i += 2)
        sum += quint32(uchar(data.at(i))) << 8
             | (i + 1 < data.size() ? uchar(data.at(i + 1)) : 0u);
    return sum;
}

void putChecksum(QByteArray &frame, int at, quint32 sum)
{
    while (sum >> 16)
        sum = (sum & 0xffff) + (sum >> 16);
    const quint16 checksum = quint16(~sum);
    frame[at] = char(checksum >> 8);
    frame[at + 1] = char(checksum);
}

// The checksums STLVmFixIpv4 and STLVmFixChecksumHw write, for IPv4
void fixChecksums(QByteArray &frame, const QJsonObject &checksum)
{
    const int l3 = checksum["l3"].toInt();
    frame[l3 + 10] = frame[l3 + 11] = 0;
    putChecksum(frame, l3 + 10, sum16(frame.mid(l3, 20)));
    if (checksum["kind"].toString() != "l4")
        return;

    const bool udp = checksum["type"].toString() == "udp";
    const int l4 = checksum["l4"].toInt();
    const int at = l4 + (udp ? 6 : 16);
    // the IP packet may be shorter than the frame
    const int length = (uchar(frame.at(l3 + 2)) << 8 | uchar(frame.at(l3 + 3)))
                       - (l4 - l3);
    frame[at] = frame[at + 1] = 0;
    quint32 sum = sum16(frame.mid(l3 + 12, 8)) + (udp ? 17 : 6)
                  + quint32(length);
    putChecksum(frame, at, sum16(frame.mid(l4, length), sum));
}

// An EnginePort and its backend on the fake TRex client
struct Engine
{
    explicit Engine(const TrexSettings &settings)
        : port(0, "trex:1"), backend(&port, settings, 1) {}

    void add(const OstProto::Stream &proto)
    {
        auto *stream = new StreamBase(port.id());
        stream->protoDataCopyFrom(proto);
        stream->setId(proto.stream_id().id());
        port.addStream(stream);
    }
    AbstractPort::PortStats stats()
    {
        AbstractPort::PortStats stats;
        port.stats(&stats);
        return stats;
    }

    EnginePort port;
    TrexStlBackend backend;
};

TrexSettings fakeSettings(const QString &server)
{
    TrexSettings settings;
#ifdef OST_PYTHON3
    settings.python = QStringLiteral(OST_PYTHON3);
#endif
    settings.script = QStringLiteral(OST_TREX_SCRIPT);
    settings.clientPath = QStringLiteral(OST_TREX_FAKE);
    settings.server = server;
    settings.silenceTimeoutMs = 20000;
    settings.stopGraceMs = 10000;
    return settings;
}

// ---- through MyService (server/myservice.cpp) ----

void nothing() {}

OstProto::PortIdList portIds(int count)
{
    OstProto::PortIdList list;
    for (int i = 0; i < count; i++)
        list.add_port_id()->set_id(quint32(i));
    return list;
}

OstProto::Ack startPorts(MyService &service, int count)
{
    const OstProto::PortIdList request = portIds(count);
    OstProto::Ack ack;
    service.startTransmit(nullptr, &request, &ack,
                          google::protobuf::NewCallback(&nothing));
    return ack;
}

OstProto::Ack stopPorts(MyService &service, int count)
{
    const OstProto::PortIdList request = portIds(count);
    OstProto::Ack ack;
    service.stopTransmit(nullptr, &request, &ack,
                         google::protobuf::NewCallback(&nothing));
    return ack;
}

OstProto::PortStats statsOf(MyService &service, int port = 0)
{
    OstProto::PortIdList request;
    request.add_port_id()->set_id(quint32(port));
    OstProto::PortStatsList response;
    service.getStats(nullptr, &request, &response,
                     google::protobuf::NewCallback(&nothing));
    return response.port_stats(0);
}

// The stream as a client applies it: addStream, then modifyStream
void apply(MyService &service, int port, const OstProto::Stream &stream)
{
    OstProto::Ack ack;
    OstProto::StreamIdList ids;
    ids.mutable_port_id()->set_id(quint32(port));
    ids.add_stream_id()->set_id(stream.stream_id().id());
    service.addStream(nullptr, &ids, &ack,
                      google::protobuf::NewCallback(&nothing));
    OstProto::StreamConfigList config;
    config.mutable_port_id()->set_id(quint32(port));
    *config.add_stream() = stream;
    service.modifyStream(nullptr, &config, &ack,
                         google::protobuf::NewCallback(&nothing));
}

// A startTransmit() in its own thread, as that of another connection
struct Starting
{
    Starting(MyService &service, int count)
        : thread(QThread::create([this, &service, count] {
              QElapsedTimer clock;
              clock.start();
              ack = startPorts(service, count);
              msecs = clock.elapsed();
          }))
    {
        thread->start();
    }
    ~Starting() { thread->wait(); }

    OstProto::Ack ack;
    qint64 msecs = 0;
    std::unique_ptr<QThread> thread;
};

#ifdef OST_PYTHON3
#define NEEDS_PYTHON() do {} while (false)
#else
#define NEEDS_PYTHON() QSKIP("no Python 3 interpreter")
#endif

OstProto::AstfProfile astfProfile()
{
    OstProto::AstfProfile profile;
    profile.set_client_net("16.0.0.0/24");
    profile.set_server_net("48.0.0.0/24");
    profile.set_connections_per_sec(100);
    profile.set_duration_sec(10);
    profile.set_request_bytes(100);
    profile.set_response_bytes(1000);
    profile.set_server_port(80);
    return profile;
}

// A client with the lease of a port, which startAstf needs
struct Owner
{
    Owner(MyService &service, int port) : service(service), port(port)
    {
        controller.setPeer({1, "127.0.0.1", 50001});
        OstProto::LeaseRequest request;
        request.add_port_id()->set_id(quint32(port));
        request.set_owner("ana");
        OstProto::LeaseReply reply;
        service.acquireLease(&controller, &request, &reply,
                             google::protobuf::NewCallback(&nothing));
        lease = reply.lease_id();
    }
    void release()
    {
        OstProto::LeaseRequest request;
        request.set_lease_id(lease);
        OstProto::Ack ack;
        service.releaseLease(&controller, &request, &ack,
                             google::protobuf::NewCallback(&nothing));
    }
    OstProto::Ack startAstf(const OstProto::AstfProfile &profile)
    {
        OstProto::AstfRequest request;
        request.mutable_port_id()->set_id(quint32(port));
        *request.mutable_profile() = profile;
        OstProto::Ack ack;
        service.startAstf(&controller, &request, &ack,
                          google::protobuf::NewCallback(&nothing));
        return ack;
    }

    MyService &service;
    const int port;
    PbRpcController controller{new OstProto::Void, new OstProto::Void};
    std::string lease;
};

} // namespace

Q_DECLARE_METATYPE(OstProto::Stream)

class TestTrexStl : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QLoggingCategory::setFilterRules("*.debug=false");
        OstProtocolManager = new ProtocolManager();
        drone = new Drone;  // its stub has no service: no address resolves
        QVERIFY(logDir_.isValid());
        qputenv("OST_FAKE_TREX_LOG",
                QFile::encodeName(logDir_.filePath("calls.log")));
    }

    void capabilities()
    {
        const EngineCapabilities caps = trexStlCapabilities();
        QString error;
        const auto read = EngineCapabilities::fromJson(caps.toJson(), &error);
        QVERIFY2(read && *read == caps, qPrintable(error));
        QCOMPARE(caps.engineId, "trex-stl");
        QCOMPARE(caps.lengthModes, QStringList{"fixed"});
        QCOMPARE(caps.signatures, QStringList{"guid"});
        QCOMPARE(caps.minFrameBytes, 64);
        QCOMPARE(caps.maxFrameBytes, 9216);
        QVERIFY(caps.features.isEmpty());
        QVERIFY(caps.protocols.contains(
            OstProto::Protocol::kUdpFieldNumber));
    }

    void jobMatchesReference_data()
    {
        QTest::addColumn<Streams>("streams");
        QTest::addColumn<int>("mode");
        const int sequential = OstProto::kSequentialTransmit;
        const int interleaved = OstProto::kInterleavedTransmit;

        const auto packets = [](int ordinal, int count, double pps,
                                OstProto::StreamControl::NextWhat next) {
            OstProto::Stream stream = frameStream(0);
            stream.mutable_stream_id()->set_id(quint32(ordinal + 1));
            stream.mutable_core()->set_ordinal(quint32(ordinal));
            stream.mutable_control()->set_num_packets(quint32(count));
            stream.mutable_control()->set_packets_per_sec(pps);
            stream.mutable_control()->set_next(next);
            protocolOf(stream, OstProto::Protocol::kIp4FieldNumber)
                ->MutableExtension(OstProto::ip4)->set_id(quint32(ordinal));
            return stream;
        };
        const auto bursts = [&](int ordinal, double rate,
                                OstProto::StreamControl::NextWhat next) {
            OstProto::Stream stream = packets(ordinal, 1, 1, next);
            auto *control = stream.mutable_control();
            control->set_unit(OstProto::StreamControl::e_su_bursts);
            control->set_num_bursts(5);
            control->set_packets_per_burst(10);
            control->set_bursts_per_sec(rate);
            return stream;
        };
        const auto go = OstProto::StreamControl::e_nw_goto_next;
        const auto stop = OstProto::StreamControl::e_nw_stop;
        const auto loop = OstProto::StreamControl::e_nw_goto_id;

        // by ordinal, not by position; after the stop nothing is sent
        QTest::newRow("sequential") << Streams{packets(1, 200, 0, stop),
            packets(0, 100, 1000, go), packets(2, 300, 10, go)} << sequential;
        // without a disabled stream and one with no packets
        OstProto::Stream disabled = packets(1, 5, 5, go);
        disabled.mutable_core()->set_is_enabled(false);
        QTest::newRow("skipped") << Streams{packets(0, 100, 1000, go),
            disabled, packets(2, 0, 5, go), packets(3, 7, 2.5, go)}
            << sequential;
        QTest::newRow("back to the first") << Streams{
            packets(0, 10, 100, go), bursts(1, 1000, loop),
            packets(2, 5, 5, go)} << sequential;
        QTest::newRow("one stream for ever")
            << Streams{packets(0, 10, 500, loop)} << sequential;
        QTest::newRow("bursts") << Streams{bursts(0, 1000, go),
            bursts(1, 0, go)} << sequential;
        // TRex leaves no gap of its own from a stream to the next one: without
        // isg these three go out at top speed
        QTest::newRow("bursts for ever")
            << Streams{bursts(0, 2, loop)} << sequential;
        QTest::newRow("single packets for ever") << Streams{
            packets(0, 1, 10, go), packets(1, 1, 4, loop)} << sequential;
        QTest::newRow("bursts of many streams") << Streams{bursts(0, 1, go),
            bursts(1, 2, go), bursts(2, 4, go)} << sequential;
        // the longest gap of drone, though 1e6 / rate is infinite
        QTest::newRow("almost no rate") << Streams{bursts(0, 1e-310, go),
            bursts(1, 1, go)} << sequential;
        QTest::newRow("interleaved") << Streams{packets(1, 0, 0, stop),
            packets(0, 10, 500, go)} << interleaved;

        OstProto::Stream fields = frameStream();
        const int payload = OstProto::Protocol::kPayloadFieldNumber;
        using F = OstProto::VariableField;
        addField(fields, payload, F::kCounter16, 0, F::kIncrement, 100, 4, 3,
                 0x0fff);
        addField(fields, payload, F::kCounter8, 2, F::kDecrement, 200, 5, 2);
        addField(fields, payload, F::kCounter32, 4, F::kRandom, 0, 1, 1,
                 0x00ffff00);
        auto *list = addField(fields, payload, F::kCounter16, 8, F::kList);
        for (int value : {7, 300, 65537})
            list->add_list_values(quint32(value));
        // one value only: it is in the template
        addField(fields, payload, F::kCounter8, 10, F::kIncrement, 5, 1);
        addField(fields, payload, F::kCounter8, 11, F::kIncrement, 5, 9, 0);
        // beyond the payload: drone skips it
        addField(fields, payload, F::kCounter32, 200, F::kIncrement, 5);
        QTest::newRow("modifiers") << Streams{fields} << sequential;

        OstProto::Stream ipOnly = frameStream(0);
        addField(ipOnly, OstProto::Protocol::kIp4FieldNumber, F::kCounter8, 8,
                 F::kIncrement, 1, 4);
        QTest::newRow("ipv4 checksum") << Streams{ipOnly} << sequential;
        OstProto::Stream tcp =
            frameStream(OstProto::Protocol::kTcpFieldNumber);
        addField(tcp, payload, F::kCounter8, 0, F::kIncrement, 1, 4);
        QTest::newRow("tcp checksum") << Streams{tcp} << sequential;
    }

    void jobMatchesReference()
    {
        QFETCH(Streams, streams);
        QFETCH(int, mode);

        QString problem;
        const QJsonObject job =
            jobOf(streams, OstProto::TransmitMode(mode), &problem);
        QVERIFY2(problem.isEmpty(), qPrintable(problem));

        QString name = QString::fromLatin1(QTest::currentDataTag());
        name.replace(' ', '_');
        const QString path =
            QStringLiteral(OST_TREX_JOBS) + '/' + name + ".json";
        if (qEnvironmentVariableIntValue("OST_TREX_WRITE_REFERENCES"))
            QVERIFY(writeFile(path, QJsonDocument(job).toJson()));
        QFile file(path);
        QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(path));
        const QJsonObject reference = parse(file.readAll()).object();
        QVERIFY2(job == reference, QJsonDocument(job).toJson().constData());
    }

    void jobHasNoUserText()
    {
        OstProto::Stream stream = frameStream();
        stream.mutable_core()->set_name("a\"b\n'c' SECRET\\");
        QString problem;
        const QJsonObject job =
            jobOf({stream}, OstProto::kSequentialTransmit, &problem);
        QVERIFY2(problem.isEmpty(), qPrintable(problem));
        QCOMPARE(job.value("streams").toArray().size(), 1);
        QVERIFY(!QJsonDocument(job).toJson().contains("SECRET"));
    }

    void framesMatchDrone_data()
    {
        QTest::addColumn<Streams>("streams");

        using F = OstProto::VariableField;
        const int payload = OstProto::Protocol::kPayloadFieldNumber;
        const int ip4 = OstProto::Protocol::kIp4FieldNumber;
        const auto row = [&](const char *name, F::Type type, F::Mode mode,
                             quint32 value, int count, int step,
                             quint32 mask = 0xffffffff) {
            OstProto::Stream stream = frameStream();
            addField(stream, payload, type, 2, mode, value, count, step, mask);
            QTest::newRow(name) << Streams{stream};
        };
        row("increment with wrap", F::kCounter8, F::kIncrement, 10, 5, 1);
        row("decrement with wrap", F::kCounter8, F::kDecrement, 10, 5, 1);
        row("increment, step 9", F::kCounter8, F::kIncrement, 100, 7, 9);
        row("decrement, step 9", F::kCounter8, F::kDecrement, 100, 7, 9);
        row("partial mask", F::kCounter16, F::kIncrement, 14, 40, 3, 0x0f0f);
        row("32 bits", F::kCounter32, F::kIncrement, 0x01020304, 50, 0x10000);
        row("random", F::kCounter16, F::kRandom, 0, 1, 1, 0x00ff);

        OstProto::Stream list = frameStream();
        auto *values = addField(list, payload, F::kCounter8, 0, F::kList);
        for (int value : {5, 9, 200})
            values->add_list_values(quint32(value));
        QTest::newRow("list") << Streams{list};

        OstProto::Stream two = frameStream(
            OstProto::Protocol::kUdpFieldNumber, 128);
        addField(two, payload, F::kCounter16, 0, F::kIncrement, 1000, 5, 1);
        addField(two, payload, F::kCounter8, 20, F::kDecrement, 90, 3, 30);
        QTest::newRow("two fields") << Streams{two};

        OstProto::Stream ttl = frameStream();
        addField(ttl, ip4, F::kCounter8, 8, F::kDecrement, 64, 10, 1);
        QTest::newRow("ipv4 header") << Streams{ttl};
        OstProto::Stream address = frameStream();
        addField(address, ip4, F::kCounter32, 12, F::kIncrement, 0x0a000001,
                 30, 1);
        QTest::newRow("ipv4 address") << Streams{address};
        OstProto::Stream noL4 = frameStream(0);
        addField(noL4, ip4, F::kCounter8, 8, F::kIncrement, 1, 30, 1);
        QTest::newRow("ipv4 without L4") << Streams{noL4};
        OstProto::Stream tcp =
            frameStream(OstProto::Protocol::kTcpFieldNumber);
        addField(tcp, payload, F::kCounter32, 0, F::kIncrement, 7, 100, 11);
        QTest::newRow("tcp payload") << Streams{tcp};
    }

    void framesMatchDrone()
    {
        QFETCH(Streams, streams);

        QString problem;
        const QJsonObject job =
            jobOf(streams, OstProto::kSequentialTransmit, &problem);
        QVERIFY2(problem.isEmpty(), qPrintable(problem));
        const QJsonObject made = job.value("streams").toArray().at(0)
                                     .toObject();
        const QByteArray packet =
            QByteArray::fromHex(made.value("packet").toString().toLatin1());
        const QJsonArray fields = made.value("fields").toArray();
        QVERIFY(!fields.isEmpty());
        const QJsonObject checksum = made.value("checksum").toObject();
        QVERIFY(!checksum.isEmpty());

        const StreamPtr stream = makeStream(streams.first());
        FlowVars vars(fields);
        QByteArray drone(kMaxDronePktSize, 0);
        for (int i = 0; i < 64; i++) {
            drone.resize(kMaxDronePktSize);
            const int length = stream->frameValue(
                reinterpret_cast<uchar*>(drone.data()), int(drone.size()), i);
            drone.resize(length);
            QCOMPARE(packet.size(), drone.size());
            QByteArray frame = vars.next(packet, drone, i);
            fixChecksums(frame, checksum);
            // without a seed drone draws again for its own UDP checksum, so
            // it says nothing: TRex computes the one of what it sends
            if (QTest::currentDataTag() == QByteArray("random")) {
                const int at = checksum["l4"].toInt() + 6;
                frame.replace(at, 2, drone.mid(at, 2));
            }
            QVERIFY2(frame == drone, qPrintable(QStringLiteral(
                "frame %1\nTRex  %2\ndrone %3").arg(i)
                .arg(QString(frame.toHex()), QString(drone.toHex()))));
        }
    }

    void scriptOfNegativeSize_data()
    {
        QTest::addColumn<int>("size");
        QTest::newRow("before the frame") << -100;
        QTest::newRow("far before it") << -100000000;
        QTest::newRow("beyond the range") << (std::numeric_limits<int>::max)();
    }

    // The script comes from the network: the modifier behind it must not be
    // written outside the frame
    void scriptOfNegativeSize()
    {
        QFETCH(int, size);
        OstProto::Stream stream = frameStream(0);
        stream.mutable_protocol()->RemoveLast();
        auto *script = addProtocol(stream,
                                   OstProto::Protocol::kUserScriptFieldNumber);
        script->MutableExtension(OstProto::userScript)->set_program(
            "protocol.protocolFrameSize = function() { return "
            + std::to_string(size) + "; }\n"
            "protocol.protocolFrameValue = function() { return []; }\n");
        addProtocol(stream, OstProto::Protocol::kPayloadFieldNumber);
        addField(stream, OstProto::Protocol::kPayloadFieldNumber,
                 OstProto::VariableField::kCounter8, 0,
                 OstProto::VariableField::kIncrement);

        QString problem;
        const QJsonObject job =
            jobOf({stream}, OstProto::kSequentialTransmit, &problem);
        QVERIFY2(problem.isEmpty(), qPrintable(problem));
        const QJsonArray fields = job.value("streams").toArray().at(0)
                                      .toObject().value("fields").toArray();
        QCOMPARE(fields.size(), 1);
        QCOMPARE(fields.at(0).toObject().value("offset").toInt(), 34);
    }

    void refused_data()
    {
        QTest::addColumn<Streams>("streams");
        QTest::addColumn<bool>("interleaved");
        QTest::addColumn<QString>("code");
        QTest::addColumn<QString>("reason");    // part of it

        using F = OstProto::VariableField;
        using Core = OstProto::StreamCore;
        const int payload = OstProto::Protocol::kPayloadFieldNumber;
        const int ip4 = OstProto::Protocol::kIp4FieldNumber;
        const int udp = OstProto::Protocol::kUdpFieldNumber;
        const QString feature = "unsupported_feature";
        const QString range = "out_of_range";
        const auto row = [&](const char *name, const OstProto::Stream &stream,
                             const QString &code, const QString &reason) {
            QTest::newRow(name) << Streams{stream} << false << code << reason;
        };

        OstProto::Stream s = frameStream();
        s.mutable_core()->set_random_seed(1);
        row("seed", s, feature, "random seed");

        s = frameStream();
        addField(s, payload, F::kCounter8, 0, F::kIncrement)->set_repeat(2);
        row("repeat", s, feature, "repetition");

        s = frameStream();
        addProtocol(s, OstProto::Protocol::kSignFieldNumber)
            ->MutableExtension(OstProto::sign)->set_sequence_numbers(true);
        row("sequence numbers", s, feature, "sequence numbers");

        s = frameStream();
        s.mutable_core()->set_len_mode(Core::e_fl_inc);
        row("variable length", s, feature, "length mode increment");
        s.mutable_core()->set_len_mode(Core::e_fl_imix);
        row("imix", s, feature, "length mode imix");
        s.mutable_core()->set_len_mode(Core::e_fl_list);
        s.mutable_core()->add_length_list()->set_length(128);
        row("length list", s, feature, "length mode list");

        s = frameStream();
        s.mutable_control()->set_unit(OstProto::StreamControl::e_su_bursts);
        QTest::newRow("bursts, interleaved") << Streams{s} << true << feature
                                             << "interleaved";

        s = frameStream();
        addField(s, payload, F::kCounter8, 0, F::kIncrement);
        protocolOf(s, ip4)->MutableExtension(OstProto::ip4)
            ->set_is_override_cksum(true);
        row("IPv4 checksum by hand", s, feature, "checksum");
        s = frameStream();
        addField(s, payload, F::kCounter8, 0, F::kIncrement);
        protocolOf(s, udp)->MutableExtension(OstProto::udp)
            ->set_is_override_cksum(true);
        row("UDP checksum by hand", s, feature, "checksum");
        s = frameStream();
        addField(s, udp, F::kCounter16, 6, F::kIncrement);
        row("modifier on a checksum", s, feature, "checksum");

        s = frameStream();
        addField(s, payload, F::kCounter8, 0, F::kIncrement, 250, 10);
        row("count over the field", s, range, "does not fit");
        s = frameStream();
        addField(s, payload, F::kCounter8, 0, F::kDecrement, 3, 10);
        row("count below zero", s, range, "does not fit");

        // TRex would take the outer addresses for the UDP checksum
        s = frameStream(0, 128);
        s.mutable_protocol()->RemoveLast();
        addProtocol(s, ip4)->MutableExtension(OstProto::ip4)
            ->set_src_ip(0x0a000003);
        addProtocol(s, udp);
        addProtocol(s, payload);
        addField(s, payload, F::kCounter8, 0, F::kIncrement);
        row("UDP in IP in IP", s, feature, "field modifier");

        s = frameStream();
        protocolOf(s, OstProto::Protocol::kMacFieldNumber)
            ->MutableExtension(OstProto::mac)
            ->set_dst_mac_mode(OstProto::Mac::e_mm_inc);
        row("MAC that increments", s, feature, "field modifier");
        s = frameStream();
        protocolOf(s, ip4)->MutableExtension(OstProto::ip4)
            ->set_src_ip_mode(OstProto::Ip4::e_im_inc_host);
        row("IP that increments", s, feature, "field modifier");
        s = frameStream();
        protocolOf(s, payload)->MutableExtension(OstProto::payload)
            ->set_pattern_mode(OstProto::Payload::e_dp_random);
        row("random payload", s, feature, "field modifier");

        s = frameStream(0);
        addProtocol(s, OstProto::Protocol::kUserScriptFieldNumber)
            ->MutableExtension(OstProto::userScript)->set_program(
                "protocol.protocolFrameVariableCount = 4;\n"
                "protocol.protocolFrameSize = function() { return 4; }\n"
                "protocol.protocolFrameValue = function(i) "
                "{ return [i % 4, 0, 0, 0]; }\n");
        row("script that varies", s, feature, "script");

        s = frameStream();
        auto *list = addField(s, payload, F::kCounter16, 0, F::kList);
        for (int i = 0; i < 65536; i++)
            list->add_list_values(quint32(i));
        row("list too long", s, range, "65535");

        row("63 bytes", frameStream(0, 63), range, "63 bytes");
        row("9217 bytes", frameStream(0, 9217), range, "9217 bytes");

        QTest::newRow("too many streams")
            << Streams(10001, frameStream(0)) << false << range << "10000";
    }

    void refused()
    {
        QFETCH(Streams, streams);
        QFETCH(bool, interleaved);
        QFETCH(QString, code);
        QFETCH(QString, reason);

        Engine engine(fakeSettings("fake-ok"));
        for (const OstProto::Stream &stream : std::as_const(streams))
            engine.add(stream);
        if (interleaved) {
            OstProto::Port port;
            port.set_transmit_mode(OstProto::kInterleavedTransmit);
            engine.port.modify(port);
        }

        const QList<ValidationIssue> issues = engine.backend.validate();
        QVERIFY(!issues.isEmpty());
        QCOMPARE(issues.first().code, code);
        QVERIFY2(issues.first().reason.contains(reason),
                 qPrintable(issues.first().reason));

        const BackendResult result = engine.backend.prepare();
        QVERIFY(!result.ok);
        QVERIFY2(result.error.contains(reason), qPrintable(result.error));
        QCOMPARE(engine.backend.state(), JobState::Failed);
        QVERIFY(!engine.backend.start().ok);
        QVERIFY(!engine.backend.isStarting());
    }

    // drone does not see the frames of TRex: with a list of targets, nothing
    void engineWithTargetsRefused()
    {
        Engine engine(fakeSettings("fake-ok"));
        engine.add(frameStream());
        SafetyPolicy policy;
        policy.targets.append(QHostAddress::parseSubnet("10.0.0.0/8"));
        engine.port.setSafetyPolicy(policy);

        const BackendResult result = engine.backend.prepare();

        QVERIFY(!result.ok);
        QCOMPARE(result.error,
                 "drone cannot see the frames of this engine, and "
                 "Safety/AllowedTargets in drone.ini sets a limit");
        QCOMPARE(engine.backend.state(), JobState::Failed);
        QVERIFY(!engine.backend.start().ok);
        QVERIFY(!engine.backend.isStarting());
    }

    void engineOverTheRateRefused_data()
    {
        QTest::addColumn<QList<double>>("rates");   // packets/s of 64 bytes
        QTest::addColumn<bool>("interleaved");
        QTest::addColumn<QString>("problem");       // empty: prepared

        const QString limit(" over the 500 of Safety/MaxPacketRate in "
                            "drone.ini");
        QTest::newRow("the fastest stream") << QList<double>{100, 1000}
            << false << "stream 2 would send 1000 packets/s," + limit;
        QTest::newRow("one stream at a time") << QList<double>{400, 400}
            << false << QString();
        QTest::newRow("all the streams at once") << QList<double>{400, 400}
            << true << "the schedule of the port would send 800 packets/s,"
                       + limit;
        QTest::newRow("top speed") << QList<double>{100, 0} << true
            << "stream 2 is at top speed, and Safety/MaxPacketRate in "
               "drone.ini sets a limit: give it a rate";
    }

    void engineOverTheRateRefused()
    {
        QFETCH(QList<double>, rates);
        QFETCH(bool, interleaved);
        QFETCH(QString, problem);

        Engine engine(fakeSettings("fake-ok"));
        for (int i = 0; i < rates.size(); i++) {
            OstProto::Stream stream = frameStream();
            stream.mutable_stream_id()->set_id(quint32(i + 1));
            stream.mutable_core()->set_ordinal(quint32(i));
            stream.mutable_control()->set_packets_per_sec(rates.at(i));
            engine.add(stream);
        }
        if (interleaved) {
            OstProto::Port port;
            port.set_transmit_mode(OstProto::kInterleavedTransmit);
            engine.port.modify(port);
        }
        SafetyPolicy policy;
        policy.maxPacketsPerSec = 500;
        engine.port.setSafetyPolicy(policy);

        const BackendResult result = engine.backend.prepare();

        QCOMPARE(result.error, problem);
        QCOMPARE(result.ok, problem.isEmpty());
        if (!problem.isEmpty()) {
            QVERIFY(!engine.backend.start().ok);
            QVERIFY(!engine.backend.isStarting());
        }
    }

    // The mean rate is under the limit; what leaves at once is not
    void engineLongBurstRefused_data()
    {
        QTest::addColumn<int>("streams");
        QTest::addColumn<int>("burst"); // packets; 0: interleaved streams
        QTest::addColumn<double>("pps");    // Safety/MaxPacketRate
        QTest::addColumn<QString>("problem");   // empty: prepared

        const QString over(" would send too much together: %1 packets, over "
                           "the %2 packets that Safety/MaxPacketRate in "
                           "drone.ini lets out in a second");
        QTest::newRow("a long burst") << 1 << 600 << 500.
            << "stream 1" + over.arg("600", "500");
        QTest::newRow("a burst of one second") << 1 << 500 << 500.
            << QString();
        QTest::newRow("a frame of each stream at once") << 3 << 0 << 2.
            << "the schedule of the port" + over.arg("3", "2");
        QTest::newRow("two frames at once") << 2 << 0 << 2. << QString();
    }

    void engineLongBurstRefused()
    {
        QFETCH(int, streams);
        QFETCH(int, burst);
        QFETCH(double, pps);
        QFETCH(QString, problem);

        Engine engine(fakeSettings("fake-ok"));
        for (int i = 0; i < streams; i++) {
            OstProto::Stream stream = frameStream();
            stream.mutable_stream_id()->set_id(quint32(i + 1));
            stream.mutable_core()->set_ordinal(quint32(i));
            OstProto::StreamControl *control = stream.mutable_control();
            if (burst) {
                control->set_unit(OstProto::StreamControl::e_su_bursts);
                control->set_packets_per_burst(quint32(burst));
                control->set_num_bursts(1);
                control->set_bursts_per_sec(0.1);
            } else {
                control->set_packets_per_sec(0.1);
            }
            engine.add(stream);
        }
        if (!burst) {
            OstProto::Port port;
            port.set_transmit_mode(OstProto::kInterleavedTransmit);
            engine.port.modify(port);
        }
        SafetyPolicy policy;
        policy.maxPacketsPerSec = pps;
        engine.port.setSafetyPolicy(policy);

        const BackendResult result = engine.backend.prepare();

        QCOMPARE(result.error, problem);
        QCOMPARE(result.ok, problem.isEmpty());
    }

    void badStatsLine_data()
    {
        QTest::addColumn<QByteArray>("line");
        QTest::addColumn<bool>("good");

        const QByteArray counters =
            R"("opackets": 1, "obytes": 2, "ipackets": 3, "ibytes": 4, )"
            R"("oerrors": 5, "ierrors": 6, "seconds": 1.5})";
        const QByteArray stats = R"({"event": "stats", )" + counters;
        const auto with = [&](const char *what, const char *by) {
            return QByteArray(stats).replace(what, by);
        };

        QTest::newRow("running") << QByteArray(R"({"event": "running"})")
                                 << true;
        QTest::newRow("stats") << stats << true;
        QTest::newRow("end") << with("stats", "end") << true;
        QTest::newRow("error")
            << QByteArray(R"({"event": "error", "message": "no"})") << true;
        QTest::newRow("empty") << QByteArray() << false;
        QTest::newRow("cut") << stats.left(40) << false;
        QTest::newRow("not an object") << QByteArray("[1]") << false;
        QTest::newRow("no event") << QByteArray("{}") << false;
        QTest::newRow("unknown event") << with("stats", "other") << false;
        QTest::newRow("no message")
            << QByteArray(R"({"event": "error"})") << false;
        QTest::newRow("missing counter") << with("obytes", "x") << false;
        QTest::newRow("counter as text") << with("\": 2,", "\": \"2\",")
                                         << false;
        QTest::newRow("negative") << with("\": 3,", "\": -3,") << false;
        QTest::newRow("not whole") << with("\": 3,", "\": 3.5,") << false;
        QTest::newRow("enormous") << with("\": 4,", "\": 1e30,") << false;
        QTest::newRow("over 2^53")
            << with("\": 4,", "\": 9007199254740994,") << false;
        QTest::newRow("no seconds") << with("seconds", "x") << false;
        QTest::newRow("negative seconds") << with("1.5", "-1") << false;
    }

    void badStatsLine()
    {
        QFETCH(QByteArray, line);
        QFETCH(bool, good);

        const std::optional<EngineEvent> event = parseEngineEvent(line,
            {"opackets", "obytes", "ipackets", "ibytes", "oerrors",
             "ierrors"});
        QCOMPARE(event.has_value(), good);
        if (event && (event->kind == EngineEvent::Stats
                      || event->kind == EngineEvent::End)) {
            QCOMPARE(event->counters, (QList<quint64>{1, 2, 3, 4, 5, 6}));
            QCOMPARE(event->seconds, 1.5);
        }
    }

    void enginePort()
    {
        Engine engine(fakeSettings("fake-ok"));
        engine.add(frameStream());
        QCOMPARE(engine.port.name(), "trex:1");
        QVERIFY(engine.port.isDirty());
        QCOMPARE(engine.port.updatePacketList(), 0);
        QVERIFY(!engine.port.isDirty());

        QVERIFY(!engine.port.setTrackStreamStats(true));
        OstProto::Port modified, port;
        modified.set_is_tracking_stream_stats(true);
        engine.port.modify(modified);
        engine.port.protoDataCopyInto(&port);
        QVERIFY(!port.is_tracking_stream_stats());

        QIODevice *capture = engine.port.captureData();
        QVERIFY(capture && capture->isReadable());
        QCOMPARE(capture->size(), 0);
        QVERIFY(!engine.port.isTransmitOn());
    }

    // as on a pcap port: it is sent, with a warning
    void unresolvedMac()
    {
        OstProto::Stream stream = frameStream();
        protocolOf(stream, OstProto::Protocol::kMacFieldNumber)
            ->MutableExtension(OstProto::mac)
            ->set_dst_mac_mode(OstProto::Mac::e_mm_resolve);
        Engine engine(fakeSettings("fake-ok"));
        engine.add(stream);
        const BackendResult result = engine.backend.prepare();
        QVERIFY2(result.ok, qPrintable(result.error));
        QVERIFY2(result.warning.contains("mac resolve failed"),
                 qPrintable(result.warning));
    }

    // TRex sends: its script has to live to stop it
    void theScriptOutlivesDrone()
    {
        QVERIFY(!fakeSettings("fake-ok").scriptSpec().killWithDrone);
    }

    // drone dies at once, mid-transmission
    void droneDeathStopsTheTraffic()
    {
        NEEDS_PYTHON();
        const QString jobPath = logDir_.filePath("death.json");
        const QString logPath = logDir_.filePath("death.log");
        const QString pidPath = logDir_.filePath("death.pid");
        QVERIFY(writeFile(jobPath, kJob));
        qputenv("OST_FAKE_TREX_LOG", QFile::encodeName(logPath));
        qputenv("OST_FAKE_TREX_PID", QFile::encodeName(pidPath));
        const auto cleanup = qScopeGuard([] {
            qunsetenv("OST_FAKE_TREX_PID");
        });

        // the script as drone runs it, by a process that stands in for drone.
        // A stop that takes its time: a kill that came with drone's death
        // would cut it
        const EngineScriptSpec spec =
            fakeSettings("fake-slow-stop").scriptSpec({"--port=1"});
        QProcess drone;
        drone.start(QStringLiteral(JOB_SUPERVISOR),
            QStringList{spec.killWithDrone ? "1" : "0", spec.program}
                + spec.arguments + QStringList{spec.jobPrefix + jobPath});
        QVERIFY(waitForLine(drone, R"("event": "stats")"));
        const qint64 pid = readFile(pidPath).toLongLong();
        QVERIFY(pid > 0 && processExists(pid));

        drone.kill();
        QVERIFY(drone.waitForFinished(20000));
        QTRY_VERIFY_WITH_TIMEOUT(!processExists(pid), 20000);
        const QByteArray calls = readFile(logPath);
        QVERIFY2(calls.contains(R"(["stop", {"ports": [1]}])"),
                 calls.constData());
        QVERIFY2(calls.contains(R"(["disconnect", {"stop_traffic": true, )"
                                R"("release_ports": true}])"),
                 calls.constData());
    }

    // TRex does not answer the stop and nobody is left to kill the script
    void hungStopEndsByItself()
    {
        NEEDS_PYTHON();
        const QString jobPath = logDir_.filePath("hung.json");
        const QString logPath = logDir_.filePath("hung.log");
        QVERIFY(writeFile(jobPath, kJob));
        qputenv("OST_FAKE_TREX_LOG", QFile::encodeName(logPath));

        const EngineScriptSpec script =
            fakeSettings("fake-stuck").scriptSpec({"--port=1"});
        ExternalJobSpec spec;
        spec.program = script.program;
        spec.arguments =
            script.arguments + QStringList{script.jobPrefix + jobPath};
        spec.silenceTimeoutMs = 20000;
        spec.stopGraceMs = 60000;       // not this job

        ExternalJob job;
        std::atomic<bool> sending{false};
        job.start(spec, [&sending](const QByteArray &line) {
            if (line.contains("stats"))
                sending = true;
        });
        QTRY_VERIFY_WITH_TIMEOUT(sending, 20000);

        QElapsedTimer clock;
        clock.start();
        job.requestStop();
        QVERIFY(job.waitForEnd(30000));
        // not before the 5 s that drone gives it
        QVERIFY2(clock.elapsed() > 5000,
                 qPrintable(QString::number(clock.elapsed())));
        QVERIFY(!job.end().killed);
        QCOMPARE(job.end().exitCode, 1);
        const QByteArray calls = readFile(logPath);
        QVERIFY2(calls.contains("wait_on_traffic"), calls.constData());
    }

    void transmitAccumulates()
    {
        NEEDS_PYTHON();
        Engine engine(fakeSettings("fake-ok"));
        engine.add(frameStream());

        for (quint64 run = 1; run <= 2; run++) {
            QVERIFY(engine.backend.prepare().ok);
            QVERIFY(!engine.port.isDirty());
            QVERIFY(engine.backend.start().ok);
            QVERIFY(engine.backend.isStarting());
            QVERIFY(engine.port.isTransmitOn());
            QCOMPARE(engine.backend.state(), JobState::Preparing);
            QVERIFY(!engine.backend.prepare().ok);
            QVERIFY(!engine.backend.start().ok);
            QTRY_VERIFY_WITH_TIMEOUT(!engine.backend.isStarting(), 20000);
            // ends by itself, with no stop()
            QTRY_COMPARE_WITH_TIMEOUT(engine.backend.state(),
                                      JobState::Completed, 20000);
            QVERIFY(!engine.port.isTransmitOn());
            QCOMPARE(engine.backend.failure(), QString());
            QVERIFY(engine.port.lastTransmitDuration() >= 0.5);

            const AbstractPort::PortStats stats = engine.stats();
            QCOMPARE(stats.txPkts, 200 * run);
            QCOMPARE(stats.txBytes, 12000 * run);
            QCOMPARE(stats.rxPkts, 180 * run);
            QCOMPARE(stats.rxBytes, 10800 * run);
            QCOMPARE(stats.txFailures, 2 * run);
            QCOMPARE(stats.txAttempts, 202 * run);
            QCOMPARE(stats.rxErrors, 4 * run);
        }

        const BackendStats snapshot = engine.backend.snapshot();
        QCOMPARE(snapshot.txPkts, 400u);
        QCOMPARE(snapshot.source, "engine");

        QVERIFY(engine.backend.stop().ok);
        engine.port.resetStats();
        QCOMPARE(engine.stats().txPkts, 0u);
        QCOMPARE(engine.stats().rxBytes, 0u);
        // prepare() keeps what was counted
        QVERIFY(engine.backend.prepare().ok);
        QCOMPARE(engine.stats().txPkts, 0u);
        QVERIFY(engine.port.lastTransmitDuration() >= 0.5);
    }

    void stopTransmission()
    {
        NEEDS_PYTHON();
        Engine engine(fakeSettings("fake-endless"));
        engine.add(frameStream());
        QVERIFY(engine.backend.prepare().ok);
        QVERIFY(engine.backend.start().ok);
        QTRY_VERIFY_WITH_TIMEOUT(!engine.backend.isStarting(), 20000);
        QCOMPARE(engine.backend.state(), JobState::Running);

        engine.backend.requestStop();
        engine.backend.requestStop();
        const BackendResult result = engine.backend.stop();
        QVERIFY2(result.ok, qPrintable(result.error));
        QCOMPARE(engine.backend.state(), JobState::Completed);
        QCOMPARE(engine.backend.failure(), QString());
        QVERIFY(engine.stats().txPkts >= 100u);
        QVERIFY(engine.backend.stop().ok);
    }

    void ratesWhileTransmitting()
    {
        NEEDS_PYTHON();
        for (const char *server : {"fake-endless", "fake-ok"}) {
            Engine engine(fakeSettings(server));
            engine.add(frameStream());
            QCOMPARE(engine.stats().txPps, 0u);
            QVERIFY(engine.backend.prepare().ok);
            QVERIFY(engine.backend.start().ok);

            if (server == QByteArray("fake-endless")) {
                QTRY_VERIFY_WITH_TIMEOUT(engine.stats().txPps > 0, 20000);
                const AbstractPort::PortStats stats = engine.stats();
                QVERIFY(stats.txBps > stats.txPps);
                QVERIFY(stats.rxPps > 0 && stats.rxBps > stats.rxPps);
                engine.backend.requestStop();
                QVERIFY(engine.backend.stop().ok);
            } else {    // ends by itself
                QTRY_COMPARE_WITH_TIMEOUT(engine.backend.state(),
                                          JobState::Completed, 20000);
            }
            const AbstractPort::PortStats stats = engine.stats();
            QVERIFY(stats.txPkts > 0);
            QCOMPARE(stats.txPps, 0u);
            QCOMPARE(stats.txBps, 0u);
            QCOMPARE(stats.rxPps, 0u);
            QCOMPARE(stats.rxBps, 0u);
        }
    }

    void ratesOfTwoLines_data()
    {
        QTest::addColumn<QByteArray>("lines");
        QTest::addColumn<QList<quint64>>("rates");

        // opackets = n, obytes = 2n, ipackets = 3n, ibytes = 4n
        const auto line = [](qint64 n, double seconds,
                             const char *event = "stats") {
            return QStringLiteral("{\"event\": \"%1\", \"opackets\": %2, "
                "\"obytes\": %3, \"ipackets\": %4, \"ibytes\": %5, "
                "\"oerrors\": 0, \"ierrors\": 0, \"seconds\": %6}\n")
                .arg(QLatin1String(event)).arg(n).arg(2 * n).arg(3 * n)
                .arg(4 * n).arg(seconds).toLatin1();
        };
        const auto rates = [](quint64 r) {
            return QList<quint64>{r, 2 * r, 3 * r, 4 * r, 0, 0};
        };
        const quint64 top = quint64(1) << 53;

        QTest::newRow("first line, against second 0")
            << line(100, 2) << rates(50);
        QTest::newRow("two lines")
            << line(100, 1) + line(400, 3) << rates(150);
        QTest::newRow("the same seconds")
            << line(100, 1) + line(400, 1) << rates(0);
        QTest::newRow("seconds that go back")
            << line(100, 2) + line(400, 1) << rates(0);
        QTest::newRow("counters that go back")
            << line(400, 1) + line(100, 2) << rates(0);
        QTest::newRow("at second 0") << line(100, 0) << rates(0);
        QTest::newRow("almost no time")
            << line(100, 1e-300) << QList<quint64>{top, top, top, top, 0, 0};
        QTest::newRow("after the end line")
            << line(100, 1) + line(400, 3, "end") << rates(0);
    }

    void ratesOfTwoLines()
    {
        NEEDS_PYTHON();
        QFETCH(QByteArray, lines);
        QFETCH(QList<quint64>, rates);

        // writes the lines of the job file, then "running": all are read
        TrexSettings settings = fakeSettings("fake-ok");
        settings.script = logDir_.filePath("lines.py");
        QVERIFY(writeFile(settings.script,
            "import os, sys\n"
            "with open(sys.argv[-1].split('=', 1)[1]) as job:\n"
            "    sys.stdout.write(job.read())\n"
            "sys.stdout.flush()\n"
            "while os.read(0, 4096):\n"
            "    pass\n"));
        EngineScript script(settings.scriptSpec(), {"opackets", "obytes",
            "ipackets", "ibytes", "oerrors", "ierrors"});
        QByteArray job = lines;
        const bool ends = lines.contains("\"end\"");
        if (!ends)      // nothing is read after an end line
            job += "{\"event\": \"running\"}\n";
        QCOMPARE(script.start(job), QString());
        if (ends) {
            QTRY_COMPARE_WITH_TIMEOUT(script.seconds(), 3.0, 20000);
        } else {
            QTRY_COMPARE_WITH_TIMEOUT(script.state(), JobState::Running,
                                      20000);
        }
        QCOMPARE(script.rates(), rates);
        script.requestStop();
        script.waitForEnd();
    }

    void nothingToSend()
    {
        Engine engine(fakeSettings("fake-ok"));
        QVERIFY(engine.backend.prepare().ok);
        QVERIFY(engine.backend.start().ok);
        QVERIFY(!engine.backend.isStarting());
        QCOMPARE(engine.backend.state(), JobState::Completed);
    }

    void engineFails_data()
    {
        QTest::addColumn<QString>("server");
        QTest::addColumn<bool>("starts");       // reaches "running"
        QTest::addColumn<QString>("failure");   // part of it
        QTest::addColumn<bool>("mayStillSend");

        QTest::newRow("no connection") << "fake-refused" << false
            << "connection refused" << false;
        QTest::newRow("says nothing") << "fake-hang" << false
            << "said nothing" << true;
        QTest::newRow("no Python") << "no-python" << false
            << "could not be run" << false;
        QTest::newRow("dies half way") << "fake-dies" << true
            << "stopped answering" << true;
        QTest::newRow("bad counters") << "fake-negative" << true
            << "cannot be read" << false;
    }

    void engineFails()
    {
        NEEDS_PYTHON();
        QFETCH(QString, server);
        QFETCH(bool, starts);
        QFETCH(QString, failure);
        QFETCH(bool, mayStillSend);

        TrexSettings settings = fakeSettings(server);
        if (server == "fake-hang")
            settings.silenceTimeoutMs = 1500;
        if (server == "no-python")
            settings.python = logDir_.filePath("no-such-python");
        Engine engine(settings);
        engine.add(frameStream());
        QVERIFY(engine.backend.prepare().ok);
        QVERIFY(engine.backend.start().ok);
        QTRY_VERIFY_WITH_TIMEOUT(!engine.backend.isStarting(), 20000);
        QCOMPARE(engine.backend.state() == JobState::Running, starts);
        QTRY_COMPARE_WITH_TIMEOUT(engine.backend.state(), JobState::Failed,
                                  20000);
        QVERIFY(!engine.port.isTransmitOn());

        QTRY_VERIFY_WITH_TIMEOUT(
            engine.backend.failure().contains(failure), 20000);
        const QString text = engine.backend.failure();
        QCOMPARE(text.contains("may still be transmitting"), mayStillSend);

        // the next start begins clean
        QVERIFY(engine.backend.prepare().ok);
        QCOMPARE(engine.backend.failure(), QString());
    }

    void killedAtStop()
    {
        NEEDS_PYTHON();
        TrexSettings settings = fakeSettings("fake-stuck");
        settings.stopGraceMs = 1000;
        Engine engine(settings);
        engine.add(frameStream());
        QVERIFY(engine.backend.prepare().ok);
        QVERIFY(engine.backend.start().ok);
        QTRY_VERIFY_WITH_TIMEOUT(!engine.backend.isStarting(), 20000);

        engine.backend.requestStop();
        const BackendResult result = engine.backend.stop();
        QVERIFY(!result.ok);
        QVERIFY2(result.error.contains("may still be transmitting"),
                 qPrintable(result.error));
        QCOMPARE(engine.backend.state(), JobState::Failed);
        QCOMPARE(engine.backend.failure(), result.error);
        QVERIFY(engine.backend.stop().ok);      // told once
    }

    void relativePathRefused_data()
    {
        QTest::addColumn<QString>("python");
        QTest::addColumn<QString>("clientPath");
        QTest::addColumn<QString>("ports");
        QTest::addColumn<QString>("server");
        QTest::addColumn<QString>("key");       // the one the problem names

        const QString file = QStringLiteral(OST_TREX_SCRIPT); // any file
        const QString dir = QStringLiteral(OST_TREX_FAKE);
        const auto row = [&](const char *name, const QString &python,
                             const QString &clientPath,
                             const char *key = "Python") {
            QTest::newRow(name)
                << python << clientPath << "0" << "trex1" << key;
        };
        row("relative Python", "python3", dir);
        row("empty Python", "", dir);
        row("Python that does not exist", dir + "/none", dir);
        row("Python that is a folder", dir, dir);
        row("relative client path", file, ".", "ClientPath");
        row("empty client path", file, "", "ClientPath");
        row("client path that does not exist", file, dir + "/none",
            "ClientPath");
        const auto other = [&](const char *name, const char *ports,
                               const char *server, const char *key) {
            QTest::newRow(name) << file << dir << ports << server << key;
        };
        other("no ports", "", "trex1", "Ports");
        other("port 256", "0,256", "trex1", "Ports");
        other("port twice", "1,1", "trex1", "Ports");
        other("not a number", "a", "trex1", "Ports");
        other("server as an option", "0", "-x", "Server");
        other("server with a space", "0", "a b", "Server");
    }

    void relativePathRefused()
    {
        QFETCH(QString, python);
        QFETCH(QString, clientPath);
        QFETCH(QString, ports);
        QFETCH(QString, server);
        QFETCH(QString, key);

        QSettings settings(logDir_.filePath("refused.ini"),
                           QSettings::IniFormat);
        settings.setValue(kTrexPythonKey, python);
        settings.setValue(kTrexClientPathKey, clientPath);
        settings.setValue(kTrexPortsKey, ports);
        settings.setValue(kTrexServerKey, server);
        // the caller prints it: a warning of Qt is lost in a Release drone
        QTest::failOnWarning();
        QString problem;
        QVERIFY(createTrexPorts(settings, QStringLiteral(OST_TREX_SCRIPT), 3,
                                &problem).isEmpty());
        QVERIFY2(problem.startsWith("Engines/TRex/" + key + ' '),
                 qPrintable(problem));
    }

    void portsFromSettings()
    {
        QSettings none(logDir_.filePath("none.ini"), QSettings::IniFormat);
        QTest::failOnWarning();
        QString problem = "of before";
        QVERIFY(createTrexPorts(none, QStringLiteral(OST_TREX_SCRIPT), 3,
                                &problem).isEmpty());
        QCOMPARE(problem, QString());

        const QString path = logDir_.filePath("drone.ini");
        QVERIFY(writeFile(path, "[Engines]\nTRex\\Python="
            OST_TREX_SCRIPT "\nTRex\\ClientPath=" OST_TREX_FAKE
            "\nTRex\\Ports=0,1\n"));
        QSettings settings(path, QSettings::IniFormat);
        const QList<ScriptPort> ports = createTrexPorts(settings,
            QStringLiteral(OST_TREX_SCRIPT), 3, &problem);
        QCOMPARE(problem, QString());
        QCOMPARE(ports.size(), 2);
        for (int i = 0; i < 2; i++) {
            QCOMPARE(ports.at(i).port->id(), 3 + i);
            QCOMPARE(ports.at(i).port->name(),
                     i ? "trex:1" : "trex:0");
            QCOMPARE(ports.at(i).backend->capabilities().engineId,
                     "trex-stl");
        }
        for (const ScriptPort &port : ports) {
            delete port.backend;
            delete port.port;
        }
    }

    void scriptWithFakeClient_data()
    {
        QTest::addColumn<QString>("server");
        QTest::addColumn<int>("exitCode");
        QTest::addColumn<QString>("events");    // one name per line
        QTest::addColumn<QString>("error");     // part of its message
        QTest::addColumn<QString>("calls");     // after STLClient()

        const QString begin = "connect acquire remove_all_streams clear_stats "
                              "add_streams start ";

        QTest::newRow("runs to the end") << "fake-ok" << 0
            << "running stats end" << ""
            << begin + "get_stats wait_on_traffic get_stats disconnect";
        QTest::newRow("client writes to stdout") << "fake-noisy" << 0
            << "running stats end" << ""
            << begin + "get_stats wait_on_traffic get_stats disconnect";
        QTest::newRow("stopped") << "fake-endless" << 0
            << "running stats end" << ""
            << begin + "get_stats stop wait_on_traffic get_stats disconnect";
        QTest::newRow("stopped before the start") << "fake-slow" << 1
            << "error" << "stopped before"
            << "connect acquire remove_all_streams clear_stats add_streams "
               "disconnect";
        QTest::newRow("no connection") << "fake-refused" << 1
            << "error" << "connection refused" << "connect disconnect";
        QTest::newRow("port taken") << "fake-busy" << 1
            << "error" << "owned by another user"
            << "connect acquire disconnect";
        QTest::newRow("fails half way") << "fake-dies" << 1
            << "running stats error" << "stopped answering"
            << begin + "get_stats get_stats disconnect";
        QTest::newRow("no client library") << "" << 1
            << "error" << "trex" << "";
    }

    void scriptWithFakeClient()
    {
#ifndef OST_PYTHON3
        QSKIP("no Python 3 interpreter");
#else
        QFETCH(QString, server);
        QFETCH(int, exitCode);
        QFETCH(QString, events);
        QFETCH(QString, error);
        QFETCH(QString, calls);

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString jobPath = dir.filePath("job.json");
        const QString logPath = dir.filePath("calls.log");
        QVERIFY(writeFile(jobPath, kJob));
        qputenv("OST_FAKE_TREX_LOG", QFile::encodeName(logPath));

        ExternalJobSpec spec;
        spec.program = QStringLiteral(OST_PYTHON3);
        spec.arguments = QStringList{
            "-I", "-B", QStringLiteral(OST_TREX_SCRIPT),
            // no server: a folder without the client library
            "--client-path=" + (server.isEmpty()
                    ? dir.path() : QStringLiteral(OST_TREX_FAKE)),
            "--server=" + (server.isEmpty() ? QString("fake-ok") : server),
            "--port=1", "--job=" + jobPath};
        spec.silenceTimeoutMs = 20000;

        QList<QJsonObject> lines;      // written by the thread of the job
        ExternalJob job;
        job.start(spec, [&](const QByteArray &line) {
            lines.append(parse(line).object());
            if (server == "fake-endless"
                    && lines.last().value("event") == "stats")
                job.requestStop();
        });
        if (server == "fake-slow")
            job.requestStop();
        QVERIFY(job.waitForEnd(30000));

        const QByteArray errorTail = job.end().errorTail;
        QVERIFY2(!job.end().killed, errorTail.constData());
        QVERIFY2(job.end().exitCode == exitCode, errorTail.constData());

        QStringList names;
        for (const QJsonObject &line : lines)
            names.append(line.value("event").toString());
        QVERIFY2(names.join(' ') == events,
                qPrintable(names.join(' ') + '\n' + errorTail));

        if (!error.isEmpty()) {
            const QString message = lines.last().value("message").toString();
            QVERIFY2(message.contains(error), qPrintable(message));
        }

        if (names.last() == "end") {
            const QJsonObject end = lines.last();
            QCOMPARE(end.value("opackets").toInt(), 200);
            QCOMPARE(end.value("obytes").toInt(), 12000);
            QCOMPARE(end.value("ipackets").toInt(), 180);
            QCOMPARE(end.value("ibytes").toInt(), 10800);
            QCOMPARE(end.value("oerrors").toInt(), 2);
            QCOMPARE(end.value("ierrors").toInt(), 4);
            QVERIFY(end.value("seconds").toDouble() >= 0.5);
            QCOMPARE(end.value("stopped").toBool(), server == "fake-endless");
            QCOMPARE(end.size(), 9);
            QCOMPARE(lines.at(1).value("opackets").toInt(), 100);
            QCOMPARE(lines.at(1).size(), 8);
        }
        if (server == "fake-noisy")
            QVERIFY(errorTail.contains("noise from TRex in start"));

        QStringList made;
        QFile log(logPath);
        if (log.open(QIODevice::ReadOnly)) {
            while (!log.atEnd()) {
                const QJsonArray call = parse(log.readLine()).array();
                const QString name = call.at(0).toString();
                const QJsonObject args = call.at(1).toObject();
                made.append(name);

                QJsonObject expected;
                if (name == "STLClient")
                    expected = {{"username", "ostinato-drone"},
                                {"server", server}};
                else if (name == "disconnect")
                    expected = {{"stop_traffic", true},
                                {"release_ports", true}};
                else if (name != "connect") {
                    expected = {{"ports", QJsonArray{1}}};
                    if (name == "acquire")
                        expected.insert("force", false);
                    if (name == "start") {
                        expected.insert("mult", "1");
                        expected.insert("force", false);
                        expected.insert("duration", -1);
                    }
                    if (name == "add_streams")
                        expected.insert("streams", parse(kStreams).array());
                }
                QCOMPARE(args, expected);
            }
        }
        QCOMPARE(made.join(' '),
                calls.isEmpty() ? QString() : "STLClient " + calls);
#endif
    }

    void astfTakesTheOtherPort()
    {
        NEEDS_PYTHON();
        writeDroneIni("fake-open", "0,1");
        MyService service;
        apply(service, 1, frameStream());
        Owner owner(service, 0);
        QVERIFY(PortManager::instance()->backend(1)->capabilities()
                    .statefulTcp);

        const OstProto::Ack started = owner.startAstf(astfProfile());
        QVERIFY2(started.status() == OstProto::Ack::kRpcSuccess,
                 started.notes().c_str());
        QVERIFY(statsOf(service, 0).state().is_transmit_on());
        QVERIFY(statsOf(service, 1).state().is_transmit_on());
        QVERIFY(!statsOf(service, 1).has_astf());

        const OstProto::Ack refused = startPorts(service, 2);
        QCOMPARE(refused.status(), OstProto::Ack::kRpcError);

        // through the port that does not have the job
        OstProto::PortIdList other;
        other.add_port_id()->set_id(1);
        OstProto::Ack ack;
        service.stopTransmit(nullptr, &other, &ack,
                             google::protobuf::NewCallback(&nothing));
        QVERIFY2(ack.status() == OstProto::Ack::kRpcSuccess,
                 ack.notes().c_str());
        QVERIFY(!statsOf(service, 0).state().is_transmit_on());
        QVERIFY(!statsOf(service, 1).state().is_transmit_on());

        OstProto::PortIdList stl = other;
        service.startTransmit(nullptr, &stl, &ack,
                              google::protobuf::NewCallback(&nothing));
        QVERIFY2(ack.status() == OstProto::Ack::kRpcSuccess,
                 ack.notes().c_str());
        service.stopTransmit(nullptr, &stl, &ack,
                             google::protobuf::NewCallback(&nothing));
    }

    void astfRunReports()
    {
        NEEDS_PYTHON();
        writeDroneIni("fake-drops", "0,1");
        MyService service;
        apply(service, 0, frameStream());
        Owner owner(service, 0);

        const OstProto::Ack started = owner.startAstf(astfProfile());
        QVERIFY2(started.status() == OstProto::Ack::kRpcSuccess,
                 started.notes().c_str());
        QTRY_VERIFY_WITH_TIMEOUT(
            !statsOf(service).state().is_transmit_on(), 20000);

        const OstProto::PortStats stats = statsOf(service);
        QCOMPARE(stats.astf().attempted(), 100u);
        QCOMPARE(stats.astf().established(), 95u);
        QCOMPARE(stats.astf().closed(), 95u);
        QCOMPARE(stats.astf().errors(), 5u);
        QCOMPARE(stats.astf().notes(), "5 of 100 connections were not "
                 "established (client tcps_conndrops 5)");
        QCOMPARE(stats.tx_pkts(), 0u);
        QCOMPARE(stats.tx_bytes(), 0u);
        QCOMPARE(stats.rx_pkts(), 0u);
        QVERIFY(stats.tx_duration() > 0);
        QVERIFY(!stats.has_tx_error());
        QVERIFY(!statsOf(service, 1).has_astf());

        owner.release();
        QCOMPARE(startPorts(service, 1).status(), OstProto::Ack::kRpcSuccess);
        QVERIFY(!statsOf(service).has_astf());
        stopPorts(service, 1);
        QVERIFY(statsOf(service).tx_pkts() > 0);    // the counts of the STL
    }

    void astfIsLimited_data()
    {
        QTest::addColumn<QString>("key");   // that refuses it; empty: none
        QTest::addColumn<double>("maxBits");
        QTest::addColumn<double>("maxPackets");
        QTest::addColumn<int>("maxSeconds");
        QTest::addColumn<bool>("targets");
        QTest::newRow("targets") << kSafetyAllowedTargetsKey << 0.0 << 0.0
                                 << 0 << true;
        QTest::newRow("rate") << kSafetyMaxRateKey << 1e9 << 0.0 << 0 << false;
        QTest::newRow("packet rate") << kSafetyMaxPacketRateKey << 0.0 << 1e6
                                     << 0 << false;
        QTest::newRow("duration") << kSafetyMaxDurationKey << 0.0 << 0.0 << 9
                                  << false;
        QTest::newRow("fits") << QString() << 0.0 << 0.0 << 10 << false;
    }

    void astfIsLimited()
    {
        QFETCH(QString, key);
        QFETCH(double, maxBits);
        QFETCH(double, maxPackets);
        QFETCH(int, maxSeconds);
        QFETCH(bool, targets);
        SafetyPolicy policy;
        policy.maxBitsPerSec = maxBits;
        policy.maxPacketsPerSec = maxPackets;
        policy.maxTransmitSeconds = maxSeconds;
        if (targets)
            policy.targets = {{QHostAddress("10.0.0.0"), 8}};
        Engine engine(fakeSettings("fake-ok"));
        engine.port.setSafetyPolicy(policy);

        const BackendResult result =
            engine.backend.prepareAstf(astfProfile());

        QVERIFY2(result.ok == key.isEmpty(), qPrintable(result.error));
        QVERIFY2(key.isEmpty() || result.error.contains(key),
                 qPrintable(result.error));
    }

    void astfInvalidProfileRunsNothing()
    {
        NEEDS_PYTHON();
        const QString log = logDir_.filePath("astf.log");
        qputenv("OST_FAKE_TREX_LOG", QFile::encodeName(log));
        Engine engine(fakeSettings("fake-ok"));
        OstProto::AstfProfile profile = astfProfile();
        profile.set_client_net("home");
        profile.set_duration_sec(0);

        const BackendResult result = engine.backend.prepareAstf(profile);

        QVERIFY(!result.ok);
        QVERIFY2(result.error.startsWith("client_net: "),
                 qPrintable(result.error));
        QVERIFY2(result.error.contains("; duration_sec: "),
                 qPrintable(result.error));
        QVERIFY(!engine.backend.start().ok);
        QVERIFY(!engine.backend.astfStats());
        QVERIFY(!QFile::exists(log));

        // one that is refused leaves what the one before counted
        QVERIFY(engine.backend.prepareAstf(astfProfile()).ok);
        QVERIFY(engine.backend.start().ok);
        QTRY_VERIFY_WITH_TIMEOUT(!engine.backend.isTransmitting(), 20000);
        QVERIFY(!engine.backend.prepareAstf(profile).ok);
        QCOMPARE(engine.backend.astfStats()->attempted(), 100u);
        QCOMPARE(engine.backend.state(), JobState::Completed);
    }

    // All of them through MyService, as a client uses it
    void enginePortRuns()
    {
        NEEDS_PYTHON();
        writeDroneIni("fake-endless", "1");
        MyService service;
        apply(service, 0, frameStream());

        OstProto::PortConfigList config;
        const OstProto::PortIdList ids = portIds(1);
        service.getPortConfig(nullptr, &ids, &config,
                              google::protobuf::NewCallback(&nothing));
        QCOMPARE(config.port(0).name(), "trex:1");

        // init() of the port makes no emulated device
        OstProto::PortId id;
        id.set_id(0);
        OstProto::PortDeviceList devices;
        PbRpcController devicesController(nullptr, nullptr);
        service.getDeviceList(&devicesController, &id, &devices,
                              google::protobuf::NewCallback(&nothing));
        QCOMPARE(devices.ExtensionSize(OstEmul::device), 0);

        quint64 sent = 0;
        for (int run = 0; run < 2; run++) {
            const OstProto::Ack started = startPorts(service, 1);
            QVERIFY2(started.status() == OstProto::Ack::kRpcSuccess,
                     started.notes().c_str());
            // the engine is up when startTransmit() returns
            QVERIFY(statsOf(service).state().is_transmit_on());
            QVERIFY(!statsOf(service).has_tx_error());

            const OstProto::Ack stopped = stopPorts(service, 1);
            QVERIFY2(stopped.status() == OstProto::Ack::kRpcSuccess,
                     stopped.notes().c_str());
            const OstProto::PortStats stats = statsOf(service);
            QVERIFY(!stats.state().is_transmit_on());
            QVERIFY(!stats.has_tx_error());
            QVERIFY(stats.tx_pkts() > sent);
            sent = stats.tx_pkts();
        }

        const OstProto::PortIdList ports = portIds(1);
        OstProto::Ack ack;
        service.clearStats(nullptr, &ports, &ack,
                           google::protobuf::NewCallback(&nothing));
        QCOMPARE(statsOf(service).tx_pkts(), 0u);

        service.startCapture(nullptr, &ports, &ack,
                             google::protobuf::NewCallback(&nothing));
        service.stopCapture(nullptr, &ports, &ack,
                            google::protobuf::NewCallback(&nothing));
        OstProto::CaptureBuffer buffer;
        PbRpcController controller(nullptr, nullptr);
        service.getCaptureBuffer(&controller, &id, &buffer,
                                 google::protobuf::NewCallback(&nothing));
        QVERIFY(controller.binaryBlob());
        QCOMPARE(controller.binaryBlob()->size(), 0);
    }

    void fourPortsShareTheDeadline_data()
    {
        QTest::addColumn<QString>("server");
        QTest::addColumn<int>("startTimeoutMs");
        QTest::addColumn<bool>("starts");
        // of Start and Stop: more than one port takes, far less than four
        QTest::addColumn<int>("maxStartMs");
        QTest::addColumn<int>("maxStopMs");
        // getStats() while the engines start, one about every 30 ms
        QTest::addColumn<int>("minAnswered");

        // connect() takes 2 s
        QTest::newRow("slow to start") << "fake-slow" << 20000 << true
                                       << 7000 << 15000 << 5;
        // the 1 s deadline, then 5 s of grace for the four
        QTest::newRow("never answers") << "fake-hang" << 1000 << false
                                       << 18000 << 15000 << 5;
        // stopping takes the 5 s of grace; it starts as soon as Python does,
        // which may be too soon to ask
        QTest::newRow("ignores stop") << "fake-stuck" << 20000 << true
                                      << 15000 << 18000 << 0;
    }

    void fourPortsShareTheDeadline()
    {
        NEEDS_PYTHON();
        QFETCH(QString, server);
        QFETCH(int, startTimeoutMs);
        QFETCH(bool, starts);
        QFETCH(int, maxStartMs);
        QFETCH(int, maxStopMs);
        QFETCH(int, minAnswered);

        writeDroneIni(server, "0,1,2,3");
        MyService service;
        service.setEngineStartTimeout(startTimeoutMs);
        for (int port = 0; port < 4; port++)
            apply(service, port, frameStream());

        int answered = 0;   // by getStats() while the engines start
        Starting start(service, 4);
        while (!start.thread->wait(20)) {
            if (statsOf(service, 3).state().is_transmit_on())
                answered++;
            // the write lock of the stop after the deadline can hold it
            if (!starts && answered >= 5)
                break;
        }
        QVERIFY(start.thread->wait(30000));
        QVERIFY2(start.msecs < maxStartMs,
                 qPrintable(QString::number(start.msecs)));
        QVERIFY2(answered >= minAnswered,
                 qPrintable(QString::number(answered)));
        const QString notes = QString::fromStdString(start.ack.notes());
        QCOMPARE(start.ack.status() == OstProto::Ack::kRpcSuccess, starts);
        if (!starts) {
            QCOMPARE(notes.count("the engine did not start in 1 s"), 4);
            for (int port = 0; port < 4; port++) {
                QVERIFY(!statsOf(service, port).state().is_transmit_on());
                QVERIFY(statsOf(service, port).has_tx_error());
            }
        }

        QElapsedTimer clock;
        clock.start();
        stopPorts(service, 4);
        QVERIFY2(clock.elapsed() < maxStopMs,
                 qPrintable(QString::number(clock.elapsed())));
        for (int port = 0; port < 4; port++)
            QVERIFY(!statsOf(service, port).state().is_transmit_on());
    }

    void startWhileStartingIsRefused()
    {
        NEEDS_PYTHON();
        writeDroneIni("fake-slow", "0");
        MyService service;
        apply(service, 0, frameStream());

        Starting start(service, 1);
        QTRY_VERIFY_WITH_TIMEOUT(statsOf(service).state().is_transmit_on(),
                                 20000);
        const OstProto::Ack second = startPorts(service, 1);
        QCOMPARE(second.status(), OstProto::Ack::kRpcError);
        QVERIFY2(second.notes().find("the port is transmitting")
                     != std::string::npos, second.notes().c_str());

        QVERIFY(start.thread->wait(30000));
        QVERIFY2(start.ack.status() == OstProto::Ack::kRpcSuccess,
                 start.ack.notes().c_str());
        QVERIFY(!statsOf(service).has_tx_error());
    }

    void stopWhileStartingFailsTheStart()
    {
        NEEDS_PYTHON();
        writeDroneIni("fake-slow", "0");
        MyService service;
        apply(service, 0, frameStream());

        Starting start(service, 1);
        QTRY_VERIFY_WITH_TIMEOUT(statsOf(service).state().is_transmit_on(),
                                 20000);
        stopPorts(service, 1);

        QVERIFY(start.thread->wait(30000));
        QCOMPARE(start.ack.status(), OstProto::Ack::kRpcError);
        QVERIFY2(start.ack.notes().find("stopped before the traffic started")
                     != std::string::npos, start.ack.notes().c_str());
        QVERIFY(!statsOf(service).state().is_transmit_on());
    }

    void failureHalfWayIsInTheStats()
    {
        NEEDS_PYTHON();
        writeDroneIni("fake-dies", "0");
        MyService service;
        apply(service, 0, frameStream());

        QCOMPARE(startPorts(service, 1).status(), OstProto::Ack::kRpcSuccess);
        QTRY_VERIFY_WITH_TIMEOUT(statsOf(service).has_tx_error(), 20000);
        QVERIFY(!statsOf(service).state().is_transmit_on());
        QVERIFY(QString::fromStdString(statsOf(service).tx_error())
                    .contains("stopped answering"));

        // a new start begins clean
        QCOMPARE(startPorts(service, 1).status(), OstProto::Ack::kRpcSuccess);
        QVERIFY(!statsOf(service).has_tx_error());
        QCOMPARE(stopPorts(service, 1).status(), OstProto::Ack::kRpcSuccess);
    }

private:
    void writeDroneIni(const QString &server, const QString &ports)
    {
        qputenv("OST_FAKE_TREX_LOG",
                QFile::encodeName(logDir_.filePath("calls.log")));
        droneIni = logDir_.filePath("service.ini");
        QSettings settings(droneIni, QSettings::IniFormat);
#ifdef OST_PYTHON3
        settings.setValue(kTrexPythonKey, QStringLiteral(OST_PYTHON3));
#endif
        settings.setValue(kTrexClientPathKey, QStringLiteral(OST_TREX_FAKE));
        settings.setValue(kTrexServerKey, server);
        settings.setValue(kTrexPortsKey, ports);
    }

    QTemporaryDir logDir_;
};

QTEST_GUILESS_MAIN(TestTrexStl)
#include "tst_trexstl.moc"
