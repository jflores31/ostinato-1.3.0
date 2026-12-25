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

// Helpers of drone's TX loop (server/txpacket.h): a packet whose send fails is
// not counted as sent, the T-Tag written into a packet is always restored to
// the original bytes (also when the send fails), failure warnings are rate
// limited, and the packets of a partly sent send queue are counted without
// reading outside the buffer. Also the sequence numbers stamped on a packet as
// it is sent, with its checksum corrected (SequenceCounters), and where
// Packet::l4ChecksumOffset() finds that checksum. Nothing is transmitted: the
// send function is a lambda and the buffers live in memory.
#include "txpacket.h"

#include "packet.h"
#include "protocolmanager.h"
#include "streambase.h"

#include <google/protobuf/text_format.h>

#include <QtTest>

extern ProtocolManager *OstProtocolManager;

namespace {

// A local copy: QCOMPARE binds a reference, and SignProtocol::kTypeLenTtag is
// a static const that has no out-of-class definition
const quint8 kTypeLenTtag = SignProtocol::kTypeLenTtag;

// Same layout as the 16 byte header of a send queue record (struct
// pcap_pkthdr on Windows): only caplen matters
struct TestHdr
{
    quint32 tsSec;
    quint32 tsUsec;
    quint32 caplen;
    quint32 len;
};
static_assert(sizeof(TestHdr) == 16, "TestHdr must be 16 bytes");

QByteArray record(quint32 caplen, char fill)
{
    TestHdr hdr = { 0, 0, caplen, caplen };
    QByteArray rec(reinterpret_cast<const char*>(&hdr), sizeof(hdr));
    rec.append(QByteArray(int(caplen), fill));
    return rec;
}

// Three records of caplen 60, 100 and 1514
QByteArray threeRecords()
{
    return record(60, 'a') + record(100, 'b') + record(1514, 'c');
}

uchar *bytesOf(QByteArray &ba)
{
    return reinterpret_cast<uchar*>(ba.data());
}

// Payload and the trailer StreamBase writes for a stream with sequence numbers
// (common/sign.h): End | slot | 0x86 | port | GUID | T-Tag | magic
QByteArray sequencePacket(quint32 guid, int payload = 46)
{
    QByteArray p(payload, '\x5a');
    const quint32 magic = SignProtocol::magic();
    for (int b : {0x00, 0, 0, 0, 0, 0x86, 0x00, 0x24,
                  int(guid >> 16), int(guid >> 8), int(guid), 0x61, 0x00, 0x22,
                  int(magic >> 24), int(magic >> 16), int(magic >> 8),
                  int(magic)})
        p.append(char(b & 0xff));
    return p;
}

struct Sent
{
    bool ok;            // what sendTxPacket() returned
    QByteArray packet;  // what the send function saw
    bool stamped;       // it saw a sequence TLV
    uint guid = 0;
    quint32 seq = 0;
    quint8 job = 0;
};

// Sends the packet with a send function that returns 'result'
Sent transmit(SequenceCounters &counters, QByteArray &packet, int result = 0,
              bool ttag = false, quint8 ttagId = 0)
{
    Sent s;
    s.ok = sendTxPacket([&](const uchar *p, int l) {
        s.packet = QByteArray(reinterpret_cast<const char*>(p), l);
        return result;
    }, bytesOf(packet), int(packet.size()), ttag, ttagId, &counters);
    s.stamped = SignProtocol::packetSequence(
        reinterpret_cast<const uchar*>(s.packet.constData()),
        int(s.packet.size()), &s.guid, &s.seq, &s.job);
    return s;
}

void add(SequenceCounters &counters, QByteArray &packet)
{
    counters.add(bytesOf(packet), int(packet.size()));
}

// RFC 1071: the sum over data with a right checksum is 0xFFFF
quint16 onesSum(const QByteArray &data, quint32 sum = 0)
{
    for (int i = 0; i < data.size(); i += 2) {
        quint32 word = quint32(uchar(data.at(i))) << 8;
        if (i + 1 < data.size())
            word |= uchar(data.at(i + 1));
        sum += word;
    }
    while (sum >> 16)
        sum = (sum & 0xFFFF) + (sum >> 16);
    return quint16(sum);
}

// A frame as StreamBase builds it: Ethernet II (with a VLAN tag), IPv4 or
// IPv6, the protocol 'l4' (of protocol.proto), a payload and the signature
struct Frame
{
    QByteArray bytes;
    int l3;         // offset of the IP header
    int l4;         // and of the L4 header
    int cksum;      // and of its checksum
    int pseudo;     // protocol of the pseudo header, 0: none

