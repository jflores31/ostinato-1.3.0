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

// Baseline of the TX path before it is changed (OST-400): the helpers of the TX
// loop (server/txpacket.h, server/packetlistcount.h) and the build of the
// packet list of a port (AbstractPort::updatePacketList()) measured with
// QBENCHMARK, with no pcap. It also checks rpcSyncCall() (rpc/rpcsynccall.h),
// against an RpcServer on 127.0.0.1 inside the test. Every row also checks its result, outside the
// measured loop, so with "-iterations 1" (what CTest runs) the test is a
// plain check; "tst_txbench -median 7" gives the numbers of
// docs/next/TX_BASELINE_REPORT.md.
#include "benchport.h"

#include "packetlistcount.h"
#include "pbrpcchannel.h"
#include "rpcserver.h"
#include "rpcservertest.h"
#include "rpcsynccall.h"
#include "txpacket.h"

#include "../common/abstractprotocol.h"
#include "../common/ip4.pb.h"
#include "../common/mac.pb.h"
#include "../common/payload.pb.h"
#include "../common/protocolmanager.h"
#include "../common/streambase.h"
#include "../common/udp.pb.h"

#include <QtTest>

#ifdef Q_OS_LINUX
#include "timestamp.h"
#endif

#include <memory>

extern ProtocolManager *OstProtocolManager;

namespace {

// Same layout as the 16 byte header of a send queue record (struct pcap_pkthdr
// on Windows), as in tst_txpacket: only caplen matters
struct TestHdr
{
    quint32 tsSec;
    quint32 tsUsec;
    quint32 caplen;
    quint32 len;
};
static_assert(sizeof(TestHdr) == 16, "TestHdr must be 16 bytes");

// drone logs through qDebug() only with -d; the tests run without that, as
// the measure has to
QtMessageHandler previousHandler = nullptr;

void dropDebugMessages(QtMsgType type, const QMessageLogContext &context,
                       const QString &msg)
{
    if (type != QtDebugMsg && previousHandler)
        previousHandler(type, context, msg);
}

// What the channel needs before any other call: checkVersion, which also
// negotiates the v2 frame
bool checkVersion(OstProto::OstService::Stub *stub, QString *error)
{
    OstProto::VersionInfo info;
    info.set_client_name("tst_txbench");
    info.set_version("1.3.0");
    info.set_rpc_features(kRpcFeatureCallId);
    OstProto::VersionCompatibility compat;
    return rpcSyncCall(stub, &OstProto::OstService::Stub::checkVersion, info,
                       &compat, 5000, error)
        && compat.result() == OstProto::VersionCompatibility::kCompatible;
}

} // namespace

class TestTxBench : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();

    void sendTxPacket_data();
    void sendTxPacket();
    void sendQueueResult_data();
    void sendQueueResult();
    void interleavedSchedule_data();
    void interleavedSchedule();
    void txWindowsMark();
    void linuxGetTimeStamp();
    void updatePacketList_data();
    void updatePacketList();

    void rpcSyncCallReply();
    void rpcSyncCallLateReply();
    void rpcSyncCallNotConnected();
};

void TestTxBench::initTestCase()
{
    OstProtocolManager = new ProtocolManager();
    previousHandler = qInstallMessageHandler(dropDebugMessages);
}

void TestTxBench::cleanupTestCase()
{
    qInstallMessageHandler(previousHandler);
}

void TestTxBench::sendTxPacket_data()
{
    QTest::addColumn<int>("len");
    QTest::addColumn<bool>("ttag");
    QTest::addColumn<bool>("numbered");

    QTest::newRow("64 bytes") << 64 << false << false;
    QTest::newRow("64 bytes, T-Tag") << 64 << true << false;
    QTest::newRow("1518 bytes") << 1518 << false << false;
    QTest::newRow("1518 bytes, T-Tag") << 1518 << true << false;
    QTest::newRow("64 bytes, sequence") << 64 << false << true;
    QTest::newRow("1518 bytes, sequence") << 1518 << false << true;
}

