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

// Bounded parsing of drone's network input: the RPC message length limit
// (rpc/rpcmsglimit.h) and the pure parsers of the device emulation RX path
// (server/emulparse.h). The "cut" cases build a complete and valid message
// and pass a shorter length: the bytes after that length are valid, so a
// parser that read beyond it would succeed. It must fail instead and, when it
// writes, leave the buffer untouched.
#include "emulparse.h"
#include "rpcmsglimit.h"

#include <QtTest>

namespace {

const quint16 kTpid = 0x8100;
const quint16 kTpidQinQ = 0x88a8;

bool isTpid(quint16 type)
{
    return type == kTpid || type == kTpidQinQ;
}

void append16(QByteArray *ba, quint16 v)
{
    ba->append(char(v >> 8));
    ba->append(char(v & 0xff));
}

void append32(QByteArray *ba, quint32 v)
{
    append16(ba, quint16(v >> 16));
    append16(ba, quint16(v & 0xffff));
}

void appendMac(QByteArray *ba, quint64 mac)
{
    append16(ba, quint16(mac >> 32));
    append32(ba, quint32(mac & 0xffffffff));
}

// Ethernet frame: MACs, 'tci.size()' tags (alternating TPIDs), 'ethType',
// then 'payload' bytes of 0x55
QByteArray ethFrame(const QList<quint16> &tci, quint16 ethType, int payload = 20)
{
    QByteArray f;

    appendMac(&f, 0x001122334455ULL); // dst
    appendMac(&f, 0x66778899aabbULL); // src
    for (int i = 0; i < tci.size(); i++) {
        append16(&f, (i % 2) ? kTpidQinQ : kTpid);
        append16(&f, tci.at(i));
    }
    append16(&f, ethType);
    f.append(QByteArray(payload, char(0x55)));
    return f;
}

const uchar *u(const QByteArray &ba)
{
    return reinterpret_cast<const uchar*>(ba.constData());
}

uchar *u(QByteArray &ba)
{
    return reinterpret_cast<uchar*>(ba.data());
}

// 28 bytes of ARP request + 'pad' bytes
QByteArray arpPacket(quint16 op = 1, int pad = 18)
{
    QByteArray a;

    append16(&a, 1);      // htype
    append16(&a, 0x0800); // ptype
    a.append(char(6));    // hlen
    a.append(char(4));    // plen
    append16(&a, op);
    appendMac(&a, 0x001122334455ULL); // sender mac
    append32(&a, 0x0a000001);         // sender ip
    appendMac(&a, 0x66778899aabbULL); // target mac
    append32(&a, 0x0a000002);         // target ip
    a.append(QByteArray(pad, char(0)));
    return a;
}

// One's complement sum of 16-bit big endian words, plus 'extra' (e.g. the
// IPv6 pseudo header), folded to 16 bits
quint16 onesSum(const QByteArray &ba, quint32 extra)
{
    quint32 sum = extra;

    for (int i = 0; i + 1 < ba.size(); i += 2)
        sum += (quint8(ba.at(i)) << 8) | quint8(ba.at(i + 1));
    if (ba.size() & 1)
        sum += quint8(ba.at(ba.size() - 1)) << 8;
    while (sum >> 16)
        sum = (sum & 0xffff) + (sum >> 16);
    return quint16(sum);
}

// 8 byte ICMP echo header + 8 bytes of data, with a correct checksum
QByteArray icmpEcho(quint8 type, quint32 pseudoSum)
{
    QByteArray m;

    m.append(char(type));
    m.append(char(0));    // code
    append16(&m, 0);      // checksum
    append16(&m, 0x1234); // identifier
    append16(&m, 0x0001); // sequence number
    for (int i = 0; i < 8; i++)
        m.append(char(0x30 + i));

    const quint16 cksum = quint16(~onesSum(m, pseudoSum));
    m[2] = char(cksum >> 8);
    m[3] = char(cksum & 0xff);
    return m;
}

// 24 bytes of NS/NA up to the target address, then an option of 8 bytes
// (type, length, MAC), then 8 bytes of 0x55
QByteArray ndpMessage(quint8 type, quint8 optType, quint8 optLen, quint64 mac)
{
    QByteArray m;

    m.append(char(type));
    m.append(char(0));
    append16(&m, 0);        // checksum
    append32(&m, 0);        // flags/reserved
    for (int i = 0; i < 16; i++) // target address
        m.append(char(0x20 + i));
    m.append(char(optType));
    m.append(char(optLen));
    appendMac(&m, mac);
    m.append(QByteArray(8, char(0x55)));
    return m;
}

} // namespace