    quint16 checksum() const
    {
        return qFromBigEndian<quint16>(bytes.constData() + cksum);
    }
    void setChecksum(quint16 value)
    {
        qToBigEndian(value, bytes.data() + cksum);
    }
    // Of 'data', the same frame as sent: 0xFFFF if its checksum is right
    quint16 sum(const QByteArray &data) const
    {
        const QByteArray l4Data = data.mid(l4);
        if (!pseudo)
            return onesSum(l4Data);
        const bool v6 = l4 - l3 == 40;
        return onesSum(data.mid(l3 + (v6 ? 8 : 12), v6 ? 32 : 8) + l4Data,
                       quint32(pseudo) + quint32(l4Data.size()));
    }
    // The checksum of the whole frame, calculated from scratch
    quint16 calculated() const
    {
        Frame f = *this;
        f.setChecksum(0);
        return quint16(~f.sum(f.bytes));
    }
};

Frame streamFrame(bool v6, int l4, bool vlan, int frameLen)
{
    const QString ip = v6
        ? "protocol { protocol_id { id: 302 } [OstProto.ip6] { "
          "src_addr_hi: 0x20010db800000000 src_addr_lo: 1 "
          "dst_addr_hi: 0x20010db800000000 dst_addr_lo: 2 } } "
        : "protocol { protocol_id { id: 301 } [OstProto.ip4] { "
          "src_ip: 0x0a000001 dst_ip: 0x0a000002 } } ";
    const QString tag = vlan
        ? "protocol { protocol_id { id: 205 } [OstProto.vlan] { "
          "vlan_tag: 100 } } "
        : "";
    const QString text = QString(
        "stream_id { id: 1 } core { is_enabled: true frame_len: %1 } "
        "protocol { protocol_id { id: 100 } [OstProto.mac] { "
        "dst_mac: 1 dst_mac_mode: e_mm_fixed "
        "src_mac: 2 src_mac_mode: e_mm_fixed } } "
        "%2 protocol { protocol_id { id: 200 } } %3"
        "protocol { protocol_id { id: %4 } } "
        "protocol { protocol_id { id: 101 } [OstProto.payload] { "
        "pattern_mode: e_dp_inc_byte } } "
        "protocol { protocol_id { id: 105 } [OstProto.sign] { "
        "stream_guid: 9 sequence_numbers: true } }")
        .arg(frameLen).arg(tag, ip).arg(l4);

    OstProto::Stream proto;
    if (!google::protobuf::TextFormat::MergeFromString(text.toStdString(),
                                                       &proto))
        qFatal("bad stream: %s", qPrintable(text));
    StreamBase stream;
    stream.protoDataCopyFrom(proto);

    Frame f;
    f.bytes.fill('\0', 16384);
    f.bytes.truncate(stream.frameValue(bytesOf(f.bytes), int(f.bytes.size()),
                                       0));
    f.l3 = vlan ? 18 : 14;
    f.l4 = f.l3 + (v6 ? 40 : 20);
    f.cksum = f.l4 + (l4 == 400 ? 16 : l4 == 401 ? 6 : 2);
    f.pseudo = l4 == 400 ? 6 : l4 == 401 ? 17 : l4 == 404 ? 58 : 0;
    return f;
}

// Frames by hand for l4ChecksumOffset(): 'tags' VLAN tags and the L3 bytes
QByteArray ethFrame(int ethType, const QByteArray &l3, int tags = 0)
{
    QByteArray p(12, '\0');
    for (int i = 0; i < tags; i++)
        p.append(QByteArray::fromHex("81000001"));
    p.append(char(ethType >> 8));
    p.append(char(ethType & 0xff));
    return p + l3;
}

// 'fragment' is the flags and offset field; 20 bytes of L4 follow
QByteArray ip4(int protocol, int fragment = 0, int ihl = 5)
{
    QByteArray p(4*ihl + 20, '\0');
    p[0] = char(0x40 | ihl);
    p[6] = char(fragment >> 8);
    p[7] = char(fragment & 0xff);
    p[9] = char(protocol);
    return p;
}

// 'headers' are the extension headers, with their next header already set
QByteArray ip6(int nextHeader, const QByteArray &headers = QByteArray())
{
    QByteArray p(40, '\0');
    p[0] = char(0x60);
    p[6] = char(nextHeader);
    return p + headers + QByteArray(20, '\0');
}

// An extension header of 8 bytes; 'fragment' is the offset field of a
// fragment header
QByteArray extension(int nextHeader, int fragment = 0)
{
    QByteArray h(8, '\0');
    h[0] = char(nextHeader);
    h[2] = char(fragment >> 8);
    h[3] = char(fragment & 0xff);
    return h;
}

} // namespace

class TestTxPacket : public QObject
{
    Q_OBJECT

private slots:
    void ttagWrittenDuringSendAndRestored_data();
    void ttagWrittenDuringSendAndRestored();
    void restoresOriginalBytes();
    void nonTtagPacketUnchanged();
    void shortTtagPacket_data();
    void shortTtagPacket();
    void warnNow_data();
    void warnNow();
    void subtractFailedStreamStats();
    void packetsWithin_data();
    void packetsWithin();
    void hugeCaplen();
    void sendQueueResult_data();
    void sendQueueResult();
    void initTestCase() { OstProtocolManager = new ProtocolManager(); }
    void stampWritesAndRestores_data();
    void stampWritesAndRestores();
    void countersPerGuid();
    void failedSendKeepsNumber();
    void sequenceWraps();
    void newJobStartsAtZero();
    void stampWithTtagKeepsBoth();
    void ttagIdsPerGuid();
    void ttagIdsNotRepeatedIn30s();
    void notStamped();
    void l4ChecksumOffset_data();
    void l4ChecksumOffset();
    void stampedChecksums_data();
    void stampedChecksums();
    void udpChecksumDisabledStays();
    void udpChecksumZeroIsSentAsFfff();
    void tcpChecksumZeroIsCorrected();
    void txWindows_data();
    void txWindows();
};

void TestTxPacket::ttagWrittenDuringSendAndRestored_data()
{
    QTest::addColumn<int>("sendResult");
    QTest::addColumn<bool>("expected");

    QTest::newRow("success") << 0 << true;
    QTest::newRow("failure") << -1 << false;
}