void TestTxBench::sendTxPacket()
{
    QFETCH(int, len);
    QFETCH(bool, ttag);
    QFETCH(bool, numbered);

    // No byte is zero, the last one is never touched by the T-Tag
    QByteArray pkt(len, 0);
    for (int i = 0; i < len; i++)
        pkt[i] = char(i % 251 + 1);
    uchar *data = reinterpret_cast<uchar*>(pkt.data());
    SequenceCounters counters;
    if (numbered) {
        // IPv4 (not a fragment) and UDP, so that the checksum is corrected,
        // and the trailer of a stream with sequence numbers
        const quint32 magic = SignProtocol::magic();
        const uchar trailer[] = {0x00, 0, 0, 0, 0, 0x86, 0x00, 0x24,
            0x00, 0x00, 0x01, 0x61, 0x00, 0x22, uchar(magic >> 24),
            uchar(magic >> 16), uchar(magic >> 8), uchar(magic)};
        memcpy(data + len - sizeof(trailer), trailer, sizeof(trailer));
        data[12] = 0x08;
        data[13] = 0x00;
        data[14] = 0x45;
        data[20] = data[21] = 0;
        data[23] = 17;
        counters.add(data, len);
        QVERIFY(!counters.isEmpty());
    }
    SequenceCounters *sequence = numbered ? &counters : nullptr;
    const QByteArray original = pkt;

    // One call, one send; the packet is the same afterwards
    int sends = 0;
    QByteArray seen;
    const bool ok = ::sendTxPacket([&](const uchar *p, int l) {
        sends++;
        seen = QByteArray(reinterpret_cast<const char*>(p), l);
        return 0;
    }, data, len, ttag, 0x5c, sequence);
    QVERIFY(ok);
    QCOMPARE(sends, 1);
    QCOMPARE(pkt, original);
    QCOMPARE(seen != original, ttag || numbered);

    quint64 sink = 0;
    bool lastOk = false;
    QBENCHMARK {
        lastOk = ::sendTxPacket([&](const uchar *p, int l) {
            sink += p[l - 1];
            return 0;
        }, data, len, ttag, 0x5c, sequence);
    }
    QVERIFY(lastOk);
    QVERIFY(sink != 0);
    QCOMPARE(pkt, original);
}

void TestTxBench::sendQueueResult_data()
{
    QTest::addColumn<bool>("allSent");

    QTest::newRow("all sent") << true;
    QTest::newRow("last one cut") << false;
}

void TestTxBench::sendQueueResult()
{
    QFETCH(bool, allSent);

    // 13107 records of 16 + 64 bytes: 1 048 560 bytes, the most that fits in 1 MiB
    const quint64 kRecords = 13107;
    const quint64 kRecordLen = sizeof(TestHdr) + 64;
    QByteArray buf;
    buf.reserve(int(kRecords * kRecordLen));
    for (quint64 i = 0; i < kRecords; i++) {
        const TestHdr hdr = { 0, 0, 64, 64 };
        buf.append(reinterpret_cast<const char*>(&hdr), sizeof(hdr));
        buf.append(QByteArray(64, char(i)));
    }
    const quint64 len = quint64(buf.size());
    QCOMPARE(len, kRecords * kRecordLen);

    // The same buffer: sent entirely, or cut one byte short of the end (then
    // the walk counts the records and the last one failed)
    const quint64 expectedSent = allSent ? kRecords : kRecords - 1;
    // volatile: the same call is not folded into one
    volatile quint64 sentLen = allSent ? len : len - 1;

    SendQueueResult r;
    QBENCHMARK {
        r = ::sendQueueResult<TestHdr>(buf.constData(), len, sentLen,
                kRecords, kRecords * 64, 1000000, 600000);
    }

    QCOMPARE(r.sent.pkts, expectedSent);
    QCOMPARE(r.sent.bytes, expectedSent * 64);
    QCOMPARE(r.sent.bufferBytes, expectedSent * kRecordLen);
    QCOMPARE(r.failures, kRecords - expectedSent);
    QCOMPARE(r.overheadUsec, qint64(400000));
}

void TestTxBench::interleavedSchedule_data()
{
    QTest::addColumn<int>("streams");

    QTest::newRow("10 streams") << 10;
    QTest::newRow("1000 streams") << 1000;
}

void TestTxBench::interleavedSchedule()
{
    QFETCH(int, streams);

    // Every stream at 100 pps: a packet every 10 ms; the step is the gap
    const quint64 kPps = 100;
    InterleavedStream st;
    st.burstSize = 1;
    st.ipg1 = st.ipg2 = 1000000000 / kPps;
    const QList<InterleavedStream> sched(streams, st);
    const quint64 minGap = st.ipg2;

    quint64 added = 0;
    bool completed = false;
    QBENCHMARK {
        added = 0;
        completed = forEachInterleavedPacket(sched, minGap, 1, 0,
            [&](int, quint64, quint64, quint64, quint64, quint64) {
                added++;
                return InterleavedVisit::Added;
            });
    }

    QVERIFY(completed);
    // 1 s at 100 pps for every stream
    QCOMPARE(added, quint64(streams) * kPps);
}

void TestTxBench::txWindowsMark()
{
    // The cost for each packet: no window closes
    TxWindows windows;
    windows.mark(0, 0);
    volatile qint64 usec = 500000;
    quint64 sent = 0;
    QBENCHMARK {
        windows.mark(usec, ++sent);
    }
    QCOMPARE(windows.stats().count, quint32(0));
}

