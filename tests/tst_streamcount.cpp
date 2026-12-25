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

// Packet counts and rates of a stream (common/streambase.cpp): the average
// rate with 0 packets per burst, frameCount() in 64 bits, and the variable
// counts above 2^31 packets.
#include "abstractprotocol.h"
#include "ip4.pb.h"
#include "payload.pb.h"
#include "protocolmanager.h"
#include "protocollistiterator.h"
#include "streambase.h"
#include "udp.pb.h"

#include <QtTest>

#include <climits>
#include <cmath>
#include <memory>

extern ProtocolManager *OstProtocolManager;

class TestStreamCount : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();

    void averageRateBursts();
    void averageRateZeroBurstSize();
    void averageRatePackets();

    void frameCount_data();
    void frameCount();
    void frameSizeVariableCountAboveIntMax();
    void randomPayloadVariableCount_data();
    void randomPayloadVariableCount();
    void frameVariableCountSaturates();

    void lcmCount_data();
    void lcmCount();
    void appendVariableFieldUncached();
    void variableFieldCountSaturates();
    void ip4CountSaturates();

    void payloadVariableCountOfUdp();
    void payloadVariableCountFixed();
    void streamCountUnchanged();

    void frameIsBuiltWithoutLogging();
};

// Makes the payload of the stream (the default one) use the Random pattern
static void setRandomPayload(StreamBase &stream)
{
    OstProto::Stream proto;
    stream.protoDataCopyInto(proto);

    bool found = false;
    for (int i = 0; i < proto.protocol_size(); i++) {
        OstProto::Protocol *p = proto.mutable_protocol(i);
        if (p->protocol_id().id() != OstProto::Protocol::kPayloadFieldNumber)
            continue;
        p->MutableExtension(OstProto::payload)
            ->set_pattern_mode(OstProto::Payload::e_dp_random);
        found = true;
    }
    QVERIFY(found);

    stream.protoDataCopyFrom(proto);
}

void TestStreamCount::initTestCase()
{
    OstProtocolManager = new ProtocolManager();
}

void TestStreamCount::averageRateBursts()
{
    StreamBase stream;
    stream.setSendUnit(StreamBase::e_su_bursts);
    stream.setBurstSize(10);

    QVERIFY(stream.setAveragePacketRate(100));

    QCOMPARE(stream.burstRate(), 10.0);
    QCOMPARE(stream.averagePacketRate(), 100.0);
}

void TestStreamCount::averageRateZeroBurstSize()
{
    StreamBase stream;
    stream.setSendUnit(StreamBase::e_su_bursts);
    stream.setBurstSize(0);
    stream.setBurstRate(7);

    QVERIFY(!stream.setAveragePacketRate(100));

    QCOMPARE(stream.burstRate(), 7.0);
    QVERIFY(std::isfinite(stream.burstRate()));
    QCOMPARE(stream.averagePacketRate(), 0.0);
}

void TestStreamCount::averageRatePackets()
{
    StreamBase stream;
    stream.setSendUnit(StreamBase::e_su_packets);

    QVERIFY(stream.setAveragePacketRate(250));

    QCOMPARE(stream.packetRate(), 250.0);
}

void TestStreamCount::frameCount_data()
{
    QTest::addColumn<int>("unit");
    QTest::addColumn<quint32>("numPackets");
    QTest::addColumn<quint32>("numBursts");
    QTest::addColumn<quint32>("burstSize");
    QTest::addColumn<quint64>("expected");

    QTest::newRow("packets 2^32-1")
        << int(StreamBase::e_su_packets) << quint32(4294967295) << quint32(1)
        << quint32(1) << quint64(4294967295ULL);
    QTest::newRow("bursts 10^10")
        << int(StreamBase::e_su_bursts) << quint32(1) << quint32(100000)
        << quint32(100000) << quint64(10000000000ULL);
    QTest::newRow("bursts (2^32-1)^2")
        << int(StreamBase::e_su_bursts) << quint32(1) << quint32(4294967295)
        << quint32(4294967295) << quint64(18446744065119617025ULL);
    QTest::newRow("bursts of 0 packets")
        << int(StreamBase::e_su_bursts) << quint32(1) << quint32(5)
        << quint32(0) << quint64(0);
}

void TestStreamCount::frameCount()
{
    QFETCH(int, unit);
    QFETCH(quint32, numPackets);
    QFETCH(quint32, numBursts);
    QFETCH(quint32, burstSize);
    QFETCH(quint64, expected);

    StreamBase stream;
    stream.setSendUnit(StreamBase::SendUnit(unit));
    stream.setNumPackets(numPackets);
    stream.setNumBursts(numBursts);
    stream.setBurstSize(burstSize);

    const quint64 count = stream.frameCount();

    QCOMPARE(count, expected);
}

void TestStreamCount::frameSizeVariableCountAboveIntMax()
{
    StreamBase stream;
    stream.setLenMode(StreamBase::e_fl_inc);
    stream.setFrameLenMin(64);
    stream.setFrameLenMax(1518);
    stream.setSendUnit(StreamBase::e_su_packets);
    stream.setNumPackets(3000000000u);

    QCOMPARE(stream.frameSizeVariableCount(), 1455);
}