void TestTxPacket::ttagWrittenDuringSendAndRestored()
{
    QFETCH(int, sendResult);
    QFETCH(bool, expected);

    const quint8 ttagId = 0x5c;
    QByteArray pkt(64, '\x11');
    pkt[58] = 0x00;
    pkt[59] = 0x22; // placeholder
    const QByteArray original = pkt;
    uchar *data = reinterpret_cast<uchar*>(pkt.data());
    const int len = pkt.size();

    int calls = 0;
    bool seenOk = false;
    bool ok = sendTxPacket([&](const uchar *p, int l) {
        calls++;
        seenOk = (p == data) && (l == len)
                    && (p[len-5] == kTypeLenTtag)
                    && (p[len-6] == ttagId);
        return sendResult;
    }, data, len, true, ttagId);

    QCOMPARE(calls, 1);
    QVERIFY(seenOk);
    QCOMPARE(ok, expected);
    QCOMPARE(pkt, original);
}

void TestTxPacket::restoresOriginalBytes()
{
    QByteArray pkt(40, '\x00');
    pkt[34] = char(0xAB); // len-6
    pkt[35] = char(0xCD); // len-5
    uchar *data = reinterpret_cast<uchar*>(pkt.data());

    sendTxPacket([](const uchar *, int) { return 0; }, data, pkt.size(),
                 true, 9);

    QCOMPARE(quint8(pkt[34]), quint8(0xAB));
    QCOMPARE(quint8(pkt[35]), quint8(0xCD));
}

void TestTxPacket::nonTtagPacketUnchanged()
{
    QByteArray pkt(40, '\x77');
    const QByteArray original = pkt;
    uchar *data = reinterpret_cast<uchar*>(pkt.data());
    bool unchangedDuring = false;

    bool ok = sendTxPacket([&](const uchar *p, int l) {
        unchangedDuring = (QByteArray(reinterpret_cast<const char*>(p), l)
                                == original);
        return 0;
    }, data, pkt.size(), false, 9);

    QVERIFY(ok);
    QVERIFY(unchangedDuring);
    QCOMPARE(pkt, original);
}

void TestTxPacket::shortTtagPacket_data()
{
    QTest::addColumn<int>("len");
    QTest::addColumn<bool>("sent");

    for (int len = 1; len <= 5; len++)
        QTest::newRow(qPrintable(QString("len %1").arg(len))) << len << false;
    QTest::newRow("len 6") << 6 << true;
}

void TestTxPacket::shortTtagPacket()
{
    QFETCH(int, len);
    QFETCH(bool, sent);

    // Extra bytes after the packet must never be touched either
    QByteArray buf(16, '\x33');
    const QByteArray original = buf;
    uchar *data = reinterpret_cast<uchar*>(buf.data());

    int calls = 0;
    uchar seen0 = 0, seen1 = 0;
    bool ok = sendTxPacket([&](const uchar *p, int l) {
        calls++;
        seen0 = p[0];
        seen1 = p[1];
        Q_UNUSED(l);
        return 0;
    }, data, len, true, 0x42);

    QCOMPARE(ok, sent);
    QCOMPARE(calls, sent ? 1 : 0);
    if (sent) {
        QCOMPARE(seen1, kTypeLenTtag); // pkt[len-5]
        QCOMPARE(seen0, uchar(0x42));                // pkt[len-6]
    }
    QCOMPARE(buf, original); // restored (or never written)
}

void TestTxPacket::warnNow_data()
{
    QTest::addColumn<quint64>("prevFailures");
    QTest::addColumn<quint64>("failures");
    QTest::addColumn<bool>("expected");

    // One failure at a time
    QTest::newRow("0") << quint64(0) << quint64(1) << true;
    QTest::newRow("1") << quint64(1) << quint64(2) << false;
    QTest::newRow("2") << quint64(2) << quint64(3) << false;
    QTest::newRow("9999") << quint64(9998) << quint64(9999) << false;
    QTest::newRow("10000") << quint64(9999) << quint64(10000) << false;
    QTest::newRow("10001") << quint64(10000) << quint64(10001) << true;
    QTest::newRow("20000") << quint64(19999) << quint64(20000) << false;
    QTest::newRow("20001") << quint64(20000) << quint64(20001) << true;

    // Ranges
    QTest::newRow("range (0,0)") << quint64(0) << quint64(0) << false;
    QTest::newRow("range (1,1)") << quint64(1) << quint64(1) << false;
    QTest::newRow("range (5,3)") << quint64(5) << quint64(3) << false;
    QTest::newRow("range (0,25000)") << quint64(0) << quint64(25000) << true;
    QTest::newRow("range (2,9999)") << quint64(2) << quint64(9999) << false;
    QTest::newRow("range (9999,10001)") << quint64(9999) << quint64(10001)
                                        << true;
    QTest::newRow("range (10000,10001)") << quint64(10000) << quint64(10001)
                                         << true;
    QTest::newRow("range (10000,10002)") << quint64(10000) << quint64(10002)
                                         << true;
    QTest::newRow("range (10001,20000)") << quint64(10001) << quint64(20000)
                                         << false;
    QTest::newRow("range (10001,20001)") << quint64(10001) << quint64(20001)
                                         << true;
}

void TestTxPacket::warnNow()
{
    QFETCH(quint64, prevFailures);
    QFETCH(quint64, failures);
    QFETCH(bool, expected);

    QCOMPARE(txFailureWarnNow(prevFailures, failures), expected);
}

