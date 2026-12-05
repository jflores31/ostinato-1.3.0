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
// reading outside the buffer. Nothing is transmitted: the send function is a
// lambda and the buffers live in memory.
#include "txpacket.h"

#include <QtTest>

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

QTEST_APPLESS_MAIN(TestTxPacket)
#include "tst_txpacket.moc"