void TestStreamCount::randomPayloadVariableCount_data()
{
    QTest::addColumn<quint32>("numPackets");
    QTest::addColumn<int>("expected");

    QTest::newRow("1000 packets") << quint32(1000) << 1000;
    QTest::newRow("3 000 000 000 packets saturates")
        << quint32(3000000000u) << 2147483647;
}

void TestStreamCount::randomPayloadVariableCount()
{
    QFETCH(quint32, numPackets);
    QFETCH(int, expected);

    StreamBase stream;
    stream.setSendUnit(StreamBase::e_su_packets);
    stream.setNumPackets(numPackets);
    setRandomPayload(stream);

    QCOMPARE(stream.frameVariableCount(), expected);
}

void TestStreamCount::frameVariableCountSaturates()
{
    StreamBase stream;
    stream.setSendUnit(StreamBase::e_su_packets);
    stream.setNumPackets(2147483647u);
    stream.setLenMode(StreamBase::e_fl_inc);
    stream.setFrameLenMin(64);
    stream.setFrameLenMax(65);
    setRandomPayload(stream);

    // lcm(2147483647, 2) is 4294967294
    QCOMPARE(stream.frameVariableCount(), 2147483647);
}

void TestStreamCount::lcmCount_data()
{
    QTest::addColumn<qint64>("u");
    QTest::addColumn<qint64>("v");
    QTest::addColumn<int>("expected");

    QTest::newRow("0, 0") << qint64(0) << qint64(0) << 1;
    QTest::newRow("-1, 5") << qint64(-1) << qint64(5) << 5;
    QTest::newRow("0, 5") << qint64(0) << qint64(5) << 5;
    QTest::newRow("4, 6") << qint64(4) << qint64(6) << 12;
    QTest::newRow("INT_MAX, 1") << qint64(2147483647) << qint64(1)
                                << 2147483647;
    QTest::newRow("65536, 65537") << qint64(65536) << qint64(65537) << INT_MAX;
    QTest::newRow("INT_MAX, 2") << qint64(2147483647) << qint64(2) << INT_MAX;
    QTest::newRow("2^32-1, 2^32-1") << qint64(4294967295LL)
                                    << qint64(4294967295LL) << INT_MAX;
    QTest::newRow("LLONG_MAX, 3") << qint64(LLONG_MAX) << qint64(3) << INT_MAX;
    QTest::newRow("LLONG_MAX, LLONG_MAX")
        << qint64(LLONG_MAX) << qint64(LLONG_MAX) << INT_MAX;
}

void TestStreamCount::lcmCount()
{
    QFETCH(qint64, u);
    QFETCH(qint64, v);
    QFETCH(int, expected);

    QCOMPARE(AbstractProtocol::lcmCount(u, v), expected);
}

void TestStreamCount::appendVariableFieldUncached()
{
    StreamBase stream;
    std::unique_ptr<AbstractProtocol> proto(OstProtocolManager->createProtocol(
        OstProto::Protocol::kEth2FieldNumber, &stream));
    QVERIFY(proto);

    OstProto::VariableField vf;
    vf.set_count(3);
    proto->appendVariableField(vf);

    // The cache was not calculated yet: appending must not combine its "not
    // calculated" value with the new count
    QCOMPARE(proto->protocolFrameVariableCount(), 3);
}

void TestStreamCount::variableFieldCountSaturates()
{
    StreamBase stream;
    // Eth2 does not reimplement protocolFrameVariableCount(): the count comes
    // from the base class
    std::unique_ptr<AbstractProtocol> proto(OstProtocolManager->createProtocol(
        OstProto::Protocol::kEth2FieldNumber, &stream));
    QVERIFY(proto);

    QCOMPARE(proto->protocolFrameVariableCount(), 1);   // now cached

    OstProto::VariableField vf;
    vf.set_count(65536);
    proto->appendVariableField(vf);
    vf.set_count(65537);
    proto->appendVariableField(vf);

    // lcm(65536, 65537) is 4295032832
    QCOMPARE(proto->protocolFrameVariableCount(), INT_MAX);

    // removeVariableField() recalculates the count from the fields left
    vf.set_count(3);
    proto->appendVariableField(vf);
    proto->removeVariableField(2);
    QCOMPARE(proto->protocolFrameVariableCount(), INT_MAX);
}

void TestStreamCount::ip4CountSaturates()
{
    StreamBase stream;
    OstProto::Stream proto;
    stream.protoDataCopyInto(proto);

    OstProto::Protocol *p = proto.add_protocol();
    p->mutable_protocol_id()->set_id(OstProto::Protocol::kIp4FieldNumber);
    OstProto::Ip4 *ip4 = p->MutableExtension(OstProto::ip4);
    ip4->set_src_ip_mode(OstProto::Ip4::e_im_inc_host);
    ip4->set_src_ip_count(65536);
    ip4->set_dst_ip_mode(OstProto::Ip4::e_im_inc_host);
    ip4->set_dst_ip_count(65537);
    stream.protoDataCopyFrom(proto);

    std::unique_ptr<AbstractProtocol> ip4Proto(OstProtocolManager->createProtocol(
        OstProto::Protocol::kIp4FieldNumber, &stream));
    QVERIFY(ip4Proto);
    ip4Proto->protoDataCopyFrom(*p);

    // lcm(65536, 65537) is 4295032832
    QCOMPARE(ip4Proto->protocolFrameVariableCount(), INT_MAX);
    QCOMPARE(stream.frameVariableCount(), INT_MAX);
}

