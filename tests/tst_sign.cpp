// Sign protocol trailer parser (SignProtocol::packetGuid / packetTtagId) as
// used by drone's RX path: valid trailers give the same GUID and T-Tag as
// ever, and packets that are short, have no magic, have a forged TLV length
// or no End marker are rejected without reading outside the packet. The
// out-of-bounds cases put the packet at the end of a larger buffer whose
// leading "guard" bytes look like a valid signature to the unchecked parser.
// Also the sequence TLV (SignProtocol::packetSequence) and the trailer
// StreamBase writes with and without sequence numbers.
#include "sign.h"

#include "protocollistiterator.h"
#include "protocolmanager.h"
#include "streambase.h"

#include <google/protobuf/text_format.h>

#include <QtTest>

#include <memory>

extern ProtocolManager *OstProtocolManager;

namespace {

// Private constants kTypeLenEnd, kTypeLenGuid, kTypeLenTxPort of SignProtocol
// in sign.h; keep in sync
const quint8 kTypeLenEnd = 0x00;
const quint8 kTypeLenGuid = 0x61;
const quint8 kTypeLenTxPort = 0x24;
// Sequence TLV: what drone writes when it sends, and the mark StreamBase writes
const quint8 kTypeLenSeq = 0x85;
const quint8 kTypeLenSeqMark = 0x86;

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

// 60 bytes of payload + 00 | ab 12 34 56 tt | pp 24 | 12 34 56 61 | 00 22 |
// magic, where tt is 'type'
QByteArray sequencePacket(int type = kTypeLenSeq, int txPort = 0)
{
    QByteArray p = validPacket(txPort, false);
    p.insert(61, bytes({0xab, 0x12, 0x34, 0x56, type}));
    return p;
}

struct Sequence
{
    bool ok;
    uint guid = 0xdeadbeef;
    quint32 seq = 0xdeadbeef;
    quint8 job = 0x99;
    quint8 txPort = 0x99;
};

// packetSequence() of `packet` placed right after `guard` in one buffer
Sequence parseSequence(const QByteArray &guard, const QByteArray &packet)
{
    const QByteArray buf = guard + packet;
    Sequence r;
    r.ok = SignProtocol::packetSequence(
        reinterpret_cast<const uchar *>(buf.constData()) + guard.size(),
        int(packet.size()), &r.guid, &r.seq, &r.job, &r.txPort);
    return r;
}

// False, and nothing written
bool noSequence(const Sequence &r)
{
    return !r.ok && r.guid == 0xdeadbeef && r.seq == 0xdeadbeef
        && r.job == 0x99 && r.txPort == 0x99;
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
    void initTestCase() { OstProtocolManager = new ProtocolManager(); }
    void sequenceRoundTrip();
    void sequenceTxPort();
    void sequenceParseCost_data();
    void sequenceParseCost();
    void sequenceShortPackets_data();
    void sequenceShortPackets();
    void sequenceForgedLen_data();
    void sequenceForgedLen();
    void sequenceAbsentIsFalse();
    void oldParserSkipsSequence();
    void trailerBytes_data();
    void trailerBytes();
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

void TestSign::sequenceRoundTrip()
{
    const Sequence r = parseSequence(QByteArray(), sequencePacket());
    QVERIFY(r.ok);
    QCOMPARE(r.guid, 0x123456u);
    QCOMPARE(r.job, quint8(0xab));
    QCOMPARE(r.seq, quint32(0x123456));
    QCOMPARE(r.txPort, quint8(0));
}

void TestSign::sequenceTxPort()
{
    QCOMPARE(parseSequence(QByteArray(), sequencePacket(kTypeLenSeq, 3))
                 .txPort, quint8(3));

    // Without the TLV of the port: 0
    QByteArray packet = sequencePacket(kTypeLenSeq, 3);
    packet.remove(66, 2);
    const Sequence r = parseSequence(QByteArray(), packet);
    QVERIFY(r.ok);
    QCOMPARE(r.txPort, quint8(0));
    QCOMPARE(r.seq, quint32(0x123456));
}

// What drone adds per received packet to the parsing of the T-Tag:
// "tst_sign sequenceParseCost -median 5"
void TestSign::sequenceParseCost_data()
{
    QTest::addColumn<QByteArray>("packet");
    QTest::addColumn<bool>("numbered");
    QTest::newRow("numbered") << sequencePacket() << true;
    QTest::newRow("not numbered") << validPacket(0, false) << false;
}
void TestSign::sequenceParseCost()
{
    QFETCH(QByteArray, packet);
    QFETCH(bool, numbered);
    const uchar *data = reinterpret_cast<const uchar *>(packet.constData());
    uint guid = 0;
    quint32 seq = 0;
    quint8 job = 0;
    quint8 txPort = 0;
    bool ok = false;
    QBENCHMARK {
        ok = SignProtocol::packetSequence(data, int(packet.size()), &guid,
                                          &seq, &job, &txPort);
    }
    QCOMPARE(ok, numbered);
}

void TestSign::sequenceShortPackets_data()
{
    // The trailer is 18 bytes: End, sequence, port, GUID, T-Tag, magic
    QTest::addColumn<int>("k");
    for (int k = 0; k <= 18; k++)
        QTest::newRow(qPrintable(QString("len%1").arg(k))) << k;
}

void TestSign::sequenceShortPackets()
{
    QFETCH(int, k);
    const QByteArray P = sequencePacket();
    const Sequence r = parseSequence(P.left(P.size() - k), P.right(k));
    QCOMPARE(r.ok, k == 18);
    if (k < 18)
        QVERIFY(noSequence(r));
}

void TestSign::sequenceForgedLen_data()
{
    QTest::addColumn<QByteArray>("packet");
    const QByteArray guid = bytes({0x12, 0x34, 0x56, kTypeLenGuid});

    // The value of the sequence TLV would start before the packet
    QTest::newRow("value before the packet")
        << bytes({1, 2, 3, kTypeLenSeq}) + magicBytes();
    QTest::newRow("unknown type jumps out")
        << bytes({0xe5}) + magicBytes();
    QTest::newRow("no End")
        << bytes({1, 0, 0, 0, kTypeLenSeq}) + guid + magicBytes();
    QTest::newRow("no GUID")
        << bytes({kTypeLenEnd, 1, 0, 0, 0, kTypeLenSeq}) + magicBytes();
    QTest::newRow("no magic")
        << bytes({kTypeLenEnd, 1, 0, 0, 0, kTypeLenSeq}) + guid;
}

void TestSign::sequenceForgedLen()
{
    QFETCH(QByteArray, packet);
    // A guard that completes any of them
    const QByteArray guard = QByteArray(8, '\xaa')
        + bytes({kTypeLenEnd, 1, 2, 3, 4, kTypeLenSeq,
                 0x12, 0x34, 0x56, kTypeLenGuid});
    QVERIFY(noSequence(parseSequence(guard, packet)));
}

void TestSign::sequenceAbsentIsFalse()
{
    QVERIFY(noSequence(parseSequence(QByteArray(), validPacket(0, false))));
    QVERIFY(noSequence(parseSequence(QByteArray(), validPacket(0, true))));
    // The mark of a frame that drone did not send is not a sequence
    QVERIFY(noSequence(
        parseSequence(QByteArray(), sequencePacket(kTypeLenSeqMark))));
}

void TestSign::oldParserSkipsSequence()
{
    for (const int type : {int(kTypeLenSeq), int(kTypeLenSeqMark)}) {
        const Result with = parse(QByteArray(), sequencePacket(type));
        const Result without = parse(QByteArray(), validPacket(0, false));
        QCOMPARE(with.guidOk, without.guidOk);
        QCOMPARE(with.guid, without.guid);
        QCOMPARE(with.ttagOk, without.ttagOk);
        QCOMPARE(with.ttagId, without.ttagId);
        QCOMPARE(with.ttagGuid, without.ttagGuid);
    }
}

void TestSign::trailerBytes_data()
{
    QTest::addColumn<QString>("sign");
    QTest::addColumn<QByteArray>("trailer");
    QTest::addColumn<int>("fields");
    QTest::addColumn<bool>("payload"); // a payload before the signature

    const QByteArray portGuid =
        bytes({3, kTypeLenTxPort, 0x12, 0x34, 0x56, kTypeLenGuid, 0,
               SignProtocol::kTypeLenTtagPlaceholder});
    const QByteArray off = bytes({kTypeLenEnd}) + portGuid + magicBytes();

    const QByteArray on = bytes({kTypeLenEnd, 0, 0, 0, 0, kTypeLenSeqMark})
        + portGuid + magicBytes();

    QTest::newRow("today") << QString() << off << 5 << true;
    QTest::newRow("off") << "sequence_numbers: false" << off << 5 << true;
    // The headers and the 18 bytes are the 60 of the frame
    QTest::newRow("on") << "sequence_numbers: true" << on << 6 << false;
    QTest::newRow("on, with a payload")
        << "sequence_numbers: true" << on << 6 << true;
}

// An IPv4/UDP stream of 64 bytes
void TestSign::trailerBytes()
{
    QFETCH(QString, sign);
    QFETCH(QByteArray, trailer);
    QFETCH(int, fields);
    QFETCH(bool, payload);

    OstProto::Stream proto;
    QVERIFY(google::protobuf::TextFormat::MergeFromString(
        QString("stream_id { id: 1 } core { is_enabled: true frame_len: 64 } "
                "protocol { protocol_id { id: 100 } [OstProto.mac] { "
                "dst_mac: 1 dst_mac_mode: e_mm_fixed "
                "src_mac: 2 src_mac_mode: e_mm_fixed } } "
                "protocol { protocol_id { id: 200 } } "
                "protocol { protocol_id { id: 301 } } "
                "protocol { protocol_id { id: 401 } } "
                "%2"
                "protocol { protocol_id { id: 105 } [OstProto.sign] { "
                "stream_guid: 0x123456 %1 } }")
            .arg(sign, payload ? "protocol { protocol_id { id: 101 } } " : "")
            .toStdString(),
        &proto));
    StreamBase stream(3);
    stream.protoDataCopyFrom(proto);

    QByteArray frame(16384, '\0');
    frame.truncate(stream.frameValue(reinterpret_cast<uchar *>(frame.data()),
                                     int(frame.size()), 0));
    QCOMPARE(frame.size(), 60);
    QCOMPARE(frame.right(trailer.size()), trailer);

    std::unique_ptr<ProtocolListIterator> iter(
        stream.createProtocolListIterator());
    AbstractProtocol *protocol = nullptr;
    while (iter->hasNext())
        protocol = iter->next();
    QCOMPARE(protocol->protocolFrameSize(), int(trailer.size()));
    QCOMPARE(protocol->frameFieldCount(), fields);

    QVERIFY(noSequence(parseSequence(QByteArray(), frame)));
    uint guid = 0;
    QVERIFY(SignProtocol::packetGuid(
        reinterpret_cast<const uchar *>(frame.constData()), int(frame.size()),
        &guid));
    QCOMPARE(guid, 0x123456u);
}

QTEST_GUILESS_MAIN(TestSign)
#include "tst_sign.moc"
