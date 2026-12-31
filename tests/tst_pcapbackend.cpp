/*
Copyright (C) 2010-2016 Srivats P.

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

// drone's pcap engine (server/pcapbackend.cpp) on a BenchPort, with no adapter,
// and the counters of its TX threads. The real PcapTxThread is tested on Linux
// only, on a pcap_open_dead() handle: every send fails, with no network and no
// permissions

#include "benchport.h"
#include "eth2.pb.h"
#include "framevalueattrib.h"
#include "ip4.pb.h"
#include "mac.pb.h"
#include "pcapbackend.h"
#include "pcaptxstats.h"
#include "protocolmanager.h"
#include "sign.h"
#include "statstuple.h"
#include "streambase.h"
#include "userscript.pb.h"
#include "version.h"

#ifdef Q_OS_LINUX
#include "pcaptransmitter.h"
#include "pcaptxthread.h"
#endif

#include <QElapsedTimer>
#include <QTest>
#include <QThread>

#include <chrono>
#include <functional>
#include <memory>
#include <optional>

using Setup = std::function<void(BenchPort&)>;
Q_DECLARE_METATYPE(Setup)

extern ProtocolManager *OstProtocolManager;

namespace {

// 'packets' packets, each of its own length from 64 bytes, so that each one is
// appended to the packet list
void addStream(BenchPort &port, int packets = 100, int minLength = 64)
{
    OstProto::Stream proto;
    proto.mutable_core()->set_is_enabled(true);
    if (packets > 1) {
        proto.mutable_core()->set_len_mode(OstProto::StreamCore::e_fl_inc);
        proto.mutable_core()->set_frame_len_min(quint32(minLength));
        proto.mutable_core()->set_frame_len_max(
            quint32(minLength + packets - 1));
    } else {
        proto.mutable_core()->set_frame_len(quint32(minLength));
    }
    proto.mutable_control()->set_num_packets(quint32(packets));
    auto *stream = new StreamBase(port.id());
    stream->protoDataCopyFrom(proto);
    stream->setId(quint32(port.streamCount() + 1));
    port.addStream(stream);
    port.setDirty();
}

// A stream whose destination MAC has to be resolved, with no device to do it
void addUnresolvedStream(BenchPort &port)
{
    OstProto::Stream proto;
    proto.mutable_core()->set_is_enabled(true);
    auto *protocol = proto.add_protocol();
    protocol->mutable_protocol_id()->set_id(
        OstProto::Protocol::kMacFieldNumber);
    // Its source MAC is fixed; the destination one is resolved by default
    protocol->MutableExtension(OstProto::mac)->set_src_mac_mode(
        OstProto::Mac::e_mm_fixed);
    protocol->MutableExtension(OstProto::mac)->set_src_mac(1);
    auto *stream = new StreamBase(port.id());
    stream->protoDataCopyFrom(proto);
    stream->setId(1);
    port.addStream(stream);
    port.setDirty();
}

void setInterleaved(BenchPort &port)
{
    OstProto::Port config;
    config.set_transmit_mode(OstProto::kInterleavedTransmit);
    port.modify(config);
}

// A stream of fixed length sent at 'rate' packets per second, or, with
// 'burstSize', in 'numBursts' bursts of it, 'rate' of them per second
void addRateStream(BenchPort &port, double rate, int frameLen = 64,
                   std::optional<quint32> burstSize = {},
                   quint32 numBursts = 1)
{
    OstProto::Stream proto;
    proto.mutable_core()->set_is_enabled(true);
    proto.mutable_core()->set_frame_len(quint32(frameLen));
    OstProto::StreamControl *control = proto.mutable_control();
    control->set_num_packets(1);
    if (burstSize) {
        control->set_unit(OstProto::StreamControl::e_su_bursts);
        control->set_bursts_per_sec(rate);
        control->set_packets_per_burst(*burstSize);
        control->set_num_bursts(numBursts);
    } else {
        control->set_packets_per_sec(rate);
    }
    auto *stream = new StreamBase(port.id());
    stream->protoDataCopyFrom(proto);
    stream->setId(quint32(port.streamCount() + 1));
    port.addStream(stream);
    port.setDirty();
}

// A stream whose frames take, in turn, the lengths of a list of 4 byte ones:
// none has data to send. The payload makes it of variable size, as drone sees
// it in both transmit modes
void addEmptyVariableStream(BenchPort &port)
{
    OstProto::Stream proto;
    proto.mutable_core()->set_is_enabled(true);
    proto.mutable_core()->set_len_mode(OstProto::StreamCore::e_fl_list);
    auto *entry = proto.mutable_core()->add_length_list();
    entry->set_length(4);
    entry->set_weight(2);
    proto.add_protocol()->mutable_protocol_id()->set_id(
        OstProto::Protocol::kPayloadFieldNumber);
    proto.mutable_control()->set_unit(OstProto::StreamControl::e_su_bursts);
    proto.mutable_control()->set_packets_per_burst(20'000'000);
    proto.mutable_control()->set_num_bursts(1);
    proto.mutable_control()->set_bursts_per_sec(0);
    auto *stream = new StreamBase(port.id());
    stream->protoDataCopyFrom(proto);
    stream->setId(quint32(port.streamCount() + 1));
    port.addStream(stream);
    port.setDirty();
}

SafetyPolicy limits(double mbits, double pps)
{
    SafetyPolicy policy;
    policy.maxBitsPerSec = mbits * 1e6;
    policy.maxPacketsPerSec = pps;
    return policy;
}

SafetyPolicy targets(const QString &subnet)
{
    SafetyPolicy policy;
    policy.targets.append(QHostAddress::parseSubnet(subnet));
    return policy;
}

void addProto(BenchPort &port, const OstProto::Stream &proto)
{
    auto *stream = new StreamBase(port.id());
    stream->protoDataCopyFrom(proto);
    stream->setId(quint32(port.streamCount() + 1));
    stream->setOrdinal(quint32(port.streamCount()));
    port.addStream(stream);
    port.setDirty();
}

// 'variants' frame lengths from 64 bytes, sent in turn: 'count' packets at
// 'rate' per second, or, with 'burstSize', 'count' bursts of it, 'rate' per
// second
OstProto::Stream varied(int variants, double rate, quint32 count,
                        quint32 burstSize = 0)
{
    OstProto::Stream proto;
    OstProto::StreamCore *core = proto.mutable_core();
    core->set_is_enabled(true);
    core->set_frame_len(64);
    if (variants > 1) {
        core->set_len_mode(OstProto::StreamCore::e_fl_inc);
        core->set_frame_len_min(64);
        core->set_frame_len_max(quint32(64 + variants - 1));
    }
    OstProto::StreamControl *control = proto.mutable_control();
    if (burstSize) {
        control->set_unit(OstProto::StreamControl::e_su_bursts);
        control->set_bursts_per_sec(rate);
        control->set_packets_per_burst(burstSize);
        control->set_num_bursts(count);
    } else {
        control->set_num_packets(count);
        control->set_packets_per_sec(rate);
    }
    return proto;
}

qint64 ns(long sec, long nsec) { return qint64(sec) * 1000000000 + nsec; }

// The times of the list: "repeats delay: time/length ..." for each set
QStringList timesOf(const BenchPort &port)
{
    QStringList lines;
    for (const BenchPort::Set &set : port.sets) {
        QString line = QString("%1 %2:").arg(set.repeats)
                           .arg(ns(set.delaySec, set.delayNsec));
        for (const BenchPort::Sent &sent : set.packets)
            line += QString(" %1/%2").arg(ns(sent.sec, sent.nsec))
                        .arg(sent.frame.size());
        lines.append(line);
    }
    return lines;
}

QByteArray bytesOf(const BenchPort &port)
{
    QByteArray bytes;
    for (const BenchPort::Set &set : port.sets)
        for (const BenchPort::Sent &sent : set.packets)
            bytes += sent.frame;
    return bytes;
}

// Ethernet II + IPv4 to 'destination' + UDP, with fixed MAC addresses;
// 'hosts' destinations from it, one in each packet
OstProto::Stream ipStream(quint32 destination, int hosts)
{
    OstProto::Stream proto = varied(1, 1000, quint32(hosts));
    for (int id : {OstProto::Protocol::kMacFieldNumber,
                   OstProto::Protocol::kEth2FieldNumber,
                   OstProto::Protocol::kIp4FieldNumber,
                   OstProto::Protocol::kUdpFieldNumber}) {
        OstProto::Protocol *protocol = proto.add_protocol();
        protocol->mutable_protocol_id()->set_id(id);
        if (id == OstProto::Protocol::kMacFieldNumber) {
            OstProto::Mac *mac = protocol->MutableExtension(OstProto::mac);
            mac->set_dst_mac_mode(OstProto::Mac::e_mm_fixed);
            mac->set_dst_mac(2);
            mac->set_src_mac_mode(OstProto::Mac::e_mm_fixed);
            mac->set_src_mac(1);
        }
        if (id == OstProto::Protocol::kIp4FieldNumber) {
            OstProto::Ip4 *ip = protocol->MutableExtension(OstProto::ip4);
            ip->set_src_ip(0x0a000001);
            ip->set_dst_ip(destination);
            if (hosts > 1) {
                ip->set_dst_ip_mode(OstProto::Ip4::e_im_inc_host);
                ip->set_dst_ip_count(quint32(hosts));
                ip->set_dst_ip_mask(0xffff0000);
            }
        }
    }
    return proto;
}

// A stream with that core is not sent: prepare() fails naming 'reason', with
// a list already built too, and nothing is started
void expectRefused(const OstProto::StreamCore &core, const QString &reason)
{
    OstProto::Stream proto;
    *proto.mutable_core() = core;
    BenchPort port;
    auto *stream = new StreamBase(port.id());
    stream->protoDataCopyFrom(proto);
    stream->setId(7);
    port.addStream(stream);
    port.setDirty();
    PcapBackend backend(&port);

    for (int i = 0; i < 2; i++) {
        const BackendResult result = backend.prepare();
        QVERIFY(!result.ok);
        QVERIFY2(result.error.startsWith("stream 7: "),
                 qPrintable(result.error));
        QVERIFY2(result.error.contains(reason), qPrintable(result.error));
        QCOMPARE(backend.state(), JobState::Failed);
        QCOMPARE(port.appendedPackets(), quint64(0));
        QVERIFY(port.isDirty());
        QVERIFY(!backend.start().ok);
    }

    // What the build RPC does, without asking the backend
    port.updatePacketList();
    QVERIFY(!backend.prepare().ok);
    QVERIFY(!backend.start().ok);
    QCOMPARE(port.startCalls(), 0);

    // A disabled stream is not sent: it does not count
    stream->setEnabled(false);
    port.setDirty();
    QVERIFY(backend.prepare().ok);
}

#ifdef Q_OS_LINUX
constexpr qint64 kManyRepeats = 3'000'000'000;     // more than 2^31

// 64 bytes with the signature of a stream
QByteArray signedPacket(uchar guid)
{
    const quint32 magic = SignProtocol::magic();
    const uchar trailer[] = {0x00, 0x00, 0x00, guid, 0x61, 0x00, 0x22,
        uchar(magic >> 24), uchar(magic >> 16), uchar(magic >> 8),
        uchar(magic)};
    QByteArray packet(64, 0);
    memcpy(packet.data() + packet.size() - sizeof(trailer), trailer,
           sizeof(trailer));
    return packet;
}

// A BenchPort that transmits with the real TX thread, as PcapPort does, on a
// dead pcap handle: every send fails, and counts as an attempt. The port is
// never dirty: the test writes the list itself
class ThreadPort : public BenchPort
{
public:
    ThreadPort() : tx_("ost-no-such-device", &stats_)
    {
        tx_.setHandle(dead_.get());
    }

    // Two packets, 'gap' seconds apart
    void fill(long gap)
    {
        static const uchar packet[64] = {};
        tx_.clearPacketList();
        tx_.loopNextPacketSet(2, 1, 0, 0);
        tx_.appendToPacketList(0, 0, packet, sizeof(packet));
        tx_.appendToPacketList(gap, 0, packet, sizeof(packet));
        tx_.setPacketListLoopMode(false, 0, 0);
        tx_.setPacketListTtagMarkers({}, 0);
    }
    // A set at top speed, of one packet or whose frames are all too short to
    // send
    void fillRepeated(qint64 repeats, bool empty, bool loop)
    {
        static const uchar packet[64] = {};
        tx_.clearPacketList();
        tx_.loopNextPacketSet(empty ? 16 : 1, repeats, 0, 0);
        if (!empty)
            tx_.appendToPacketList(0, 0, packet, sizeof(packet));
        tx_.setPacketListLoopMode(loop, 0, 0);
        tx_.setPacketListTtagMarkers({}, 0);
    }
    quint64 attempts() const { return stats_.txAttempts; }

    void startTransmit() override { tx_.start(); }
    void stopTransmit() override { tx_.stop(); }
    bool isTransmitOn() override { return tx_.isRunning(); }
    bool requestStop() override { return tx_.requestStop(); }

private:
    // before tx_, which uses it until it is destroyed
    std::unique_ptr<pcap_t, decltype(&pcap_close)> dead_{
        pcap_open_dead(DLT_EN10MB, 65535), pcap_close};
    PcapTransmitter tx_;
};
#endif

} // namespace

class TestPcapBackend : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase() { OstProtocolManager = new ProtocolManager(); }

    void errorTexts()
    {
        using E = FrameValueAttrib;
        QVERIFY(packetListErrorText(0, 0).isEmpty());
        QCOMPARE(packetListErrorText(E::TooManyStepsError, 0),
                 "Error building packet buffers - the streams of the port "
                 "take too many steps to build (very different rates on many "
                 "streams, or frames of 4 bytes or less, which are not sent)");
        QCOMPARE(packetListErrorText(E::MemoryLimitError, 5 << 20),
                 "Error building packet buffers - more than 5 MiB needed, the "
                 "packet list memory limit (PacketList/MaxMemory in drone.ini)");
        QCOMPARE(packetListErrorText(E::OutOfMemoryError, 0),
                 "Error building packet buffers - out of buffer memory");
        QCOMPARE(packetListErrorText(E::UnresolvedSrcMacError
                                         | E::UnresolvedDstMacError, 0),
                 "Source mac resolve failed for one or more streams - Device "
                 "matching stream's source IP not found");
        QCOMPARE(packetListErrorText(E::UnresolvedDstMacError, 0),
                 "Destination mac resolve failed for one or more streams - "
                 "possible ARP/ND failure");
        QCOMPARE(packetListErrorText(E::RateLimitError, 0, "why"), "why");
        QCOMPARE(packetListErrorText(E::TargetError | E::UnresolvedDstMacError,
                                     0, "why"), "why");
    }

    void rateOverLimitRefused_data()
    {
        QTest::addColumn<Setup>("setup");
        QTest::addColumn<double>("mbits");
        QTest::addColumn<double>("pps");
        QTest::addColumn<QString>("problem");   // empty: the list is built

        const auto row = [](const char *name, Setup setup, double mbits,
                            double pps, const QString &problem) {
            QTest::newRow(name) << setup << mbits << pps << problem;
        };
        const auto stream = [](double rate, int frameLen = 64) -> Setup {
            return [=](BenchPort &port) {
                addRateStream(port, rate, frameLen);
            };
        };
        const auto burst = [](double rate, quint32 size, quint32 count) {
            return Setup([=](BenchPort &port) {
                addRateStream(port, rate, 64, size, count);
            });
        };
        const auto interleaved = [](const QList<double> &rates,
                                    bool exact = false) {
            return Setup([=](BenchPort &port) {
                setInterleaved(port);
                OstProto::Port config;
                config.set_exact_interleaved_rates(exact);
                port.modify(config);
                for (double rate : rates)
                    addRateStream(port, rate);
            });
        };
        const QString overPps("stream 1 would send %1 packets/s, over the %2 "
                              "of Safety/MaxPacketRate in drone.ini");
        const QString overBits("stream 1 would send %1 Mbit/s, over the %2 "
                               "Mbit/s of Safety/MaxRate in drone.ini");
        const QString topSpeed("stream %1 is at top speed, and Safety/%2 in "
                               "drone.ini sets a limit: give it a rate");
        const QString schedule("the schedule of the port would send %1 "
                               "packets/s, over the %2 of "
                               "Safety/MaxPacketRate in drone.ini");

        row("packets", stream(1000), 0, 500, overPps.arg("1000", "500"));
        row("bits", stream(10000, 1250), 100, 0,
            overBits.arg("101.6", "100"));
        row("bursts", burst(100, 10, 1), 0, 500, overPps.arg("1000", "500"));
        row("top speed, bits", stream(0), 100, 0,
            topSpeed.arg("1", "MaxRate"));
        row("top speed, packets", stream(0), 0, 100,
            topSpeed.arg("1", "MaxPacketRate"));
        row("at the limit", stream(1000), 0, 1000, QString());
        row("at the limit, 3 packets/s", stream(3), 0, 3, QString());
        row("at the limit, 81274 packets/s", [](BenchPort &port) {
            port.setMinPacketSetSize(256);
            addProto(port, varied(1, 81274, 25600));
        }, 0, 81274, QString());
        row("at the limit, bursts", burst(100, 10, 1), 0, 1000, QString());
        // Only the first length, the longest, is ever sent
        row("shrinking length, one packet", [](BenchPort &port) {
            OstProto::Stream proto = varied(1, 1000, 1);
            proto.mutable_core()->set_len_mode(OstProto::StreamCore::e_fl_dec);
            proto.mutable_core()->set_frame_len_min(64);
            proto.mutable_core()->set_frame_len_max(1518);
            addProto(port, proto);
        }, 10, 0, overBits.arg("12.304", "10"));
        row("IMIX under the limit", [](BenchPort &port) {
            OstProto::Stream proto = varied(1, 1000, 1200);
            proto.mutable_core()->set_len_mode(
                OstProto::StreamCore::e_fl_list);
            for (const auto &[length, weight] : {std::pair(64, 7),
                     std::pair(570, 4), std::pair(1518, 1)}) {
                auto *entry = proto.mutable_core()->add_length_list();
                entry->set_length(quint32(length));
                entry->set_weight(quint32(weight));
            }
            addProto(port, proto);
        }, 5, 0, QString());
        row("disabled stream", [](BenchPort &port) {
            addRateStream(port, 1000);
            addRateStream(port, 0);
            port.streamAtIndex(1)->setEnabled(false);
        }, 100, 2000, QString());
        // Gaps of 6, 1 and 0 us once cut: more goes out than is asked for
        row("bursts of 1 at 150000", burst(150000, 1, 1000), 0, 160000,
            overPps.arg("166666.6667", "160000"));
        row("bursts of 1 at 526000", burst(526000, 1, 1000), 0, 600000,
            overPps.arg("1000000", "600000"));
        row("bursts of 1 at 1488095", burst(1488095, 1, 1000), 0, 1500000,
            topSpeed.arg("1", "MaxPacketRate"));
        row("interleaved", interleaved({1000, 1000}), 0, 1500,
            schedule.arg("2000", "1500"));
        row("interleaved, at the limit", interleaved({1000, 1000}), 0, 2000,
            QString());
        row("interleaved, top speed", interleaved({1000, 0}), 0, 5000,
            topSpeed.arg("2", "MaxPacketRate"));
        // 1033 asked for; a turn of 100 ms takes 2 packets of 11/s each
        row("interleaved, schedule over what is asked",
            interleaved({1000, 11, 11, 11}), 0, 1045,
            schedule.arg("1060", "1045")
            + "; that is more than its streams ask for: turn on "
              "exact_interleaved_rates of the port");
        row("interleaved, exact rates", interleaved({1000, 11, 11, 11}, true),
            0, 1045, QString());
    }

    void rateOverLimitRefused()
    {
        QFETCH(Setup, setup);
        QFETCH(double, mbits);
        QFETCH(double, pps);
        QFETCH(QString, problem);

        BenchPort port;
        port.setSafetyPolicy(limits(mbits, pps));
        setup(port);

        const int error = port.updatePacketList();

        QCOMPARE(port.safetyProblem(), problem);
        if (problem.isEmpty()) {
            QCOMPARE(error, 0);
            QVERIFY(port.appendedPackets() > 0);
        } else {
            QCOMPARE(error, int(FrameValueAttrib::RateLimitError));
            QCOMPARE(port.appendedPackets(), quint64(0));
            QVERIFY(port.isDirty());
        }
    }

    // Lists whose mean rate is under the limit and that send too much at once
    void longBurstIsRefused_data()
    {
        QTest::addColumn<Setup>("setup");
        QTest::addColumn<double>("mbits");
        QTest::addColumn<double>("pps");
        QTest::addColumn<QString>("problem");   // empty: the list is built

        const auto row = [](const char *name, Setup setup, double mbits,
                            double pps, const QString &problem) {
            QTest::newRow(name) << setup << mbits << pps << problem;
        };
        const auto burst = [](quint32 size, int frameLen = 64) {
            return Setup([=](BenchPort &port) {
                // Every 1000 s: its mean rate is next to nothing
                addRateStream(port, 0.001, frameLen, size);
            });
        };
        // Bursts of 'size', 'rate' of them per second
        const auto interleaved = [](const QList<std::pair<quint32, double>>
                                        &streams) {
            return Setup([=](BenchPort &port) {
                setInterleaved(port);
                for (const auto &[size, rate] : streams)
                    addRateStream(port, rate, 64, size);
            });
        };
        const auto packets = [](int streams) {
            return Setup([=](BenchPort &port) {
                setInterleaved(port);
                for (int i = 0; i < streams; i++)
                    addRateStream(port, 0.1);
            });
        };
        // One burst of 320 frames of 1270 bytes on the line: 406400 bytes
        const auto big = [] {
            OstProto::Stream proto = varied(1, 1, 1, 320);
            proto.mutable_core()->set_frame_len(1250);
            return proto;
        };
        // Two bursts of 500 frames, the second one of the longer half of the
        // lengths: 166750 and 416750 bytes, every 1/1.7 s
        const auto heavyLast = [](bool startsOver) {
            OstProto::Stream proto = varied(1000, 1.7, 2, 500);
            if (startsOver)
                proto.mutable_control()->set_next(
                    OstProto::StreamControl::e_nw_goto_id);
            return proto;
        };
        const auto range = [] {
            OstProto::Stream proto = varied(1, 15, 16321);
            proto.mutable_core()->set_len_mode(OstProto::StreamCore::e_fl_dec);
            proto.mutable_core()->set_frame_len_min(64);
            proto.mutable_core()->set_frame_len_max(16384);
            return Setup([=](BenchPort &port) { addProto(port, proto); });
        };
        const auto protos = [](const QList<OstProto::Stream> &streams) {
            return Setup([=](BenchPort &port) {
                for (const OstProto::Stream &proto : streams)
                    addProto(port, proto);
            });
        };
        const QString packetsOver("would send too much together: %1 packets, "
                                  "over the %2 packets that "
                                  "Safety/MaxPacketRate in drone.ini lets out "
                                  "in a second");
        const QString bitsOver("would send too much together: %1 Mbit, over "
                               "the %2 Mbit that Safety/MaxRate in drone.ini "
                               "lets out in a second");
        const QString stream("stream %1 ");
        const QString schedule("the schedule of the port ");

        row("sequential, packets", burst(2000), 0, 1000,
            stream.arg(1) + packetsOver.arg("2000", "1000"));
        row("sequential, bits", burst(200, 1250), 1, 0,
            stream.arg(1) + bitsOver.arg("2.032", "1"));
        row("a burst of one second", burst(1000), 0, 1000, QString());
        row("2% over one second", burst(1020), 0, 1000,
            stream.arg(1) + packetsOver.arg("1020", "1000"));
        row("interleaved, two streams of bursts",
            interleaved({{600, 0.1}, {600, 0.1}}), 0, 1000,
            schedule + packetsOver.arg("1200", "1000"));
        row("interleaved, bursts far apart",
            interleaved({{600, 1}, {10, 0.5}}), 0, 1000, QString());
        // Bursts of 600 at 0 and 9.9 s of a turn of 10 s: the last one is
        // still going out when the next turn starts
        row("interleaved, the end of a turn and its start",
            interleaved({{1, 10}, {600, 1 / 9.85}}), 0, 1000,
            schedule + packetsOver.arg("1101", "1000"));
        row("two streams, one after the other",
            protos({heavyLast(false), big()}), 4, 0,
            stream.arg(2) + bitsOver.arg("4.2087306", "4"));
        row("the same streams, the other way round",
            protos({big(), heavyLast(false)}), 4, 0, QString());
        row("the list as it starts over",
            protos({big(), heavyLast(true)}), 4, 0,
            "the list, as it starts over, "
            + bitsOver.arg("4.2087306", "4"));
        row("packetsOfManyStreamsGoTogether", packets(300), 0, 100,
            schedule + packetsOver.arg("300", "100"));
        row("packetsOfManyStreamsGoTogether, within the limit", packets(300),
            0, 300, QString());
        row("longRangeOfLengthsIsRefused", range(), 1, 0,
            stream.arg(1) + bitsOver.arg("255.2892563", "1"));
        row("longRangeOfLengthsIsRefused, over its longest", range(), 2, 0,
            QString());
        row("no limits, sequential", burst(2000), 0, 0, QString());
        row("no limits, interleaved",
            interleaved({{600, 0.1}, {600, 0.1}}), 0, 0, QString());
        row("no limits, starting over",
            protos({big(), heavyLast(true)}), 0, 0, QString());
    }

    void longBurstIsRefused()
    {
        rateOverLimitRefused();
    }

    void modifierLeavingTheRangeRefused_data()
    {
        QTest::addColumn<bool>("interleaved");
        QTest::newRow("sequential") << false;
        QTest::newRow("interleaved") << true;
    }

    // 10.0.0.200 and the addresses after it: the 57th is out of the /24
    void modifierLeavingTheRangeRefused()
    {
        QFETCH(bool, interleaved);

        for (const bool inside : {true, false}) {
            BenchPort port;
            if (interleaved)
                setInterleaved(port);
            port.setSafetyPolicy(targets("10.0.0.0/24"));
            addProto(port, ipStream(0x0a0000c8, inside ? 56 : 57));

            const int error = port.updatePacketList();

            if (inside) {
                QCOMPARE(error, 0);
                QVERIFY(port.appendedPackets() >= 56);
            } else {
                QCOMPARE(error, int(FrameValueAttrib::TargetError));
                QCOMPARE(port.safetyProblem(),
                         "stream 1 sends to 10.0.1.0, which is not in "
                         "Safety/AllowedTargets of drone.ini");
                QCOMPARE(port.appendedPackets(), quint64(0));
                QVERIFY(port.isDirty());
            }
        }
    }

    // The bytes are read after the script made them
    void scriptFrameIsChecked()
    {
        OstProto::Stream proto = ipStream(0x0a000002, 1);
        // The script takes the place of the IPv4 and UDP headers
        proto.mutable_protocol()->DeleteSubrange(2, 2);
        OstProto::Eth2 *eth =
            proto.mutable_protocol(1)->MutableExtension(OstProto::eth2);
        eth->set_is_override_type(true);
        eth->set_type(0x0800);
        OstProto::Protocol *script = proto.add_protocol();
        script->mutable_protocol_id()->set_id(
            OstProto::Protocol::kUserScriptFieldNumber);
        script->MutableExtension(OstProto::userScript)->set_program(
            "protocol.protocolFrameSize = function() { return 20; }\n"
            "protocol.protocolFrameValue = function(i) { return "
            "[0x45,0,0,20,0,0,0,0,64,17,0,0,10,0,0,1,192,168,1,1]; }\n");

        for (const bool inside : {true, false}) {
            BenchPort port;
            port.setSafetyPolicy(
                targets(inside ? "192.168.0.0/16" : "10.0.0.0/8"));
            addProto(port, proto);

            const int error = port.updatePacketList();

            if (inside) {
                QCOMPARE(error, 0);
            } else {
                QCOMPARE(error, int(FrameValueAttrib::TargetError));
                QCOMPARE(port.safetyProblem(),
                         "stream 1 sends to 192.168.1.1, which is not in "
                         "Safety/AllowedTargets of drone.ini");
            }
        }
    }

    void notEthernetWithTargetsRefused()
    {
        BenchPort port;
        port.ethernet = false;
        addProto(port, ipStream(0x0a000002, 1));
        // With no list of targets, what the port sends is not read
        port.setSafetyPolicy(limits(100, 0));
        QCOMPARE(port.updatePacketList(), 0);

        port.setSafetyPolicy(targets("10.0.0.0/8"));
        port.setDirty();

        QCOMPARE(port.updatePacketList(), int(FrameValueAttrib::TargetError));
        QCOMPARE(port.safetyProblem(),
                 "the port is not Ethernet, so drone cannot read its "
                 "destinations, and Safety/AllowedTargets in drone.ini sets a "
                 "limit");
        QCOMPARE(port.appendedPackets(), quint64(0));
        QVERIFY(port.isDirty());
    }

    // The calls of today, with no policy and with one that refuses nothing
    void noPolicyChangesNothing()
    {
        BenchPort plain, limited;
        SafetyPolicy wide = limits(1000, 1e9);
        wide.targets = targets("0.0.0.0/0").targets;
        wide.allowNonIp = true;
        limited.setSafetyPolicy(wide);
        for (BenchPort *port : {&plain, &limited}) {
            port->keepSets = true;
            addProto(*port, varied(2, 1000, 4));
            addProto(*port, varied(1, 10, 2, 2));
            QCOMPARE(port->updatePacketList(), 0);
        }

        QCOMPARE(timesOf(plain),
                 (QStringList{"2 1000000: 0/60 1000000/61",
                              "2 100000000: 1000000/60 1000000/60"}));
        QCOMPARE(timesOf(limited), timesOf(plain));
        QCOMPARE(bytesOf(limited), bytesOf(plain));
    }

    void slowStreamKeepsItsGap_data()
    {
        QTest::addColumn<double>("rate");   // packets or bursts per second
        QTest::addColumn<bool>("bursts");
        // The last two: gaps that do not fit in 64 bits of ns
        for (const double rate : {0.4, 0.25, 0.2328, 0.1, 1e-10, 1e-300}) {
            QTest::addRow("%g packets/s", rate) << rate << false;
            QTest::addRow("%g bursts/s", rate) << rate << true;
        }
    }

    // Over 2.147 s between two packets, or bursts: more than 'long' takes in
    // ns. The gap is cut to the one of the interleaved schedule, 1e18 ns
    void slowStreamKeepsItsGap()
    {
        QFETCH(double, rate);
        QFETCH(bool, bursts);
        const double gap = qMin(1e9 / rate, 1e18);

        BenchPort port;
        port.keepSets = true;
        // A set of 2 packets, or of 2 bursts of 2
        addProto(port, bursts ? varied(4, rate, 4, 2) : varied(2, rate, 4));
        QCOMPARE(port.updatePacketList(), 0);

        QCOMPARE(port.sets.size(), qsizetype(1));
        const BenchPort::Set &set = port.sets.first();
        const BenchPort::Sent &first = set.packets.first();
        const BenchPort::Sent &last = set.packets.last();
        const qint64 delay = ns(set.delaySec, set.delayNsec);
        const qint64 between =
            ns(last.sec, last.nsec) - ns(first.sec, first.nsec);
        QVERIFY2(qAbs(double(delay) - gap) <= 1,
                 qPrintable(QString("delay %1").arg(delay)));
        QVERIFY2(qAbs(double(between) - gap) <= 1,
                 qPrintable(QString("between %1").arg(between)));
    }

    void burstsOfOneKeepTheirRate_data()
    {
        QTest::addColumn<int>("frames");    // different ones, sent in turn
        QTest::addColumn<int>("burstSize");
        for (const int frames : {1, 2, 3, 10})
            QTest::addRow("%d frames", frames) << frames << 1;
        QTest::newRow("bursts of 10") << 10 << 10;
    }

    void burstsOfOneKeepTheirRate()
    {
        QFETCH(int, frames);
        QFETCH(int, burstSize);

        BenchPort port;
        port.keepSets = true;
        // 1000 packets a second
        addProto(port, varied(frames, 1000.0 / burstSize,
                              quint32(4 * frames), quint32(burstSize)));
        QCOMPARE(port.updatePacketList(), 0);

        qint64 packets = 0, duration = 0;
        for (const BenchPort::Set &set : std::as_const(port.sets)) {
            packets += set.repeats * set.packets.size();
            duration += set.repeats
                * (ns(set.packets.last().sec, set.packets.last().nsec)
                   - ns(set.packets.first().sec, set.packets.first().nsec)
                   + ns(set.delaySec, set.delayNsec));
        }
        QCOMPARE(double(packets) * 1e9 / double(duration), 1000.0);
    }

    void prepareStartStopReachesCompleted()
    {
        QList<JobState> seen; // first: the hook runs while backend is destroyed
        BenchPort port;
        port.keepTransmitting(true);
        addStream(port);
        PcapBackend backend(&port);
        port.hook = [&]() { seen << backend.state(); };

        QCOMPARE(backend.state(), JobState::Draft);
        QVERIFY(backend.prepare().ok);
        QCOMPARE(backend.state(), JobState::Preparing);
        QVERIFY(backend.start().ok);
        QCOMPARE(backend.state(), JobState::Running);
        QVERIFY(backend.stop().ok);
        QCOMPARE(backend.state(), JobState::Completed);
        QCOMPARE(seen,
                 (QList<JobState>{JobState::Preparing, JobState::Stopping}));

        // A second job starts from the beginning
        QVERIFY(backend.prepare().ok);
        QCOMPARE(backend.state(), JobState::Preparing);
        QVERIFY(backend.start().ok);
        QCOMPARE(backend.state(), JobState::Running);
        QVERIFY(!backend.prepare().ok); // not while it runs
        QCOMPARE(backend.state(), JobState::Running);
        QCOMPARE(port.startCalls(), 2);
    }

    void stopIsIdempotentAndCountersFinal()
    {
        BenchPort port;
        port.keepTransmitting(true);
        addStream(port);
        PcapBackend backend(&port);

        QVERIFY(backend.stop().ok); // nothing to stop
        QCOMPARE(backend.state(), JobState::Draft);
        QCOMPARE(port.stopCalls(), 0);

        QVERIFY(backend.prepare().ok);
        QVERIFY(backend.start().ok);
        QVERIFY(backend.stop().ok);
        QVERIFY(backend.stop().ok);
        QCOMPARE(backend.state(), JobState::Completed);
        QCOMPARE(port.stopCalls(), 1);

        const BackendStats stats = backend.snapshot();
        QCOMPARE(stats.txAttempts, quint64(100));
        QCOMPARE(stats.txAttempts, stats.txPkts + stats.txFailures);
        QCOMPARE(stats.source, "software");
        QCOMPARE(stats.timestampSource, "software");
    }

    void sendFailuresAreCounted()
    {
        BenchPort port;
        port.failSendsFrom(50);
        addStream(port);
        PcapBackend backend(&port);

        QVERIFY(backend.prepare().ok);
        QVERIFY(backend.start().ok);

        BackendStats stats = backend.snapshot();
        QCOMPARE(stats.txAttempts, quint64(100));
        QCOMPARE(stats.txPkts, quint64(50));
        QCOMPARE(stats.txFailures, quint64(50));

        port.resetStats();
        stats = backend.snapshot();
        QCOMPARE(stats.txAttempts, quint64(0));
        QCOMPARE(stats.txFailures, quint64(0));
    }

    void memoryLimitFailsPrepare()
    {
        BenchPort port;
        port.setPacketListMemoryLimit(100);
        addStream(port);
        PcapBackend backend(&port);
        const QString cause = packetListErrorText(
            FrameValueAttrib::MemoryLimitError, 100);

        for (int i = 0; i < 2; i++) {
            const BackendResult result = backend.prepare();
            QVERIFY(!result.ok);
            QVERIFY(!result.error.isEmpty());
            QCOMPARE(result.error, cause);
            QCOMPARE(backend.state(), JobState::Failed);
            QVERIFY(port.isDirty());
            QVERIFY(!backend.start().ok);
            QCOMPARE(port.startCalls(), 0);
        }

        port.setPacketListMemoryLimit(1 << 20);
        QVERIFY(backend.prepare().ok);
        QVERIFY(backend.start().ok);
        QCOMPARE(port.startCalls(), 1);
    }

    void emptyBurstsDoNotStall_data()
    {
        QTest::addColumn<bool>("bursts");
        QTest::newRow("bursts of no packet") << true;
        QTest::newRow("frames of 4 bytes") << false;
    }

    // A stream that sends nothing takes no part in the schedule: its 10^6 per
    // second would be 10^15 steps to the only packet of the other one
    void emptyBurstsDoNotStall()
    {
        QFETCH(bool, bursts);
        BenchPort port;
        setInterleaved(port);
        if (bursts)
            addRateStream(port, 1e6, 64, 0);
        else
            addRateStream(port, 1e6, 4);
        addRateStream(port, 1e-9);
        PcapBackend backend(&port);

        const BackendResult result = backend.prepare();
        QVERIFY2(result.ok, qPrintable(result.error));
        QCOMPARE(port.appendedPackets(), quint64(1));
    }

    void hugeTurnStopsAtTheMemoryLimit()
    {
        BenchPort port;
        setInterleaved(port);
        port.setPacketListMemoryLimit(1 << 20);
        addRateStream(port, 1e6);
        addRateStream(port, 1e-3); // 10^9 packets of the other in a turn
        PcapBackend backend(&port);

        QElapsedTimer timer;
        timer.start();
        const BackendResult result = backend.prepare();
        QVERIFY(!result.ok);
        QCOMPARE(result.error, packetListErrorText(
                     FrameValueAttrib::MemoryLimitError, 1 << 20));
        QCOMPARE(port.appendedPackets(), quint64(0));
        QVERIFY(port.isDirty());
        QVERIFY2(timer.elapsed() < 2000,
                 qPrintable(QString::number(timer.elapsed())));
    }

    // Frames with no data are not sent, so the memory limit does not stop them
    void emptyFixedFramesEndAtOnce()
    {
        BenchPort port;
        addRateStream(port, 0, 4, 4294967295u, 4294967295u);
        PcapBackend backend(&port);

        QElapsedTimer timer;
        timer.start();
        const BackendResult result = backend.prepare();
        QVERIFY2(result.ok, qPrintable(result.error));
        QCOMPARE(port.appendedPackets(), quint64(0));
        QVERIFY2(timer.elapsed() < 1000,
                 qPrintable(QString::number(timer.elapsed())));
    }

    void tooManyStepsRefusedAtOnce_data()
    {
        QTest::addColumn<int>("streams");
        QTest::addColumn<double>("slow");
        QTest::newRow("20000 streams") << 20000 << 0.1;
        QTest::newRow("10^15 steps") << 2 << 1e-9;
    }

    void tooManyStepsRefusedAtOnce()
    {
        QFETCH(int, streams);
        QFETCH(double, slow);
        BenchPort port;
        setInterleaved(port);
        addRateStream(port, 1e6);
        for (int i = 2; i < streams; i++)
            addRateStream(port, 1);
        addRateStream(port, slow);
        PcapBackend backend(&port);

        QElapsedTimer timer;
        timer.start();
        const BackendResult result = backend.prepare();
        QVERIFY(!result.ok);
        QCOMPARE(result.error, packetListErrorText(
                     FrameValueAttrib::TooManyStepsError, 0));
        QCOMPARE(port.appendedPackets(), quint64(0));
        QVERIFY(port.isDirty());
        QVERIFY2(timer.elapsed() < 5000,
                 qPrintable(QString::number(timer.elapsed())));
    }

    void emptyVariableFramesStop_data()
    {
        QTest::addColumn<bool>("interleaved");
        QTest::newRow("sequential") << false;
        QTest::newRow("interleaved") << true;
    }

    void emptyVariableFramesStop()
    {
        QFETCH(bool, interleaved);
        BenchPort port;
        if (interleaved)
            setInterleaved(port);
        addEmptyVariableStream(port);
        PcapBackend backend(&port);
        const QString cause = packetListErrorText(
            FrameValueAttrib::TooManyStepsError, 0);

        for (int i = 0; i < 2; i++) {
            const BackendResult result = backend.prepare();
            QVERIFY(!result.ok);
            QCOMPARE(result.error, cause);
            QCOMPARE(backend.state(), JobState::Failed);
            QCOMPARE(port.appendedPackets(), quint64(0));
            QVERIFY(port.isDirty());
            QVERIFY(!backend.start().ok);
        }
        QCOMPARE(port.startCalls(), 0);
    }

    void prepareRefusesABadLengthList()
    {
        OstProto::StreamCore core;
        core.set_is_enabled(true);
        core.set_len_mode(OstProto::StreamCore::e_fl_list);
        core.add_length_list()->set_length(64);
        core.mutable_length_list(0)->set_weight(0);
        expectRefused(core, "weight");
    }

    void prepareRefusesAnUnknownAlgorithm()
    {
        OstProto::StreamCore core;
        core.set_is_enabled(true);
        core.set_random_seed(1);
        core.set_random_algorithm(2);
        expectRefused(core, "algorithm");
    }

    void unresolvedMacIsAWarning()
    {
        BenchPort port;
        addUnresolvedStream(port);
        PcapBackend backend(&port);

        const BackendResult result = backend.prepare();
        QVERIFY(result.ok);
        QCOMPARE(result.warning, packetListErrorText(
                     FrameValueAttrib::UnresolvedDstMacError, 0));
        QVERIFY(!result.warning.isEmpty());
        QVERIFY(backend.start().ok);
        QCOMPARE(port.startCalls(), 1);
    }

    void startNeedsPrepare()
    {
        BenchPort port;
        addStream(port);
        PcapBackend backend(&port);

        QVERIFY(!backend.start().ok);
        QVERIFY(backend.prepare().ok);
        port.setDirty();
        QVERIFY(!backend.start().ok);
        QCOMPARE(port.startCalls(), 0);
    }

    void finishedPortIsReportedAsCompleted()
    {
        BenchPort port;
        port.keepTransmitting(true);
        addStream(port);
        PcapBackend backend(&port);
        const PcapBackend &reader = backend;

        QVERIFY(backend.prepare().ok);
        QVERIFY(backend.start().ok);
        QCOMPARE(reader.state(), JobState::Running);
        port.finishTransmit();
        QCOMPARE(reader.state(), JobState::Completed);
        QVERIFY(backend.stop().ok); // only records it
        QCOMPARE(port.stopCalls(), 0);
        QCOMPARE(reader.state(), JobState::Completed);
    }

    void stateFromTwoReaders()
    {
        BenchPort port;
        port.keepTransmitting(true);
        addStream(port);
        PcapBackend backend(&port);
        QVERIFY(backend.prepare().ok);
        QVERIFY(backend.start().ok);

        QReadWriteLock lock;
        std::atomic<int> reading{0};
        std::atomic<bool> wrong{false};
        const PcapBackend &reader = backend;
        const auto read = [&]() {
            bool completed = false;
            for (int i = 0; i < 1000000 && !completed; i++) {
                QReadLocker locker(&lock);
                completed = reader.state() == JobState::Completed;
                if ((!completed && reader.state() != JobState::Running
                            && reader.state() != JobState::Completed)
                        || reader.snapshot().txAttempts != 100)
                    wrong = true;
                if (i == 0)
                    reading++;
                if (!completed)
                    QThread::yieldCurrentThread();
            }
            if (!completed)
                wrong = true;
        };
        std::unique_ptr<QThread> first(QThread::create(read));
        std::unique_ptr<QThread> second(QThread::create(read));
        first->start();
        second->start();
        while (reading < 2)
            QThread::yieldCurrentThread();
        port.finishTransmit();
        first->wait();
        second->wait();
        QVERIFY(!wrong);
    }

    void destroyWhileRunningStops()
    {
        BenchPort port;
        port.keepTransmitting(true);
        addStream(port);
        {
            PcapBackend backend(&port);
            QVERIFY(backend.prepare().ok);
            QVERIFY(backend.start().ok);
        }
        QCOMPARE(port.stopCalls(), 1);
        QVERIFY(!port.isTransmitOn());
        QCOMPARE(port.streamCount(), 1);
    }

    void capabilitiesFromPort()
    {
        BenchPort port;
        PcapBackend backend(&port);
        const EngineCapabilities caps = backend.capabilities();

        QCOMPARE(caps.engineId, "pcap");
        QCOMPARE(caps.engineVersion, QString(version));
        QCOMPARE(caps.minFrameBytes, 5);
        QCOMPARE(caps.maxFrameBytes, 16388);
        QCOMPARE(caps.lengthModes, pcapCapabilities().lengthModes);
        QCOMPARE(caps.fieldModifiers, pcapCapabilities().fieldModifiers);
        QCOMPARE(caps.features, pcapCapabilities().features);
        QVERIFY(caps.lengthModes.contains("list"));
    }

    void validateReportsFrameAboveMax()
    {
        BenchPort port;
        addStream(port, 1, 16389);
        PcapBackend backend(&port);

        const QList<ValidationIssue> issues = backend.validate();
        QCOMPARE(issues.size(), 1);
        QCOMPARE(issues.at(0).code, "out_of_range");
        QVERIFY(backend.prepare().ok);
    }

    void samplerCopiesCounters()
    {
        StatsTuple counters;
        counters.pkts = 1;
        counters.bytes = 2;
        counters.attempts = 3;
        counters.failures = 4;
        AbstractPort::PortStats port{};
        PcapTxStats sampler;
        sampler.setTxThreadStats(&counters);
        sampler.setPortStats(&port);

        sampler.sample();
        QCOMPARE(port.txAttempts, quint64(3));
        QCOMPARE(port.txFailures, quint64(4));
        QCOMPARE(port.txPkts, quint64(0)); // tx_pkts has another source

        sampler.useExternalStats(&port);
        sampler.sample();
        QCOMPARE(port.txPkts, quint64(1));
        QCOMPARE(port.txBytes, quint64(2));
        QCOMPARE(port.txAttempts, quint64(3));
        QCOMPARE(port.txFailures, quint64(4));
    }

#ifdef Q_OS_LINUX
    void realThreadCountsFailures()
    {
        pcap_t *dead = pcap_open_dead(DLT_EN10MB, 65535);
        QVERIFY(dead);
        AbstractPort::PortStats stats{};
        {
            PcapTransmitter tx("ost-no-such-device", &stats);
            tx.setHandle(dead);
            tx.useExternalStats(&stats);
            fillList(tx, false);
            tx.start();
            QTRY_VERIFY(!tx.isRunning());
            QCOMPARE(stats.txAttempts, quint64(100));
            QCOMPARE(stats.txFailures, quint64(100));
            QCOMPARE(stats.txPkts, quint64(0));
        }
        pcap_close(dead);
    }

    void realThreadIsStoppedWhenDestroyed()
    {
        pcap_t *dead = pcap_open_dead(DLT_EN10MB, 65535);
        QVERIFY(dead);
        AbstractPort::PortStats stats{};
        {
            PcapTransmitter tx("ost-no-such-device", &stats);
            tx.setHandle(dead);
            fillList(tx, true);
            tx.start();
            QVERIFY(tx.isRunning());
        }
        QVERIFY(stats.txAttempts > 0); // the last sample of the TX thread
        pcap_close(dead);
    }

    // After the last packet the thread waits its gap and no longer looks at the
    // stop: the next transmit must not find it set, or it ends at one packet
    void realThreadStoppedInItsLastGapStartsAgain()
    {
        pcap_t *dead = pcap_open_dead(DLT_EN10MB, 65535);
        QVERIFY(dead);
        AbstractPort::PortStats stats{};
        {
            PcapTransmitter tx("ost-no-such-device", &stats);
            tx.setHandle(dead);
            const uchar packet[64] = {};
            tx.loopNextPacketSet(2, 1, 0, 300000000); // 2 packets, then 300 ms
            tx.appendToPacketList(0, 0, packet, sizeof(packet));
            tx.appendToPacketList(0, 0, packet, sizeof(packet));
            tx.setPacketListLoopMode(false, 0, 0);
            tx.setPacketListTtagMarkers({}, 0);
            tx.start();
            QTest::qWait(100);
            tx.stop();
            QCOMPARE(stats.txAttempts, quint64(2));

            tx.start();
            QTRY_VERIFY(!tx.isRunning());
            QCOMPARE(stats.txAttempts, quint64(4));
        }
        pcap_close(dead);
    }

    // A list with sequence numbers: the failed sends are counted, no number
    // is used up and the list is left as it was built
    void realThreadWithSequenceKeepsItsList()
    {
        pcap_t *dead = pcap_open_dead(DLT_EN10MB, 65535);
        QVERIFY(dead);
        StatsTuple stats{};
        {
            PcapTxThread tx("ost-no-such-device");
            tx.setHandle(dead);
            tx.setStats(&stats, nullptr);
            // 64 bytes: payload and the trailer of a stream with sequence
            // numbers (common/sign.h)
            uchar packet[64] = {};
            const uchar trailer[] = {0x00, 0, 0, 0, 0, 0x86, 0x00, 0x24,
                0x00, 0x00, 0x07, 0x61, 0x00, 0x22, 0x1d, 0x10, 0xc0, 0xda};
            memcpy(packet + sizeof(packet) - sizeof(trailer), trailer,
                   sizeof(trailer));
            tx.loopNextPacketSet(100, 1, 0, 0);
            for (int i = 0; i < 100; i++)
                QVERIFY(tx.appendToPacketList(0, i * 1000, packet,
                                              sizeof(packet)));
            tx.setPacketListLoopMode(false, 0, 0);
            tx.setPacketListTtagMarkers({}, 0);
            QVERIFY(!tx.sequence_.isEmpty());

            const pcap_send_queue *queue =
                tx.packetSequenceList_.at(0)->sendQueue_;
            const QByteArray built(queue->buffer, int(queue->len));
            tx.start();
            QTRY_VERIFY(!tx.isRunning());
            tx.wait();

            QCOMPARE(quint64(stats.attempts), quint64(100));
            QCOMPARE(quint64(stats.failures), quint64(100));
            QCOMPARE(quint64(stats.pkts), quint64(0));
            QCOMPARE(QByteArray(queue->buffer, int(queue->len)), built);

            // The copy in the list, sent once more: it is numbered, and no
            // failed send has used up a number
            uchar *first = reinterpret_cast<uchar*>(queue->buffer)
                + sizeof(pcap_pkthdr);
            quint32 seq = 99;
            quint8 job = 0;
            uint guid = 0;
            sendTxPacket([&](const uchar *p, int l) {
                SignProtocol::packetSequence(p, l, &guid, &seq, &job);
                return 0;
            }, first, int(sizeof(packet)), false, 0, &tx.sequence_);
            QCOMPARE(guid, 7u);
            QCOMPARE(seq, quint32(0));
        }
        pcap_close(dead);
    }

    // A set over one buffer of the queue is built as several sequences: its
    // wait goes after the last one, and each of the others keeps its own gap
    void bigSetKeepsItsDelay_data()
    {
        QTest::addColumn<int>("packets");       // of 1496 bytes
        QTest::addColumn<int>("usecBetween");
        QTest::addColumn<int>("sequences");
        QTest::addColumn<int>("missing");       // of the announced ones
        QTest::newRow("a burst, all at once") << 1000 << 0 << 2 << 0;
        QTest::newRow("spread in time") << 2000 << 100 << 3 << 0;
        // As with empty frames: the set is never closed
        QTest::newRow("never closed") << 1000 << 0 << 2 << 1;
    }

    void bigSetKeepsItsDelay()
    {
        QFETCH(int, packets);
        QFETCH(int, usecBetween);
        QFETCH(int, sequences);
        QFETCH(int, missing);

        PcapTxThread tx("ost-no-such-device");  // the list is only built
        const uchar packet[1496] = {};  // aligned, as in fillList()
        tx.loopNextPacketSet(packets + missing, 1, 1, 0);       // then 1 s
        for (int i = 0; i < packets; i++)
            QVERIFY(tx.appendToPacketList(0, i * usecBetween * 1000, packet,
                                          sizeof(packet)));

        const QList<PacketSequence*> &list = tx.packetSequenceList_;
        QCOMPARE(list.size(), qsizetype(sequences));
        QCOMPARE(list.first()->repeatSize_, sequences);
        for (int i = 0; i + 1 < sequences; i++)
            QCOMPARE(list.at(i)->usecDelay_, qint64(usecBetween));
        QCOMPARE(list.last()->usecDelay_, qint64(1000000));
    }

    // A stop does not wait for the gap the TX thread is in, and nothing else
    // is sent after it
    void stopEndsALongGap_data()
    {
        QTest::addColumn<QString>("gap");   // where the 30 s are
        QTest::addColumn<int>("sent");      // packets before them
        QTest::newRow("between two packets") << "packets" << 1;
        QTest::newRow("after a set") << "set" << 1;
        QTest::newRow("before the list starts again") << "loop" << 2;
    }

    void stopEndsALongGap()
    {
        QFETCH(QString, gap);
        QFETCH(int, sent);
        pcap_t *dead = pcap_open_dead(DLT_EN10MB, 65535);
        QVERIFY(dead);
        StatsTuple stats{};
        {
            PcapTxThread tx("ost-no-such-device");
            tx.setHandle(dead);
            tx.setStats(&stats, nullptr);
            const uchar packet[64] = {};
            const auto append = [&](long sec) {
                return tx.appendToPacketList(sec, 0, packet, sizeof(packet));
            };
            if (gap == "packets") {
                tx.loopNextPacketSet(2, 1, 0, 0);
                QVERIFY(append(0));
                QVERIFY(append(30));
            } else {
                tx.loopNextPacketSet(1, 1, gap == "set" ? 30 : 0, 0);
                QVERIFY(append(0));
                tx.loopNextPacketSet(1, 1, 0, 0);
                QVERIFY(append(0));
            }
            tx.setPacketListLoopMode(gap == "loop", 30, 0);
            tx.setPacketListTtagMarkers({}, 0);
            tx.start();
            QTest::qWait(300);
            QCOMPARE(quint64(stats.attempts), quint64(sent));

            QElapsedTimer clock;
            clock.start();
            tx.stop();
            QVERIFY2(clock.elapsed() < 2000,
                     qPrintable(QString("stop() took %1 ms")
                                    .arg(clock.elapsed())));
            tx.wait();
            QCOMPARE(quint64(stats.attempts), quint64(sent));
            QVERIFY(tx.lastTxDuration() < 2);
        }
        pcap_close(dead);
    }

    // With no lock and no wait: the TX thread leaves the gap it is in, and
    // stop() finds it ended or still ending
    void requestStopEndsTheTransmit_data()
    {
        QTest::addColumn<bool>("ended");    // before stop() is called
        QTest::newRow("stop() after it ended") << true;
        QTest::newRow("stop() at once") << false;
    }

    void requestStopEndsTheTransmit()
    {
        QFETCH(bool, ended);
        ThreadPort port;
        PcapBackend backend(&port);
        port.fill(30);
        QVERIFY(backend.prepare().ok);
        QVERIFY(backend.start().ok);
        QTest::qWait(300);      // in the gap
        QVERIFY(backend.requestStop());
        if (ended) {
            QTRY_VERIFY_WITH_TIMEOUT(!port.isTransmitOn(), 2000);
            QCOMPARE(backend.state(), JobState::Completed);
        }
        QVERIFY(backend.stop().ok);
        QCOMPARE(backend.state(), JobState::Completed);
        QVERIFY(!port.isTransmitOn());
        QCOMPARE(port.attempts(), quint64(1));

        // the next start sends all of it
        port.fill(0);
        QVERIFY(backend.prepare().ok);
        QVERIFY(backend.start().ok);
        QTRY_VERIFY(!port.isTransmitOn());
        QCOMPARE(port.attempts(), quint64(3));
    }

    // With no packet and no gap there is nothing to wait for, and the stop was
    // never looked at
    void emptyLoopStops_data()
    {
        QTest::addColumn<qint64>("repeats");
        QTest::newRow("many passes") << qint64(1);
        QTest::newRow("one long pass") << qint64(INT_MAX);
        QTest::newRow("over 2^31 repeats") << kManyRepeats;
    }

    void emptyLoopStops()
    {
        QFETCH(qint64, repeats);
        ThreadPort port;
        PcapBackend backend(&port);
        port.fillRepeated(repeats, true, true);
        QVERIFY(backend.prepare().ok);
        QVERIFY(backend.start().ok);
        QVERIFY(backend.requestStop());
        QTRY_VERIFY_WITH_TIMEOUT(!port.isTransmitOn(), 2000);
        QVERIFY(backend.stop().ok);
        QCOMPARE(port.attempts(), quint64(0));
    }

    // The GUI takes up to 4 294 967 295 bursts
    void manyRepeatsAreSent_data()
    {
        QTest::addColumn<bool>("loop");
        QTest::newRow("once") << false;
        QTest::newRow("for ever") << true;
    }

    void manyRepeatsAreSent()
    {
        QFETCH(bool, loop);
        ThreadPort port;
        PcapBackend backend(&port);
        port.fillRepeated(kManyRepeats, false, loop);
        QVERIFY(backend.prepare().ok);
        QVERIFY(backend.start().ok);
        QTest::qWait(100);
        QVERIFY(port.isTransmitOn());
        QVERIFY(backend.requestStop());
        QTRY_VERIFY_WITH_TIMEOUT(!port.isTransmitOn(), 2000);
        QVERIFY(backend.stop().ok);
        QVERIFY(port.attempts() > 0);
    }

    // Worked out as the transmit stops, which waits for it: not one repeat at a
    // time
    void streamStatsOfManyRepeats_data()
    {
        QTest::addColumn<qint64>("repeats");    // of the first set
        QTest::addColumn<quint64>("sent");
        QTest::addColumn<quint64>("first");     // of the stream of that set
        QTest::addColumn<quint64>("second");

        // A pass: 'repeats' packets of the first stream, and twice one of the
        // second and one of the first
        QTest::newRow("nothing") << qint64(5) << quint64(0) << quint64(0)
                                 << quint64(0);
        QTest::newRow("part of the first set")
            << qint64(5) << quint64(3) << quint64(3) << quint64(0);
        QTest::newRow("part of the second set")
            << qint64(5) << quint64(8) << quint64(6) << quint64(2);
        QTest::newRow("whole passes")
            << qint64(5) << quint64(18) << quint64(14) << quint64(4);
        QTest::newRow("passes and a part")
            << qint64(5) << quint64(21) << quint64(17) << quint64(4);
        QTest::newRow("two thousand million")
            << qint64(2'000'000'000) << quint64(1'999'999'999)
            << quint64(1'999'999'999) << quint64(0);
        QTest::newRow("over 2^31") << kManyRepeats << quint64(2'500'000'000)
                                   << quint64(2'500'000'000) << quint64(0);
        QTest::newRow("over 2^31, passes and a part")
            << kManyRepeats << quint64(6'000'000'011)
            << quint64(6'000'000'007) << quint64(4);
    }

    void streamStatsOfManyRepeats()
    {
        QFETCH(qint64, repeats);
        QFETCH(quint64, sent);
        QFETCH(quint64, first);
        QFETCH(quint64, second);

        PcapTxThread tx("ost-no-such-device");  // the list is only built
        QVERIFY(tx.setStreamStatsTracking(true));
        const QByteArray one = signedPacket(1), two = signedPacket(2);
        const auto append = [&tx](const QByteArray &packet) {
            return tx.appendToPacketList(
                0, 0, reinterpret_cast<const uchar*>(packet.constData()),
                int(packet.size()));
        };
        tx.loopNextPacketSet(1, repeats, 0, 0);
        QVERIFY(append(one));
        tx.loopNextPacketSet(2, 2, 0, 0);
        QVERIFY(append(two));
        QVERIFY(append(one));

        tx.txPktsAttempted_ = sent;
        QElapsedTimer timer;
        timer.start();
        tx.updateTxStreamStats();
        const qint64 elapsed = timer.elapsed();

        const StreamStats stats = tx.streamStats();
        QCOMPARE(stats.value(1).tx_pkts, first);
        QCOMPARE(stats.value(2).tx_pkts, second);
        QCOMPARE(stats.value(1).tx_bytes, first * 64);
        QCOMPARE(stats.value(2).tx_bytes, second * 64);
        QVERIFY2(elapsed < 1000, qPrintable(QString::number(elapsed)));
    }

    // A set of more than 1 MiB is in several sequences, repeated together
    void streamStatsOfABigSet()
    {
        PcapTxThread tx("ost-no-such-device");  // the list is only built
        QVERIFY(tx.setStreamStatsTracking(true));
        const QByteArray packet = QByteArray(1432, 0) + signedPacket(1);
        tx.loopNextPacketSet(1000, 3, 0, 0);
        for (int i = 0; i < 1000; i++)
            QVERIFY(tx.appendToPacketList(
                0, 0, reinterpret_cast<const uchar*>(packet.constData()),
                int(packet.size())));
        QCOMPARE(tx.packetSequenceList_.size(), qsizetype(2));

        quint64 expected = 0;
        for (quint64 sent : {2900, 3000, 7001}) {   // in, at the end, passes
            tx.txPktsAttempted_ = sent;
            tx.updateTxStreamStats();
            expected += sent;
            QCOMPARE(tx.streamStats_.value(1).tx_pkts, expected);
        }
    }

    void requestStopWithoutATransmitSaysSo()
    {
        ThreadPort port;
        PcapBackend backend(&port);
        port.fill(0);
        QVERIFY(!backend.requestStop());    // never started

        for (quint64 run = 1; run <= 2; run++) {
            QVERIFY(backend.prepare().ok);
            QVERIFY(backend.start().ok);
            QTRY_VERIFY(!port.isTransmitOn());
            QCOMPARE(port.attempts(), 2 * run);
            QVERIFY(!backend.requestStop());    // ended by itself
            QVERIFY(backend.stop().ok);
        }
    }

    void udelayWaits()
    {
        for (const unsigned long usec : {1UL, 2000UL}) {
            const auto start = std::chrono::steady_clock::now();
            PcapTxThread::udelay(usec);
            QVERIFY(std::chrono::steady_clock::now() - start
                    >= std::chrono::microseconds(usec));
        }
    }

    void windowsOfTheLastRun()
    {
        pcap_t *dead = pcap_open_dead(DLT_EN10MB, 65535);
        QVERIFY(dead);
        AbstractPort::PortStats stats{};
        {
            PcapTransmitter tx("ost-no-such-device", &stats);
            tx.setHandle(dead);
            fillList(tx, true);
            tx.start();
            QTest::qWait(1200);
            tx.stop();
            const TxWindowStats windows = tx.txWindows();
            QVERIFY(windows.count >= 1);
            // Every send fails on this handle
            QCOMPARE(windows.minPps, 0.0);
            QCOMPARE(windows.maxPps, 0.0);

            tx.clearPacketList();
            fillList(tx, false);
            tx.start();
            QTRY_VERIFY(!tx.isRunning());
            QCOMPARE(tx.txWindows().count, quint32(0));
        }
        pcap_close(dead);
    }

private:
    // 100 packets; in a loop, with 1 ms between the passes
    static void fillList(PcapTransmitter &tx, bool loop)
    {
        // 64 bytes keep the records of the queue aligned: with others, UBSan
        // reports the misaligned headers that the queue of libpcap has
        const uchar packet[64] = {};
        tx.loopNextPacketSet(100, 1, 0, 0);
        for (int i = 0; i < 100; i++)
            tx.appendToPacketList(0, i * 1000, packet, sizeof(packet));
        tx.setPacketListLoopMode(loop, 0, 1000000);
        tx.setPacketListTtagMarkers({}, 0);
    }
#endif
};

QTEST_GUILESS_MAIN(TestPcapBackend)

#include "tst_pcapbackend.moc"