void TestTxBench::linuxGetTimeStamp()
{
#ifdef Q_OS_LINUX
    TimeStamp start, now;
    getTimeStamp(&start);
    QBENCHMARK {
        getTimeStamp(&now);
    }
    QVERIFY(udiffTimeStamp(&start, &now) >= 0);
#else
    QSKIP("Linux only");
#endif
}

void TestTxBench::updatePacketList_data()
{
    QTest::addColumn<bool>("interleaved");
    QTest::addColumn<int>("streams");
    QTest::addColumn<quint32>("packets");
    QTest::addColumn<double>("pps");
    QTest::addColumn<bool>("randomLength");
    QTest::addColumn<quint64>("appended");   // packets added to the list
    QTest::addColumn<int>("sets");           // packet sets of the list
    QTest::addColumn<quint64>("pktBytes");   // bytes of each one, 0 if they differ

    // Frames of 64 bytes less the 4 of the FCS are 60 bytes, a stream with a
    // fixed payload has 1 distinct frame, the 1000 packets of a random length
    // one have 1000: frameVariableCount() x = that, n = packets / x, y =
    // packets % x, the list holds x + y packets (n >= 1) and a set per n
    QTest::newRow("sequential, 1 stream of 1000, fixed length")
        << false << 1 << quint32(1000) << 1000.0 << false
        << quint64(1)      // x = 1, n = 1000, y = 0: x + y = 1
        << 1 << quint64(60);
    QTest::newRow("sequential, 1 stream of 1000, random length 64-1518")
        << false << 1 << quint32(1000) << 1000.0 << true
        << quint64(1000)   // x = 1000, n = 1, y = 0: x + y = 1000
        << 1 << quint64(0);
    QTest::newRow("sequential, 10000 streams of 10")
        << false << 10000 << quint32(10) << 1000.0 << false
        << quint64(10000)  // per stream x = 1, n = 10, y = 0: 1 packet, 10000 streams
        << 10000 << quint64(60);
    // The packet count of a stream does not matter: the list is the schedule
    // of 10 s (100 x minGap of 100 ms) of every stream at 10 pps
    QTest::newRow("interleaved, 1000 streams at 10 pps")
        << true << 1000 << quint32(100) << 10.0 << false
        << quint64(100000) // 1000 streams x 10 pps x 10 s
        << 1 << quint64(60);
    // The same as two of the above, each frame read for the list of targets
    // of Safety/AllowedTargets
    QTest::newRow("sequential, 1 stream of 1000, random length, targets")
        << false << 1 << quint32(1000) << 1000.0 << true
        << quint64(1000) << 1 << quint64(0);
    QTest::newRow("interleaved, 1000 streams at 10 pps, targets")
        << true << 1000 << quint32(100) << 10.0 << false
        << quint64(100000) << 1 << quint64(60);
}

void TestTxBench::updatePacketList()
{
    QFETCH(bool, interleaved);
    QFETCH(int, streams);
    QFETCH(quint32, packets);
    QFETCH(double, pps);
    QFETCH(bool, randomLength);
    QFETCH(quint64, appended);
    QFETCH(int, sets);
    QFETCH(quint64, pktBytes);

    // Ethernet II + IPv4 + UDP + payload, as the streams of txbenchtool
    OstProto::Stream tmpl;
    {
        StreamBase base;
        base.protoDataCopyInto(tmpl);
        tmpl.clear_protocol();
        const int ids[] = {OstProto::Protocol::kMacFieldNumber,
                           OstProto::Protocol::kEth2FieldNumber,
                           OstProto::Protocol::kIp4FieldNumber,
                           OstProto::Protocol::kUdpFieldNumber,
                           OstProto::Protocol::kPayloadFieldNumber};
        for (int id : ids) {
            OstProto::Protocol *p = tmpl.add_protocol();
            p->mutable_protocol_id()->set_id(id);
            if (id == OstProto::Protocol::kMacFieldNumber) {
                // Fixed addresses: resolving them needs a device and a neighbour
                OstProto::Mac *mac = p->MutableExtension(OstProto::mac);
                mac->set_dst_mac(0x020000000002ULL);
                mac->set_dst_mac_mode(OstProto::Mac::e_mm_fixed);
                mac->set_src_mac(0x020000000001ULL);
                mac->set_src_mac_mode(OstProto::Mac::e_mm_fixed);
            }
        }
    }

    BenchPort port;
    OstProto::Port portData;
    portData.set_transmit_mode(interleaved ? OstProto::kInterleavedTransmit
                                           : OstProto::kSequentialTransmit);
    QVERIFY(port.modify(portData));
    if (QByteArray(QTest::currentDataTag()).endsWith("targets")) {
        SafetyPolicy policy;
        policy.targets.append(QHostAddress::parseSubnet("0.0.0.0/0"));
        port.setSafetyPolicy(policy);
    }

    for (int i = 0; i < streams; i++) {
        std::unique_ptr<StreamBase> s(new StreamBase(port.id()));
        s->protoDataCopyFrom(tmpl);
        s->setId(quint32(i + 1));
        s->setOrdinal(quint32(i));
        s->setEnabled(true);
        s->setLenMode(randomLength ? StreamBase::e_fl_random
                                   : StreamBase::e_fl_fixed);
        s->setFrameLen(64);
        s->setFrameLenMin(64);
        s->setFrameLenMax(1518);
        s->setSendUnit(StreamBase::e_su_packets);
        s->setNumPackets(packets);
        s->setPacketRate(pps);
        s->setNextWhat(StreamBase::e_nw_goto_next);
        QVERIFY(port.addStream(s.release()));
    }

    int errors = -1;
    QBENCHMARK {
        errors = port.updatePacketList();
    }

    QCOMPARE(errors, 0);
    QCOMPARE(port.appendedPackets(), appended);
    QCOMPARE(port.packetSets(), sets);
    if (pktBytes) {
        QCOMPARE(port.appendedBytes(), appended * pktBytes);
    } else {
        // 64 to 1518 bytes with the FCS: 60 to 1514 without it
        QVERIFY(port.appendedBytes() >= appended * 60);
        QVERIFY(port.appendedBytes() <= appended * 1514);
    }
    QVERIFY(!port.isDirty());

    // AbstractPort does not delete its streams
    while (port.streamCount() > 0)
        QVERIFY(port.deleteStream(int(port.streamAtIndex(0)->id())));
}