enum class PayloadPattern { Random, Fixed };
enum class UdpFields { Computed, SetByHand };

// Makes 'stream' a Mac/Eth2/IPv4/UDP/Payload stream of 7 packets, with the
// payload pattern given. With UdpFields::SetByHand the UDP length and checksum
// are fixed values.
static void makeUdpStream(StreamBase &stream, PayloadPattern pattern,
                          UdpFields udpFields)
{
    const bool fixedUdp = udpFields == UdpFields::SetByHand;
    const bool randomPayload = pattern == PayloadPattern::Random;

    OstProto::Stream proto;
    stream.protoDataCopyInto(proto);
    proto.clear_protocol();

    const int ids[] = {OstProto::Protocol::kMacFieldNumber,
                       OstProto::Protocol::kEth2FieldNumber,
                       OstProto::Protocol::kIp4FieldNumber,
                       OstProto::Protocol::kUdpFieldNumber,
                       OstProto::Protocol::kPayloadFieldNumber};
    for (int id : ids) {
        OstProto::Protocol *p = proto.add_protocol();
        p->mutable_protocol_id()->set_id(id);
        if (id == OstProto::Protocol::kUdpFieldNumber) {
            OstProto::Udp *udp = p->MutableExtension(OstProto::udp);
            udp->set_is_override_totlen(fixedUdp);
            udp->set_is_override_cksum(fixedUdp);
        } else if (id == OstProto::Protocol::kPayloadFieldNumber) {
            p->MutableExtension(OstProto::payload)->set_pattern_mode(
                randomPayload ? OstProto::Payload::e_dp_random
                              : OstProto::Payload::e_dp_fixed_word);
        }
    }
    stream.protoDataCopyFrom(proto);
    stream.setSendUnit(StreamBase::e_su_packets);
    stream.setNumPackets(7);
}

// The UDP protocol of the stream (owned by the stream)
static AbstractProtocol *udpOf(const StreamBase &stream)
{
    ProtocolListIterator *iter = stream.createProtocolListIterator();
    AbstractProtocol *udp = nullptr;

    while (iter->hasNext()) {
        AbstractProtocol *p = iter->next();
        if (p->protocolNumber() == OstProto::Protocol::kUdpFieldNumber)
            udp = p;
    }
    delete iter;
    return udp;
}

void TestStreamCount::payloadVariableCountOfUdp()
{
    {
        StreamBase stream;
        makeUdpStream(stream, PayloadPattern::Random, UdpFields::Computed);
        AbstractProtocol *udp = udpOf(stream);
        QVERIFY(udp);

        QCOMPARE(udp->protocolFramePayloadVariableCount(), 7);
        QCOMPARE(udp->protocolFrameVariableCount(), 7);
    }
    {
        // Length and checksum set by hand: nothing depends on the payload
        StreamBase stream;
        makeUdpStream(stream, PayloadPattern::Random, UdpFields::SetByHand);
        AbstractProtocol *udp = udpOf(stream);
        QVERIFY(udp);

        QCOMPARE(udp->protocolFrameVariableCount(), 1);
    }
}

void TestStreamCount::payloadVariableCountFixed()
{
    StreamBase stream;
    makeUdpStream(stream, PayloadPattern::Fixed, UdpFields::Computed);
    stream.setLenMode(StreamBase::e_fl_fixed);
    AbstractProtocol *udp = udpOf(stream);
    QVERIFY(udp);

    QCOMPARE(udp->protocolFramePayloadVariableCount(), 1);
}

void TestStreamCount::streamCountUnchanged()
{
    StreamBase stream;
    makeUdpStream(stream, PayloadPattern::Random, UdpFields::Computed);

    QCOMPARE(stream.frameVariableCount(), 7);
}

static int messages = 0;

// A log that nobody reads is formatted all the same: it took nine tenths of
// the time of a frame
void TestStreamCount::frameIsBuiltWithoutLogging()
{
    StreamBase stream;
    makeUdpStream(stream, PayloadPattern::Random, UdpFields::Computed);
    uchar buf[2048];

    messages = 0;
    const auto previous = qInstallMessageHandler(
        [](QtMsgType, const QMessageLogContext &, const QString &) {
            messages++;
        });
    const int len = stream.frameValue(buf, sizeof(buf), 0);
    qInstallMessageHandler(previous);

    QCOMPARE(len, 60);
    QCOMPARE(messages, 0);
}

QTEST_GUILESS_MAIN(TestStreamCount)
#include "tst_streamcount.moc"