class TestNetInput : public QObject
{
    Q_OBJECT

private slots:
    // --- RPC ---
    void rpcLimitConstants();
    void rpcLengthLimit_data();
    void rpcLengthLimit();
    void rpcMaxLength();

    // --- Ethernet / VLAN ---
    void emulConstants();
    void ethUntagged();
    void ethVlanTags_data();
    void ethVlanTags();
    void ethTooManyTags();
    void ethFailureLeavesTags();
    void ethCutFrames_data();
    void ethCutFrames();
    void ethNotTpid();

    // --- ARP ---
    void arpValid();
    void arpPadded();
    void arpTooShort_data();
    void arpTooShort();
    void arpInvalidFields_data();
    void arpInvalidFields();

    // --- ICMP ---
    void icmp4EchoToReply();
    void icmp6EchoToReply();
    void icmpEchoMinLen();
    void icmpNotEcho();
    void icmpEchoTooShort_data();
    void icmpEchoTooShort();

    // --- NDP ---
    void ndpOptionValid_data();
    void ndpOptionValid();
    void ndpOptionCut_data();
    void ndpOptionCut();
    void ndpOptionWrongType();
    void ndpOptionWrongLength();

    // --- all ---
    void negativeLength();
};

// ---------------------------------------------------------------- RPC

void TestNetInput::rpcLimitConstants()
{
    // Local copies: QCOMPARE binds a reference to its arguments
    const quint32 maxLen = kMaxRpcMsgLen;
    const quint32 maxPreCompatLen = kMaxPreCompatRpcMsgLen;

    QCOMPARE(maxLen, quint32(64) * 1024 * 1024);
    QCOMPARE(maxLen, quint32(67108864));
    QCOMPARE(maxPreCompatLen, quint32(64) * 1024);
    QCOMPARE(maxPreCompatLen, quint32(65536));
}

void TestNetInput::rpcLengthLimit_data()
{
    QTest::addColumn<quint32>("len");
    QTest::addColumn<bool>("compatCheckDone");
    QTest::addColumn<bool>("acceptable");

    QTest::newRow("done: 0") << quint32(0) << true << true;
    QTest::newRow("done: 64 MiB") << quint32(64 * 1024 * 1024) << true << true;
    QTest::newRow("done: 64 MiB + 1")
        << quint32(64 * 1024 * 1024 + 1) << true << false;
    QTest::newRow("done: 0xFFFFFFF8") << quint32(0xfffffff8) << true << false;
    QTest::newRow("done: 0xFFFFFFFF") << quint32(0xffffffff) << true << false;

    QTest::newRow("pending: 0") << quint32(0) << false << true;
    QTest::newRow("pending: 64 KiB") << quint32(64 * 1024) << false << true;
    QTest::newRow("pending: 64 KiB + 1")
        << quint32(64 * 1024 + 1) << false << false;
    QTest::newRow("pending: 64 MiB")
        << quint32(64 * 1024 * 1024) << false << false;
}

void TestNetInput::rpcLengthLimit()
{
    QFETCH(quint32, len);
    QFETCH(bool, compatCheckDone);
    QFETCH(bool, acceptable);

    QCOMPARE(rpcMessageLengthAcceptable(len, compatCheckDone), acceptable);
}