void TestTxBench::rpcSyncCallReply()
{
    RpcServer server(false);
    PortIdsService service;
    QVERIFY(server.registerService(&service, QHostAddress::LocalHost, 0));
    PbRpcChannel channel("127.0.0.1", server.serverPort(),
                         OstProto::Notification::default_instance());
    OstProto::OstService::Stub stub(&channel);
    QSignalSpy connected(&channel, &PbRpcChannel::connected);
    channel.establish();
    QTRY_COMPARE_WITH_TIMEOUT(connected.count(), 1, 5000);

    QString error;
    QVERIFY2(checkVersion(&stub, &error), qPrintable(error));
    QVERIFY(channel.framing() == RpcFraming::V2);

    OstProto::Void none;
    OstProto::PortIdList ids;
    QVERIFY2(rpcSyncCall(&stub, &OstProto::OstService::Stub::getPortIdList,
                         none, &ids, 5000, &error), qPrintable(error));
    QCOMPARE(ids.port_id_size(), 1);
    QCOMPARE(ids.port_id(0).id(), quint32(42));
    QCOMPARE(service.calls.load(), 1);
}

void TestTxBench::rpcSyncCallLateReply()
{
    RpcServer server(false);
    PortIdsService service;
    service.delayMs = 1500;
    QVERIFY(server.registerService(&service, QHostAddress::LocalHost, 0));
    PbRpcChannel channel("127.0.0.1", server.serverPort(),
                         OstProto::Notification::default_instance());
    OstProto::OstService::Stub stub(&channel);
    QSignalSpy connected(&channel, &PbRpcChannel::connected);
    channel.establish();
    QTRY_COMPARE_WITH_TIMEOUT(connected.count(), 1, 5000);

    // The deadline passes before the reply: false, and the reply of the
    // caller is untouched; the done of the cancelled call runs after the
    // function returned (ASan checks that nothing it uses is gone)
    QString error;
    QVERIFY2(checkVersion(&stub, &error), qPrintable(error));

    OstProto::Void none;
    OstProto::PortIdList ids;
    QElapsedTimer clock;
    clock.start();
    QVERIFY(!rpcSyncCall(&stub, &OstProto::OstService::Stub::getPortIdList,
                         none, &ids, 150, &error));
    QVERIFY(clock.elapsed() < 1000); // well before the reply, with room for a slow CI runner
    QVERIFY(!error.isEmpty());
    QCOMPARE(ids.port_id_size(), 0);

    // Let the late reply and the cancelled done come
    QTest::qWait(2000);
    QCOMPARE(service.calls.load(), 1);
}

void TestTxBench::rpcSyncCallNotConnected()
{
    // Nothing listens, and the channel never connects: the call fails
    PbRpcChannel channel("127.0.0.1", 1,
                         OstProto::Notification::default_instance());
    OstProto::OstService::Stub stub(&channel);

    OstProto::Void none;
    OstProto::PortIdList ids;
    QString error;
    QVERIFY(!rpcSyncCall(&stub, &OstProto::OstService::Stub::getPortIdList,
                         none, &ids, 3000, &error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(ids.port_id_size(), 0);
}

QTEST_GUILESS_MAIN(TestTxBench)
#include "tst_txbench.moc"
