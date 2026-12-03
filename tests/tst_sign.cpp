// Sign protocol trailer parser (SignProtocol::packetGuid / packetTtagId) as
// used by drone's RX path: valid trailers give the same GUID and T-Tag as
// ever, and packets that are short, have no magic, have a forged TLV length
// or no End marker are rejected without reading outside the packet. The
// out-of-bounds cases put the packet at the end of a larger buffer whose
// leading "guard" bytes look like a valid signature to the unchecked parser.
#include "sign.h"

#include <QtTest>

namespace {

// Private constants kTypeLenEnd, kTypeLenGuid, kTypeLenTxPort of SignProtocol
// in sign.h; keep in sync
const quint8 kTypeLenEnd = 0x00;
const quint8 kTypeLenGuid = 0x61;
const quint8 kTypeLenTxPort = 0x24;

// A local copy: QCOMPARE binds a reference, and SignProtocol::kInvalidGuid is
// a static const that has no out-of-class definition
const uint kInvalidGuid = SignProtocol::kInvalidGuid;

QByteArray bytes(std::initializer_list<int> list)
{
    QByteArray ba;
    for (int b : list)
        ba.append(char(b));
    return ba;
}

QByteArray magicBytes()
{
    const quint32 m = SignProtocol::magic();
    return bytes({int(m >> 24), int((m >> 16) & 0xff), int((m >> 8) & 0xff),
                  int(m & 0xff)});
}

// 60 bytes of payload + 00 | pp 24 | 12 34 56 61 | tt 23 (or 00 22) | magic
QByteArray validPacket(int txPort, bool ttag)
{
    QByteArray p(60, '\x5a');
    p.append(char(kTypeLenEnd));
    p.append(char(txPort));
    p.append(char(kTypeLenTxPort));
    p.append(bytes({0x12, 0x34, 0x56, kTypeLenGuid}));
    if (ttag)
        p.append(bytes({7, SignProtocol::kTypeLenTtag}));
    else
        p.append(bytes({0, SignProtocol::kTypeLenTtagPlaceholder}));
    p.append(magicBytes());
    return p;
}

struct Result
{
    bool guidOk;
    uint guid;
    bool ttagOk;
    uint ttagId;
    uint ttagGuid;
};

// Runs both functions on `packet` placed right after `guard` in one buffer
Result parse(const QByteArray &guard, const QByteArray &packet)
{
    const QByteArray buf = guard + packet;
    const uchar *pkt =
        reinterpret_cast<const uchar *>(buf.constData()) + guard.size();
    Result r;
    r.guid = 0xdeadbeef;
    r.guidOk = SignProtocol::packetGuid(pkt, packet.size(), &r.guid);
    r.ttagId = 99;
    r.ttagGuid = 42;
    r.ttagOk = SignProtocol::packetTtagId(pkt, packet.size(), &r.ttagId,
                                          &r.ttagGuid);
    return r;
}

} // namespace

class TestSign : public QObject
{
    Q_OBJECT

private slots:
    void validGuidAndTtag();
    void txPortByte();
    void ttagPlaceholder();
    void noMagic();
    void shortPackets_data();
    void shortPackets();
    void forgedLenJumpsBeforePacket();
    void guidValueBeforePacket();
    void missingEnd();
    void endOnlyPacket();
    void ttagValueBeforePacket();
    void guidWithoutEnd();
};

void TestSign::validGuidAndTtag()
{
    Result r = parse(QByteArray(), validPacket(0, true));
    QVERIFY(r.guidOk);
    QCOMPARE(r.guid, 0x123456u);
    QVERIFY(r.ttagOk);
    QCOMPARE(r.ttagId, 7u);
    QCOMPARE(r.ttagGuid, 0x123456u);
}

void TestSign::txPortByte()
{
    Result r = parse(QByteArray(), validPacket(3, true));
    QVERIFY(r.ttagOk);
#ifdef Q_OS_WIN32
    QCOMPARE(r.ttagId, 0x0307u);
#else
    QCOMPARE(r.ttagId, 7u);
#endif
}

void TestSign::ttagPlaceholder()
{
    Result r = parse(QByteArray(), validPacket(0, false));
    QVERIFY(!r.ttagOk);
    QCOMPARE(r.ttagGuid, 0x123456u);
    QVERIFY(r.guidOk);
    QCOMPARE(r.guid, 0x123456u);
}

void TestSign::noMagic()
{
    Result r = parse(QByteArray(), QByteArray(60, '\x33'));
    QVERIFY(!r.guidOk);
    QVERIFY(!r.ttagOk);
    QCOMPARE(r.ttagGuid, kInvalidGuid);
}

void TestSign::shortPackets_data()
{
    QTest::addColumn<int>("k");
    for (int k = 0; k <= 4; k++)
        QTest::newRow(qPrintable(QString("len%1").arg(k))) << k;
}