void TestTxPacket::subtractFailedStreamStats()
{
    StreamStats ss;
    ss[1].tx_pkts = 10; ss[1].tx_bytes = 1000; ss[1].rx_pkts = 7;
    ss[1].rx_bytes = 700;
    ss[2].tx_pkts = 5; ss[2].tx_bytes = 500;
    ss[3].tx_pkts = 4; ss[3].tx_bytes = 400;
    ss[4].tx_pkts = 9; ss[4].tx_bytes = 90;

    StreamStats failed;
    failed[1].tx_pkts = 3; failed[1].tx_bytes = 300;   // normal
    failed[2].tx_pkts = 8; failed[2].tx_bytes = 100;   // pkts clamp at 0
    failed[3].tx_pkts = 1; failed[3].tx_bytes = 900;   // bytes clamp at 0
    failed[99].tx_pkts = 2; failed[99].tx_bytes = 200; // absent in ss

    ::subtractFailedStreamStats(ss, failed); // not the slot

    QCOMPARE(ss[1].tx_pkts, quint64(7));
    QCOMPARE(ss[1].tx_bytes, quint64(700));
    QCOMPARE(ss[1].rx_pkts, quint64(7));   // rx untouched
    QCOMPARE(ss[1].rx_bytes, quint64(700));
    QCOMPARE(ss[2].tx_pkts, quint64(0));
    QCOMPARE(ss[2].tx_bytes, quint64(400));
    QCOMPARE(ss[3].tx_pkts, quint64(3));
    QCOMPARE(ss[3].tx_bytes, quint64(0));
    QCOMPARE(ss[4].tx_pkts, quint64(9));   // not in failed: untouched
    QCOMPARE(ss[4].tx_bytes, quint64(90));
    QVERIFY(!ss.contains(99));
    QCOMPARE(ss.size(), 4);
}

void TestTxPacket::packetsWithin_data()
{
    QTest::addColumn<quint64>("bufferLen");
    QTest::addColumn<quint64>("sentLen");
    QTest::addColumn<quint64>("pkts");
    QTest::addColumn<quint64>("bytes");
    QTest::addColumn<quint64>("bufferBytes");

    const quint64 h = sizeof(TestHdr);
    const quint64 total = 3*h + 60 + 100 + 1514;
    const quint64 end1 = h + 60;
    const quint64 end2 = end1 + h + 100;

    QTest::newRow("all sent") << total << total
        << quint64(3) << quint64(60+100+1514) << total;
    QTest::newRow("nothing sent") << total << quint64(0)
        << quint64(0) << quint64(0) << quint64(0);
    QTest::newRow("end of first") << total << end1
        << quint64(1) << quint64(60) << end1;
    QTest::newRow("end of first minus 1") << total << end1 - 1
        << quint64(0) << quint64(0) << quint64(0);
    QTest::newRow("half of second") << total << end1 + (h + 100)/2
        << quint64(1) << quint64(60) << end1;
    QTest::newRow("end of second") << total << end2
        << quint64(2) << quint64(160) << end2;
    QTest::newRow("more than buffer") << total << total + 1000
        << quint64(3) << quint64(60+100+1514) << total;
    QTest::newRow("buffer cuts third") << total - 1 << (quint64(1) << 40)
        << quint64(2) << quint64(160) << end2;
    QTest::newRow("buffer shorter than a header") << quint64(15)
        << (quint64(1) << 40) << quint64(0) << quint64(0) << quint64(0);
    QTest::newRow("tail shorter than a header") << total + 10
        << (quint64(1) << 40) << quint64(3) << quint64(60+100+1514) << total;
}

void TestTxPacket::packetsWithin()
{
    QFETCH(quint64, bufferLen);
    QFETCH(quint64, sentLen);
    QFETCH(quint64, pkts);
    QFETCH(quint64, bytes);
    QFETCH(quint64, bufferBytes);

    // 10 trailing bytes, shorter than a header, after the three records
    const QByteArray all = threeRecords() + QByteArray(10, '\x7f');
    // Copy of exactly bufferLen bytes: reading past it would leave the heap
    // block (and is caught by sanitizers); with bufferLen == all.size() it is
    // the whole buffer
    const QByteArray buf = all.left(int(bufferLen));

    TxCount n = txPacketsWithin<TestHdr>(buf.constData(), bufferLen, sentLen);

    QCOMPARE(n.pkts, pkts);
    QCOMPARE(n.bytes, bytes);
    QCOMPARE(n.bufferBytes, bufferBytes);
}

void TestTxPacket::hugeCaplen()
{
    // A normal record followed by a header claiming 0xFFFFFFFF bytes of data
    // and just a few bytes after it: only the first record is counted and
    // nothing is read past the buffer
    const QByteArray buf = record(60, 'a') + record(0, 'x').left(sizeof(TestHdr))
                                + QByteArray(5, 'z');
    QByteArray b = buf;
    const quint32 huge = 0xFFFFFFFF;
    std::memcpy(b.data() + sizeof(TestHdr) + 60 + 8, &huge, sizeof(huge));

    TxCount n = txPacketsWithin<TestHdr>(b.constData(), b.size(),
                                         quint64(1) << 40);

    QCOMPARE(n.pkts, quint64(1));
    QCOMPARE(n.bytes, quint64(60));
    QCOMPARE(n.bufferBytes, quint64(sizeof(TestHdr) + 60));
}