void TestNetInput::rpcMaxLength()
{
    const quint32 done = rpcMaxMessageLength(true);
    const quint32 pending = rpcMaxMessageLength(false);

    QCOMPARE(done, quint32(64) * 1024 * 1024);
    QCOMPARE(pending, quint32(64) * 1024);
}

// ---------------------------------------------------- Ethernet / VLAN

void TestNetInput::emulConstants()
{
    const int maxTags = kMaxEmulVlanTags;
    const int arpLen = kArpIp4Len;
    const int icmpHdrLen = kIcmpHdrLen;
    const int icmpEchoHdrLen = kIcmpEchoHdrLen;
    const int ndpMinLen = kNdpMinLen;
    const int ndpOptLen = kNdpWithLinkLayerOptLen;
    const quint8 srcOpt = kNdpOptSourceLinkLayer;
    const quint8 tgtOpt = kNdpOptTargetLinkLayer;

    QCOMPARE(maxTags, 4);
    QCOMPARE(arpLen, 28);
    QCOMPARE(icmpHdrLen, 4);
    QCOMPARE(icmpEchoHdrLen, 8);
    QCOMPARE(ndpMinLen, 24);
    QCOMPARE(ndpOptLen, 32);
    QCOMPARE(srcOpt, quint8(1));
    QCOMPARE(tgtOpt, quint8(2));
}

void TestNetInput::ethUntagged()
{
    const QByteArray f = ethFrame({}, 0x0806);
    EthVlanTags tags;

    QVERIFY(parseEthVlanTags(u(f), f.size(), isTpid, &tags));
    QCOMPARE(tags.count, 0);
    QCOMPARE(tags.ethTypeOffset, 12);
    QCOMPARE(tags.ethType, quint16(0x0806));
}

void TestNetInput::ethVlanTags_data()
{
    QTest::addColumn<QList<quint16> >("tci");

    QTest::newRow("1 tag") << QList<quint16>{0x0064};
    QTest::newRow("2 tags") << QList<quint16>{0x2065, 0x0fff};
    QTest::newRow("4 tags (the maximum)")
        << QList<quint16>{0x0001, 0xa002, 0x0003, 0xe004};
}

void TestNetInput::ethVlanTags()
{
    QFETCH(QList<quint16>, tci);
    const QByteArray f = ethFrame(tci, 0x86dd);
    EthVlanTags tags;

    QVERIFY(parseEthVlanTags(u(f), f.size(), isTpid, &tags));
    QCOMPARE(tags.count, int(tci.size()));
    for (int i = 0; i < tci.size(); i++)
        QCOMPARE(tags.vlan[i], tci.at(i));
    QCOMPARE(tags.ethTypeOffset, 12 + 4 * int(tci.size()));
    QCOMPARE(tags.ethType, quint16(0x86dd));
}

void TestNetInput::ethTooManyTags()
{
    const QByteArray f = ethFrame({1, 2, 3, 4, 5}, 0x0800);
    EthVlanTags tags;

    QVERIFY(!parseEthVlanTags(u(f), f.size(), isTpid, &tags));

    // Many more than 5, up to the end of a large frame
    const QByteArray g = ethFrame(QList<quint16>(300, 7), 0x0800);
    QVERIFY(!parseEthVlanTags(u(g), g.size(), isTpid, &tags));
}

namespace {

// Fills 'tags' with values that no successful parse of the test frames gives
void fillSentinel(EthVlanTags *tags)
{
    tags->count = 3;
    tags->ethTypeOffset = 99;
    tags->ethType = 0xBEEF;
    for (int i = 0; i < kMaxEmulVlanTags; i++)
        tags->vlan[i] = quint16(0xAAAA + i);
}

bool sentinelIntact(const EthVlanTags &tags)
{
    if (tags.count != 3 || tags.ethTypeOffset != 99 || tags.ethType != 0xBEEF)
        return false;
    for (int i = 0; i < kMaxEmulVlanTags; i++) {
        if (tags.vlan[i] != quint16(0xAAAA + i))
            return false;
    }
    return true;
}

} // namespace