void TestSign::shortPackets()
{
    QFETCH(int, k);
    // The rest of the valid packet is the guard before the short packet
    const QByteArray P = validPacket(0, true);
    const QByteArray guard = P.left(P.size() - k);
    const QByteArray packet = P.right(k);

    Result r = parse(guard, packet);
    QVERIFY2(!r.guidOk, qPrintable(QString("packetGuid, pktLen %1").arg(k)));
    QVERIFY2(!r.ttagOk, qPrintable(QString("packetTtagId, pktLen %1").arg(k)));
    QCOMPARE(r.ttagGuid, kInvalidGuid);
    QCOMPARE(r.ttagId, 0u);
}

void TestSign::forgedLenJumpsBeforePacket()
{
    // E5: Len 7, unknown type 5; the jump of 8 bytes lands in the guard
    QByteArray guard(16, '\xaa');
    guard[8] = char(kTypeLenGuid);
    guard[5] = 0x12;
    guard[6] = 0x34;
    guard[7] = 0x56;
    const QByteArray packet = bytes({0xe5}) + magicBytes();

    Result r = parse(guard, packet);
    QVERIFY(!r.guidOk);
    QVERIFY(!r.ttagOk);
    QCOMPARE(r.ttagGuid, kInvalidGuid);
}

void TestSign::guidValueBeforePacket()
{
    QByteArray guard(16, '\xaa');
    guard[14] = 0x12;
    guard[15] = 0x34;
    const QByteArray packet = bytes({0x56, kTypeLenGuid}) + magicBytes();

    Result r = parse(guard, packet);
    QVERIFY(!r.guidOk);
    QVERIFY(!r.ttagOk);
    QCOMPARE(r.ttagGuid, kInvalidGuid);
}

void TestSign::missingEnd()
{
    // No End: the walk leaves through the start of the packet
    const QByteArray guardEnd =
        bytes({0x12, 0x34, 0x56, kTypeLenGuid, kTypeLenEnd});
    {
        const QByteArray guard = QByteArray(8, '\xaa') + guardEnd;
        const QByteArray packet =
            bytes({0x01, kTypeLenTxPort, 0x07, SignProtocol::kTypeLenTtag})
            + magicBytes();
        Result r = parse(guard, packet);
        QVERIFY(!r.ttagOk);
        QCOMPARE(r.ttagGuid, kInvalidGuid);
        QVERIFY(!r.guidOk);
    }
    {
        // No End and no T-Tag either: the guard before the packet ends in a
        // GUID TLV, which the walk must not reach
        const QByteArray guard =
            QByteArray(8, '\xaa') + bytes({0x12, 0x34, 0x56, kTypeLenGuid});
        const QByteArray packet =
            bytes({0x01, kTypeLenTxPort, 0x01, kTypeLenTxPort})
            + magicBytes();
        Result r = parse(guard, packet);
        QVERIFY(!r.guidOk);
        QVERIFY(!r.ttagOk);
        QCOMPARE(r.ttagGuid, kInvalidGuid);
        QCOMPARE(r.ttagId, 0u);
    }
}

void TestSign::endOnlyPacket()
{
    // The smallest accepted packet: End + magic, no GUID and no T-Tag
    Result r = parse(QByteArray(16, '\xaa'),
                     bytes({kTypeLenEnd}) + magicBytes());
    QVERIFY(!r.guidOk);
    QVERIFY(!r.ttagOk);
    QCOMPARE(r.ttagGuid, kInvalidGuid);
    QCOMPARE(r.ttagId, 0u);
}

void TestSign::ttagValueBeforePacket()
{
    // The T-Tag value would be pkt[-1]: the guard ends in 00 07, so reading
    // it would give T-Tag 7 followed by an End
    QByteArray guard(14, '\xaa');
    guard.append(bytes({kTypeLenEnd, 0x07}));
    const QByteArray packet =
        bytes({SignProtocol::kTypeLenTtag}) + magicBytes();

    Result r = parse(guard, packet);
    QVERIFY(!r.ttagOk);
    QCOMPARE(r.ttagGuid, kInvalidGuid);
    QCOMPARE(r.ttagId, 0u);
    QVERIFY(!r.guidOk);
}

void TestSign::guidWithoutEnd()
{
    // A GUID TLV that is the whole trailer but has no End before it: both
    // functions must reject it (the guard ends in an End)
    const QByteArray guard = QByteArray(8, '\xaa') + bytes({kTypeLenEnd});
    const QByteArray packet =
        bytes({0x12, 0x34, 0x56, kTypeLenGuid}) + magicBytes();

    Result r = parse(guard, packet);
    QVERIFY(!r.guidOk);
    QVERIFY(!r.ttagOk);
    QCOMPARE(r.ttagGuid, kInvalidGuid);
}

QTEST_GUILESS_MAIN(TestSign)
#include "tst_sign.moc"