void TestTxPacket::sendQueueResult_data()
{
    QTest::addColumn<quint64>("sentLen");
    QTest::addColumn<qint64>("usecDuration");
    QTest::addColumn<qint64>("usecElapsed");
    QTest::addColumn<quint64>("sentPkts");
    QTest::addColumn<quint64>("sentBytes");
    QTest::addColumn<quint64>("failures");
    QTest::addColumn<qint64>("overheadUsec");

    const quint64 h = sizeof(TestHdr);
    const quint64 total = 3*h + 60 + 100 + 1514;
    const quint64 twoRecs = 2*h + 60 + 100;

    QTest::newRow("full") << total << qint64(1000000) << qint64(1200000)
        << quint64(3) << quint64(1674) << quint64(0) << qint64(-200000);
    QTest::newRow("partial") << twoRecs << qint64(1000000) << qint64(100)
        << quint64(2) << quint64(160) << quint64(1) << qint64(999900);
    QTest::newRow("cutInThird") << twoRecs + h + 10 << qint64(1000000)
        << qint64(100)
        << quint64(2) << quint64(160) << quint64(1) << qint64(999900);
    QTest::newRow("rejected") << quint64(0) << qint64(1000000) << qint64(50)
        << quint64(0) << quint64(0) << quint64(3) << qint64(999950);
}

void TestTxPacket::sendQueueResult()
{
    QFETCH(quint64, sentLen);
    QFETCH(qint64, usecDuration);
    QFETCH(qint64, usecElapsed);
    QFETCH(quint64, sentPkts);
    QFETCH(quint64, sentBytes);
    QFETCH(quint64, failures);
    QFETCH(qint64, overheadUsec);

    const QByteArray buf = threeRecords();

    SendQueueResult r = ::sendQueueResult<TestHdr>(buf.constData(),
            quint64(buf.size()), sentLen, 3, 1674, usecDuration, usecElapsed);

    QCOMPARE(r.sent.pkts, sentPkts);
    QCOMPARE(r.sent.bytes, sentBytes);
    QCOMPARE(r.failures, failures);
    QCOMPARE(r.overheadUsec, overheadUsec);
}

void TestTxPacket::stampWritesAndRestores_data()
{
    QTest::addColumn<int>("result");
    QTest::newRow("success") << 0;
    QTest::newRow("failure") << -1;
}

void TestTxPacket::stampWritesAndRestores()
{
    QFETCH(int, result);

    SequenceCounters counters;
    QVERIFY(counters.isEmpty());
    QByteArray pkt = sequencePacket(0x123456);
    const QByteArray built = pkt;
    add(counters, pkt);
    QVERIFY(!counters.isEmpty());
    // Only the slot of the sequence is used by the list
    QCOMPARE(pkt.left(47), built.left(47));
    QCOMPARE(pkt.mid(51), built.mid(51));
    const QByteArray listed = pkt;

    const Sent s = transmit(counters, pkt, result);

    QCOMPARE(s.ok, result == 0);
    QVERIFY(s.stamped);
    QCOMPARE(s.guid, 0x123456u);
    QCOMPARE(s.seq, quint32(0));
    QCOMPARE(s.packet.left(46), built.left(46));
    QCOMPARE(s.packet.mid(52), built.mid(52));
    QCOMPARE(pkt, listed);
}

void TestTxPacket::countersPerGuid()
{
    SequenceCounters counters;
    QByteArray a = sequencePacket(1), b = sequencePacket(2);
    // Another stream with the GUID of the first
    QByteArray c = sequencePacket(1, 100);
    add(counters, a);
    add(counters, b);
    add(counters, c);

    QCOMPARE(transmit(counters, a).seq, quint32(0));
    QCOMPARE(transmit(counters, b).seq, quint32(0));
    QCOMPARE(transmit(counters, c).seq, quint32(1));
    QCOMPARE(transmit(counters, a).seq, quint32(2));
    const Sent s = transmit(counters, b);
    QCOMPARE(s.seq, quint32(1));
    QCOMPARE(s.guid, 2u);

    // A new list starts with no counters
    counters.clear();
    QVERIFY(counters.isEmpty());
}

void TestTxPacket::failedSendKeepsNumber()
{
    SequenceCounters counters;
    QByteArray pkt = sequencePacket(1);
    add(counters, pkt);

    QCOMPARE(transmit(counters, pkt).seq, quint32(0));
    QCOMPARE(transmit(counters, pkt, -1).seq, quint32(1));
    QCOMPARE(transmit(counters, pkt).seq, quint32(1));
    QCOMPARE(transmit(counters, pkt).seq, quint32(2));
}

void TestTxPacket::sequenceWraps()
{
    SequenceCounters counters;
    QByteArray pkt = sequencePacket(1);
    add(counters, pkt);
    counters.startJob();
    const quint8 job = transmit(counters, pkt).job;

    for (quint32 i = 1; i < 0xFFFFFF; i++)
        sendTxPacket([](const uchar *, int) { return 0; }, bytesOf(pkt),
                     int(pkt.size()), false, 0, &counters);

    const Sent last = transmit(counters, pkt);
    QCOMPARE(last.seq, quint32(0xFFFFFF));
    const Sent first = transmit(counters, pkt);
    QCOMPARE(first.seq, quint32(0));
    QCOMPARE(last.job, job);
    QCOMPARE(first.job, job);
}