void TestNetInput::ethFailureLeavesTags()
{
    EthVlanTags tags;

    // Too many tags
    const QByteArray many = ethFrame({1, 2, 3, 4, 5}, 0x0800);
    fillSentinel(&tags);
    QVERIFY(!parseEthVlanTags(u(many), many.size(), isTpid, &tags));
    QVERIFY(sentinelIntact(tags));

    // Cut in the middle of the tags, after a few of them were parsed
    const QByteArray f = ethFrame({1, 2, 3}, 0x0800);
    for (int len = 0; len < 12 + 4 * 3 + 2; len++) {
        fillSentinel(&tags);
        QVERIFY(!parseEthVlanTags(u(f), len, isTpid, &tags));
        QVERIFY2(sentinelIntact(tags),
                 qPrintable(QString("len %1 changed tags").arg(len)));
    }

    // Negative length
    fillSentinel(&tags);
    QVERIFY(!parseEthVlanTags(u(f), -1, isTpid, &tags));
    QVERIFY(sentinelIntact(tags));
}

void TestNetInput::ethCutFrames_data()
{
    QTest::addColumn<int>("numTags");

    QTest::newRow("untagged") << 0;
    QTest::newRow("1 tag") << 1;
    QTest::newRow("2 tags") << 2;
    QTest::newRow("4 tags") << 4;
}

void TestNetInput::ethCutFrames()
{
    QFETCH(int, numTags);
    const QByteArray f = ethFrame(QList<quint16>(numTags, 0x0123), 0x0800);
    const int fullLen = 12 + 4 * numTags + 2; // up to and incl. the EtherType
    EthVlanTags tags;

    // Every length that cuts the tags or the final EtherType
    for (int len = 0; len < fullLen; len++) {
        QVERIFY2(!parseEthVlanTags(u(f), len, isTpid, &tags),
                 qPrintable(QString("len %1 accepted").arg(len)));
    }

    // The shortest complete frame
    QVERIFY(parseEthVlanTags(u(f), fullLen, isTpid, &tags));
    QCOMPARE(tags.count, numTags);
    QCOMPARE(tags.ethTypeOffset, 12 + 4 * numTags);
    QCOMPARE(tags.ethType, quint16(0x0800));
}

void TestNetInput::ethNotTpid()
{
    const QByteArray f = ethFrame({0x0064}, 0x0800);
    EthVlanTags tags;
    // 0x8100 is not a TPID for this predicate: it is the EtherType
    auto noTpid = [](quint16) { return false; };

    QVERIFY(parseEthVlanTags(u(f), f.size(), noTpid, &tags));
    QCOMPARE(tags.count, 0);
    QCOMPARE(tags.ethTypeOffset, 12);
    QCOMPARE(tags.ethType, kTpid);
}

// ---------------------------------------------------------------- ARP

void TestNetInput::arpValid()
{
    const QByteArray a = arpPacket(1, 0);
    ArpIp4 arp;

    QVERIFY(parseArpIp4(u(a), a.size(), &arp));
    QCOMPARE(arp.opCode, quint16(1));
    QCOMPARE(arp.srcMac, quint64(0x001122334455ULL));
    QCOMPARE(arp.srcIp, quint32(0x0a000001));
    QCOMPARE(arp.tgtMac, quint64(0x66778899aabbULL));
    QCOMPARE(arp.tgtIp, quint32(0x0a000002));

    const QByteArray r = arpPacket(2, 0);
    QVERIFY(parseArpIp4(u(r), r.size(), &arp));
    QCOMPARE(arp.opCode, quint16(2));
}

void TestNetInput::arpPadded()
{
    // Ethernet minimum frame padding after the 28 bytes of ARP
    const QByteArray a = arpPacket(1, 18);
    ArpIp4 arp;

    QCOMPARE(a.size(), 46);
    QVERIFY(parseArpIp4(u(a), a.size(), &arp));
    QCOMPARE(arp.tgtIp, quint32(0x0a000002));
}

