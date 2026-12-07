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
#include "payload.pb.h"
#include "protocolmanager.h"
#include "streambase.h"

#include <QtTest>

#include <cmath>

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

QTEST_GUILESS_MAIN(TestStreamCount)
#include "tst_streamcount.moc"