void TestTxPacket::newJobStartsAtZero()
{
    SequenceCounters counters;
    QByteArray a = sequencePacket(1), b = sequencePacket(2);
    add(counters, a);
    add(counters, b);
    counters.startJob();
    transmit(counters, a);
    transmit(counters, b);
    const Sent before = transmit(counters, a);
    QCOMPARE(before.seq, quint32(1));

    counters.startJob();

    for (QByteArray *pkt : {&a, &b}) {
        const Sent s = transmit(counters, *pkt);
        QCOMPARE(s.seq, quint32(0));
        QCOMPARE(s.job, quint8(before.job + 1));
    }
}

void TestTxPacket::stampWithTtagKeepsBoth()
{
    SequenceCounters counters;
    QByteArray pkt = sequencePacket(0x42);
    add(counters, pkt);
    const QByteArray listed = pkt;

    const Sent s = transmit(counters, pkt, 0, true, 0x5c);

    QVERIFY(s.ok);
    QVERIFY(s.stamped);
    QCOMPARE(s.seq, quint32(0));
    uint ttagId = 0, guid = 0;
    QVERIFY(SignProtocol::packetTtagId(
        reinterpret_cast<const uchar*>(s.packet.constData()),
        int(s.packet.size()), &ttagId, &guid));
    QCOMPARE(ttagId, 0x5cu);
    QCOMPARE(guid, 0x42u);
    QCOMPARE(pkt, listed);
}

void TestTxPacket::ttagIdsPerGuid()
{
    TtagIds ids;
    QCOMPARE(ids.next(1, 0), std::optional<quint8>(0));
    QCOMPARE(ids.next(2, 0), std::optional<quint8>(0));
    // 125 ms apart, those of a GUID; a refused one uses no id
    QCOMPARE(ids.next(1, 124), std::optional<quint8>());
    QCOMPARE(ids.next(1, 125), std::optional<quint8>(1));
    QCOMPARE(ids.next(1, 249), std::optional<quint8>());
    QCOMPARE(ids.next(2, 1000), std::optional<quint8>(1));
}

void TestTxPacket::ttagIdsNotRepeatedIn30s()
{
    // A mark due every millisecond, for 70 s
    TtagIds ids;
    QList<qint64> lastUse(256, -1);
    qint64 previous = -1;
    int marks = 0;
    for (qint64 now = 0; now < 70000; now++) {
        const std::optional<quint8> id = ids.next(7, now);
        if (!id)
            continue;
        if (previous >= 0)
            QCOMPARE(now - previous, qint64(125));
        previous = now;
        if (lastUse[*id] >= 0)
            QVERIFY(now - lastUse[*id] > 30000);
        lastUse[*id] = now;
        marks++;
    }
    QCOMPARE(marks, 560);
}

void TestTxPacket::notStamped()
{
    SequenceCounters counters;
    QByteArray noTlv(64, '\x5a');
    QByteArray tooShort = sequencePacket(1).right(17);
    // A capture sent again: drone stamped it before
    QByteArray forwarded = sequencePacket(1);
    forwarded[forwarded.size() - 13] = char(0x85);
    QByteArray noMagic = sequencePacket(1);
    noMagic[noMagic.size() - 1] = char(~noMagic.back());
    for (QByteArray *pkt : {&noTlv, &tooShort, &forwarded, &noMagic}) {
        const QByteArray original = *pkt;
        add(counters, *pkt);
        QCOMPARE(*pkt, original);
    }
    QVERIFY(counters.isEmpty());

    // An index that no entry of the list has
    QByteArray outOfRange = sequencePacket(1);
    outOfRange.replace(outOfRange.size() - 17, 4, QByteArray(4, '\x7f'));
    QByteArray one = sequencePacket(1);
    add(counters, one);

    for (QByteArray *pkt : {&noTlv, &tooShort, &forwarded, &noMagic,
                            &outOfRange}) {
        const QByteArray original = *pkt;
        const Sent s = transmit(counters, *pkt);
        QVERIFY(s.ok);
        QCOMPARE(s.packet, original);
        QCOMPARE(*pkt, original);
    }
}