void TestNetInput::arpTooShort_data()
{
    QTest::addColumn<int>("len");

    for (int len = 0; len < 28; len++)
        QTest::newRow(qPrintable(QString::number(len))) << len;
}

void TestNetInput::arpTooShort()
{
    QFETCH(int, len);
    const QByteArray a = arpPacket(1, 18); // valid bytes after 'len'
    ArpIp4 arp;

    QVERIFY(!parseArpIp4(u(a), len, &arp));
}

void TestNetInput::arpInvalidFields_data()
{
    QTest::addColumn<int>("offset");
    QTest::addColumn<int>("value");

    QTest::newRow("htype") << 1 << 6;      // not Ethernet
    QTest::newRow("ptype") << 2 << 0x86;   // not IPv4
    QTest::newRow("hlen") << 4 << 8;
    QTest::newRow("plen") << 5 << 16;
}

void TestNetInput::arpInvalidFields()
{
    QFETCH(int, offset);
    QFETCH(int, value);
    QByteArray a = arpPacket(1, 18);
    ArpIp4 arp;

    a[offset] = char(value);
    QVERIFY(!parseArpIp4(u(a), a.size(), &arp));
}

// --------------------------------------------------------------- ICMP

void TestNetInput::icmp4EchoToReply()
{
    QByteArray m = icmpEcho(8, 0);
    const QByteArray orig = m;

    QCOMPARE(onesSum(m, 0), quint16(0xffff)); // the request is well formed

    QVERIFY(::icmpEchoToReply(u(m), m.size(), 8, 0));
    QCOMPARE(quint8(m.at(0)), quint8(0));
    QCOMPARE(onesSum(m, 0), quint16(0xffff));
    // Only the type and the checksum change
    QCOMPARE(m.mid(1, 1), orig.mid(1, 1));
    QCOMPARE(m.mid(4), orig.mid(4));
}

void TestNetInput::icmp6EchoToReply()
{
    const quint32 pseudoSum = 0x1a2b3c4d; // stands for the IPv6 pseudo header
    QByteArray m = icmpEcho(128, pseudoSum);
    const QByteArray orig = m;

    QCOMPARE(onesSum(m, pseudoSum), quint16(0xffff));

    QVERIFY(::icmpEchoToReply(u(m), m.size(), 128, 129));
    QCOMPARE(quint8(m.at(0)), quint8(129));
    QCOMPARE(onesSum(m, pseudoSum), quint16(0xffff));
    QCOMPARE(m.mid(1, 1), orig.mid(1, 1));
    QCOMPARE(m.mid(4), orig.mid(4));
}

void TestNetInput::icmpEchoMinLen()
{
    // Echo header only: 8 bytes are enough
    QByteArray m = icmpEcho(8, 0).left(8);

    QVERIFY(::icmpEchoToReply(u(m), m.size(), 8, 0));
    QCOMPARE(quint8(m.at(0)), quint8(0));
}

void TestNetInput::icmpNotEcho()
{
    // v4 echo reply, destination unreachable, v6 echo reply, v6 echo request
    // asked as a v4 one, v4 echo request asked as a v6 one
    const struct {
        quint8 type, request, reply;
    } cases[] = {
        {0, 8, 0}, {3, 8, 0}, {129, 128, 129}, {128, 8, 0}, {8, 128, 129},
    };

    for (const auto &c : cases) {
        QByteArray m = icmpEcho(c.type, 0);
        const QByteArray orig = m;

        QVERIFY(!::icmpEchoToReply(u(m), m.size(), c.request, c.reply));
        QCOMPARE(m, orig);
    }
}

void TestNetInput::icmpEchoTooShort_data()
{
    QTest::addColumn<int>("len");

    for (int len = 0; len < 8; len++)
        QTest::newRow(qPrintable(QString::number(len))) << len;
}