void TestTxPacket::l4ChecksumOffset_data()
{
    QTest::addColumn<QByteArray>("packet");
    QTest::addColumn<int>("offset");
    QTest::addColumn<int>("protocol");

    const int v4 = 0x0800, v6 = 0x86dd;
    QTest::newRow("tcp") << ethFrame(v4, ip4(6)) << 50 << 6;
    QTest::newRow("udp") << ethFrame(v4, ip4(17)) << 40 << 17;
    QTest::newRow("icmp") << ethFrame(v4, ip4(1)) << 36 << 1;
    QTest::newRow("igmp") << ethFrame(v4, ip4(2)) << 36 << 2;
    QTest::newRow("icmpv6") << ethFrame(v6, ip6(58)) << 56 << 58;
    QTest::newRow("udp over ipv6") << ethFrame(v6, ip6(17)) << 60 << 17;
    QTest::newRow("tcp with vlan") << ethFrame(v4, ip4(6), 1) << 54 << 6;
    QTest::newRow("two vlans") << ethFrame(v6, ip6(58), 2) << 64 << 58;
    QTest::newRow("ipv4 options") << ethFrame(v4, ip4(17, 0, 6)) << 44 << 17;
    QTest::newRow("hop by hop")
        << ethFrame(v6, ip6(0, extension(17))) << 68 << 17;
    QTest::newRow("routing and destination")
        << ethFrame(v6, ip6(43, extension(60) + extension(58))) << 72 << 58;

    // Only the first fragment has the L4 header
    QTest::newRow("first fragment")
        << ethFrame(v4, ip4(17, 0x2000)) << 40 << 17;
    QTest::newRow("later fragment") << ethFrame(v4, ip4(17, 1)) << 0 << 0;
    QTest::newRow("last fragment") << ethFrame(v4, ip4(1, 0x00b9)) << 0 << 0;
    QTest::newRow("first ipv6 fragment")
        << ethFrame(v6, ip6(44, extension(17, 1))) << 68 << 17;
    QTest::newRow("later ipv6 fragment")
        << ethFrame(v6, ip6(44, extension(17, 8))) << 0 << 0;

    // The data after these is not where the checksum would be
    QTest::newRow("ah") << ethFrame(v4, ip4(51)) << 0 << 0;
    QTest::newRow("esp") << ethFrame(v4, ip4(50)) << 0 << 0;
    QTest::newRow("ipv6 ah")
        << ethFrame(v6, ip6(51, extension(17))) << 0 << 0;
    QTest::newRow("ipv6 esp")
        << ethFrame(v6, ip6(50, extension(17))) << 0 << 0;
    QTest::newRow("ip in ip") << ethFrame(v4, ip4(4)) << 0 << 0;
    QTest::newRow("ipv6 in ipv4") << ethFrame(v4, ip4(41)) << 0 << 0;
    QTest::newRow("gre") << ethFrame(v4, ip4(47)) << 0 << 0;
    QTest::newRow("cut in the checksum")
        << ethFrame(v4, ip4(17)).left(41) << 0 << 0;
    QTest::newRow("cut in the icmp checksum")
        << ethFrame(v4, ip4(1)).left(37) << 0 << 0;
}

void TestTxPacket::l4ChecksumOffset()
{
    QFETCH(QByteArray, packet);
    QFETCH(int, offset);
    QFETCH(int, protocol);

    quint8 found = 0;
    QCOMPARE(int(Packet::l4ChecksumOffset(
                 reinterpret_cast<const uchar*>(packet.constData()),
                 int(packet.size()), &found)),
             offset);
    QCOMPARE(int(found), protocol);
}

void TestTxPacket::stampedChecksums_data()
{
    QTest::addColumn<bool>("v6");
    QTest::addColumn<int>("l4");    // of protocol.proto
    QTest::addColumn<bool>("vlan");
    QTest::addColumn<int>("frameLen");
    QTest::addColumn<bool>("ttag");

    struct Case { const char *name; bool v6; int l4; bool vlan; int len; };
    const Case cases[] = {
        {"udp", false, 401, false, 128},
        {"udp with no payload", false, 401, false, 64},
        {"tcp", false, 400, false, 128},
        {"udp over ipv6", true, 401, false, 128},
        {"tcp over ipv6", true, 400, false, 128},
        {"icmp", false, 402, false, 128},
        {"igmp", false, 403, false, 128},
        {"mld", true, 404, false, 128},
        {"udp with vlan", false, 401, true, 128},
        {"tcp over ipv6 with vlan", true, 400, true, 128},
    };
    // An odd length moves the trailer to the other half of the words summed
    for (const Case &c : cases)
        for (int odd = 0; odd < 2; odd++)
            for (int ttag = 0; ttag < 2; ttag++)
                QTest::addRow("%s, %d bytes%s", c.name, c.len + odd,
                              ttag ? ", T-Tag" : "")
                    << c.v6 << c.l4 << c.vlan << c.len + odd << bool(ttag);
}

void TestTxPacket::stampedChecksums()
{
    QFETCH(bool, v6);
    QFETCH(int, l4);
    QFETCH(bool, vlan);
    QFETCH(int, frameLen);
    QFETCH(bool, ttag);

    Frame f = streamFrame(v6, l4, vlan, frameLen);
    QCOMPARE(f.bytes.size(), frameLen - 4);
    QCOMPARE(f.sum(f.bytes), quint16(0xFFFF)); // as built

    SequenceCounters counters;
    // Another entry first, so that the slot of the frame is not all zeros
    QByteArray other = sequencePacket(1);
    add(counters, other);
    add(counters, f.bytes);
    const QByteArray listed = f.bytes;
    counters.startJob();

    for (int i = 0; i < 3; i++) {
        const Sent s = transmit(counters, f.bytes, 0, ttag,
                                quint8(0xa5 + i));
        QVERIFY(s.ok);
        QVERIFY(s.stamped);
        QCOMPARE(s.seq, quint32(i));
        QCOMPARE(s.guid, 9u);
        QCOMPARE(f.sum(s.packet), quint16(0xFFFF));
        QCOMPARE(f.bytes, listed);
    }
}

void TestTxPacket::udpChecksumDisabledStays()
{
    Frame f = streamFrame(false, 401, false, 128);
    f.setChecksum(0);
    SequenceCounters counters;
    add(counters, f.bytes);

    const Sent s = transmit(counters, f.bytes);

    QVERIFY(s.stamped);
    QCOMPARE(qFromBigEndian<quint16>(s.packet.constData() + f.cksum),
             quint16(0));
}

void TestTxPacket::udpChecksumZeroIsSentAsFfff()
{
    Frame built = streamFrame(false, 401, false, 128);
    SequenceCounters counters;
    add(counters, built.bytes);

    // The first job is random and changes the sum: with every one of them
    for (int i = 0; i < 256; i++) {
        counters.startJob();
        Frame f = built;

        // A failed send keeps the number: the next one stamps the same bytes
        const Sent probe = transmit(counters, f.bytes, -1);
        QVERIFY(probe.stamped);
        const quint16 sentSum =
            qFromBigEndian<quint16>(probe.packet.constData() + f.cksum);
        // Adding that to a word of the payload makes the sum of the stamped
        // frame 0xFFFF with no checksum, so its checksum is 0
        char *word = f.bytes.data() + f.l4 + 8;
        quint32 sum = quint32(qFromBigEndian<quint16>(word)) + sentSum;
        sum = (sum & 0xFFFF) + (sum >> 16);
        qToBigEndian(quint16(sum), word);
        // The frame as built, with the slot of the sequence as the list keeps
        // it: that of the first entry is all zeros. UdpProtocol writes a
        // checksum of 0, which would say there is none, as 0xFFFF
        const quint16 cksum = f.calculated();
        f.setChecksum(cksum ? cksum : quint16(0xFFFF));

        const Sent s = transmit(counters, f.bytes);

        QVERIFY(s.stamped);
        QCOMPARE(qFromBigEndian<quint16>(s.packet.constData() + f.cksum),
                 quint16(0xFFFF));
        QCOMPARE(f.sum(s.packet), quint16(0xFFFF));
    }
}

void TestTxPacket::tcpChecksumZeroIsCorrected()
{
    Frame f = streamFrame(false, 400, false, 128);
    // A payload that gives the frame a checksum of 0, which in TCP is a value
    char *word = f.bytes.data() + f.l4 + 20;
    quint32 sum = quint32(qFromBigEndian<quint16>(word)) + f.checksum();
    sum = (sum & 0xFFFF) + (sum >> 16);
    qToBigEndian(quint16(sum), word);
    f.setChecksum(0);
    QCOMPARE(f.calculated(), quint16(0));
    SequenceCounters counters;
    add(counters, f.bytes);

    const Sent s = transmit(counters, f.bytes);

    QVERIFY(s.stamped);
    QCOMPARE(f.sum(s.packet), quint16(0xFFFF));
}

void TestTxPacket::txWindows_data()
{
    // 'sends' sends of 'batch' packets, one every 'periodUsec'; from the send
    // 'stallAt' on they come 3 s late
    QTest::addColumn<quint64>("batch");
    QTest::addColumn<double>("periodUsec");
    QTest::addColumn<int>("sends");
    QTest::addColumn<int>("stallAt");
    QTest::addColumn<quint32>("count");
    QTest::addColumn<double>("minPps");
    QTest::addColumn<double>("maxPps");

    QTest::newRow("1000 pps") << quint64(1) << 1000.0 << 3001 << -1
                              << quint32(3) << 1000.0 << 1000.0;
    // Queues of the Windows path: counted whole, but only once they are sent
    QTest::newRow("1000 pps, queues of 950")
        << quint64(950) << 950000.0 << 9 << -1 << quint32(4)
        << 1000.0 << 1000.0;
    QTest::newRow("1000 pps, queues of 600")
        << quint64(600) << 600000.0 << 7 << -1 << quint32(3)
        << 1000.0 << 1000.0;
    QTest::newRow("1.5 pps") << quint64(1) << 1e6/1.5 << 7 << -1
                             << quint32(3) << 1.5 << 1.5;
    QTest::newRow("0.4 pps") << quint64(1) << 2500000.0 << 5 << -1
                             << quint32(4) << 0.4 << 0.4;
    // The window from 1 s on ends with the send 1500, at 4.5 s: 500 packets
    QTest::newRow("stall of 3 s") << quint64(1) << 1000.0 << 2501 << 1500
                                  << quint32(3) << 500/3.5 << 1000.0;
    QTest::newRow("under 1 s") << quint64(1) << 1000.0 << 1000 << -1
                               << quint32(0) << 0.0 << 0.0;
}

void TestTxPacket::txWindows()
{
    QFETCH(quint64, batch);
    QFETCH(double, periodUsec);
    QFETCH(int, sends);
    QFETCH(int, stallAt);
    QFETCH(quint32, count);
    QFETCH(double, minPps);
    QFETCH(double, maxPps);

    TxWindows windows;
    for (int i = 0; i < sends; i++) {
        const qint64 stall = stallAt >= 0 && i >= stallAt ? 3000000 : 0;
        windows.mark(qRound64(i * periodUsec) + stall, quint64(i) * batch);
    }

    const TxWindowStats stats = windows.stats();
    QCOMPARE(stats.count, count);
    QVERIFY2(qAbs(stats.minPps - minPps) <= 1e-6 * minPps,
             qPrintable(QString::number(stats.minPps, 'g', 12)));
    QVERIFY2(qAbs(stats.maxPps - maxPps) <= 1e-6 * maxPps,
             qPrintable(QString::number(stats.maxPps, 'g', 12)));

    // A new transmit: nothing of the one before, not even the open window
    windows.clear();
    QCOMPARE(windows.stats().count, quint32(0));
    windows.mark(0, 0);
    windows.mark(1000000, 5);
    QCOMPARE(windows.stats().count, quint32(1));
    QCOMPARE(windows.stats().minPps, 5.0);
    QCOMPARE(windows.stats().maxPps, 5.0);
}

QTEST_GUILESS_MAIN(TestTxPacket)
#include "tst_txpacket.moc"