void TestNetInput::icmpEchoTooShort()
{
    QFETCH(int, len);
    QByteArray m = icmpEcho(8, 0); // valid bytes after 'len'
    const QByteArray orig = m;

    QVERIFY(!::icmpEchoToReply(u(m), len, 8, 0));
    QCOMPARE(m, orig);
}

// ---------------------------------------------------------------- NDP

void TestNetInput::ndpOptionValid_data()
{
    QTest::addColumn<quint8>("type");
    QTest::addColumn<quint8>("optionType");
    QTest::addColumn<quint64>("mac");

    QTest::newRow("NS, source link-layer")
        << quint8(135) << kNdpOptSourceLinkLayer << quint64(0x001122334455ULL);
    QTest::newRow("NA, target link-layer")
        << quint8(136) << kNdpOptTargetLinkLayer << quint64(0xa1b2c3d4e5f6ULL);
}

void TestNetInput::ndpOptionValid()
{
    QFETCH(quint8, type);
    QFETCH(quint8, optionType);
    QFETCH(quint64, mac);
    const QByteArray m = ndpMessage(type, optionType, 1, mac);
    quint64 got = 0;

    QVERIFY(ndpLinkLayerOption(u(m), 32, optionType, &got));
    QCOMPARE(got, mac);

    // With bytes after the option as well
    got = 0;
    QVERIFY(ndpLinkLayerOption(u(m), m.size(), optionType, &got));
    QCOMPARE(got, mac);
}

void TestNetInput::ndpOptionCut_data()
{
    QTest::addColumn<int>("len");

    for (int len = 0; len < 32; len++)
        QTest::newRow(qPrintable(QString::number(len))) << len;
}

void TestNetInput::ndpOptionCut()
{
    QFETCH(int, len);
    const QByteArray m = ndpMessage(136, 2, 1, 0x001122334455ULL);
    quint64 mac = 0;

    // The bytes after 'len' hold a valid option: it must not be read
    QVERIFY(!ndpLinkLayerOption(u(m), len, 2, &mac));
}

void TestNetInput::ndpOptionWrongType()
{
    const QByteArray m = ndpMessage(135, 2, 1, 0x001122334455ULL);
    quint64 mac = 0;

    // Target link-layer option present, source one asked
    QVERIFY(!ndpLinkLayerOption(u(m), m.size(), 1, &mac));

    const QByteArray n = ndpMessage(136, 1, 1, 0x001122334455ULL);
    QVERIFY(!ndpLinkLayerOption(u(n), n.size(), 2, &mac));
}

void TestNetInput::ndpOptionWrongLength()
{
    quint64 mac = 0;

    for (quint8 optLen : {quint8(0), quint8(2), quint8(255)}) {
        const QByteArray m = ndpMessage(136, 2, optLen, 0x001122334455ULL);
        QVERIFY(!ndpLinkLayerOption(u(m), m.size(), 2, &mac));
    }
}

// ---------------------------------------------------------------- all

void TestNetInput::negativeLength()
{
    const QByteArray f = ethFrame({1}, 0x0800);
    const QByteArray a = arpPacket(1, 18);
    QByteArray e = icmpEcho(8, 0);
    const QByteArray eOrig = e;
    const QByteArray n = ndpMessage(136, 2, 1, 0x001122334455ULL);
    EthVlanTags tags;
    ArpIp4 arp;
    quint64 mac = 0;

    for (int len : {-1, -100, INT_MIN}) {
        QVERIFY(!parseEthVlanTags(u(f), len, isTpid, &tags));
        QVERIFY(!parseArpIp4(u(a), len, &arp));
        QVERIFY(!::icmpEchoToReply(u(e), len, 8, 0));
        QCOMPARE(e, eOrig);
        QVERIFY(!ndpLinkLayerOption(u(n), len, 2, &mac));
    }
}

QTEST_APPLESS_MAIN(TestNetInput)
#include "tst_netinput.moc"
