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

// Frame length of a stream: a minimum above the maximum must not divide by
// zero or give a count below 1 (common/streambase.cpp), and the stream dialog
// refuses an out of range length or a minimum above the maximum
// (checkFrameLengthInput(), client/framelencheck.h).
#include "framelencheck.h"

#include "protocolmanager.h"
#include "streambase.h"

#include <QtTest>

extern ProtocolManager *OstProtocolManager;

Q_DECLARE_METATYPE(FrameLengthField)

class TestFrameLen : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();

    void incrementAndDecrementWrap();
    void minOneAboveMaxDoesNotDivide_data();
    void minOneAboveMaxDoesNotDivide();
    void minAboveMaxIsOneLength_data();
    void minAboveMaxIsOneLength();
    void validRangeCount();
    void countIsAtLeastOne();

    void lengthAboveQuint16Saturates_data();
    void lengthAboveQuint16Saturates();
    void rangeAboveQuint16StaysInRange_data();
    void rangeAboveQuint16StaysInRange();
    void frameValueOfLongFrameFillsBuffer_data();
    void frameValueOfLongFrameFillsBuffer();
    void frameLenAvgAboveQuint16();
    void unknownFindReplaceSizeWarns();

    void checkFrameLengthInput_data();
    void checkFrameLengthInput();
    void errorTexts();

    void fieldsEnabledPerMode_data();
    void fieldsEnabledPerMode();
};

// The proto fields are uint32 but the setters take quint16: set them through
// the proto
static void setLengths(StreamBase &stream, OstProto::StreamCore::FrameLengthMode mode,
        quint32 len, quint32 min, quint32 max)
{
    OstProto::Stream proto;
    proto.mutable_core()->set_len_mode(mode);
    proto.mutable_core()->set_frame_len(len);
    proto.mutable_core()->set_frame_len_min(min);
    proto.mutable_core()->set_frame_len_max(max);
    stream.protoDataCopyFrom(proto);
}

void TestFrameLen::initTestCase()
{
    OstProtocolManager = new ProtocolManager();
}

void TestFrameLen::incrementAndDecrementWrap()
{
    StreamBase inc;
    inc.setLenMode(StreamBase::e_fl_inc);
    inc.setFrameLenMin(64);
    inc.setFrameLenMax(66);
    QCOMPARE(inc.frameLen(0), quint16(64));
    QCOMPARE(inc.frameLen(1), quint16(65));
    QCOMPARE(inc.frameLen(2), quint16(66));
    QCOMPARE(inc.frameLen(3), quint16(64));

    StreamBase dec;
    dec.setLenMode(StreamBase::e_fl_dec);
    dec.setFrameLenMin(64);
    dec.setFrameLenMax(66);
    QCOMPARE(dec.frameLen(0), quint16(66));
    QCOMPARE(dec.frameLen(1), quint16(65));
    QCOMPARE(dec.frameLen(2), quint16(64));
    QCOMPARE(dec.frameLen(3), quint16(66));
}

void TestFrameLen::minOneAboveMaxDoesNotDivide_data()
{
    QTest::addColumn<int>("mode");
    QTest::newRow("increment") << int(StreamBase::e_fl_inc);
    QTest::newRow("decrement") << int(StreamBase::e_fl_dec);
    QTest::newRow("random") << int(StreamBase::e_fl_random);
}

// the divisor frameLenMax() - frameLenMin() + 1 is 0
void TestFrameLen::minOneAboveMaxDoesNotDivide()
{
    QFETCH(int, mode);
    StreamBase stream;
    stream.setLenMode(StreamBase::FrameLengthMode(mode));
    stream.setFrameLenMin(65);
    stream.setFrameLenMax(64);
    QCOMPARE(stream.frameLen(0), quint16(65));
    QCOMPARE(stream.frameLen(5), quint16(65));
}

void TestFrameLen::minAboveMaxIsOneLength_data()
{
    minOneAboveMaxDoesNotDivide_data();
}

void TestFrameLen::minAboveMaxIsOneLength()
{
    QFETCH(int, mode);
    StreamBase stream;
    stream.setLenMode(StreamBase::FrameLengthMode(mode));
    stream.setFrameLenMin(256);
    stream.setFrameLenMax(64);
    stream.setSendUnit(StreamBase::e_su_packets);
    stream.setNumPackets(10);
    for (int i = 0; i < 4; i++)
        QCOMPARE(stream.frameLen(i), quint16(256));
    QCOMPARE(stream.frameSizeVariableCount(), 1);
    QCOMPARE(stream.frameVariableCount(), 1);
    QCOMPARE(stream.frameLenAvg(), quint16(256));
}

void TestFrameLen::validRangeCount()
{
    StreamBase stream;
    stream.setLenMode(StreamBase::e_fl_inc);
    stream.setFrameLenMin(64);
    stream.setFrameLenMax(66);
    stream.setSendUnit(StreamBase::e_su_packets);
    stream.setNumPackets(10);
    QCOMPARE(stream.frameSizeVariableCount(), 3);
    stream.setNumPackets(2);
    QCOMPARE(stream.frameSizeVariableCount(), 2);
}

void TestFrameLen::countIsAtLeastOne()
{
    StreamBase stream;
    stream.setLenMode(StreamBase::e_fl_inc);
    stream.setFrameLenMin(64);
    stream.setFrameLenMax(66);
    stream.setSendUnit(StreamBase::e_su_packets);
    stream.setNumPackets(0);
    QCOMPARE(stream.frameSizeVariableCount(), 1);
}

void TestFrameLen::lengthAboveQuint16Saturates_data()
{
    QTest::addColumn<quint32>("len");
    QTest::addColumn<quint32>("min");
    QTest::addColumn<quint32>("max");
    QTest::addColumn<quint16>("expLen");
    QTest::addColumn<quint16>("expMin");
    QTest::addColumn<quint16>("expMax");

    QTest::newRow("fixed 70000")
        << 70000u << 0u << 0u << quint16(65535) << quint16(0) << quint16(0);
    QTest::newRow("fixed 65536")
        << 65536u << 0u << 0u << quint16(65535) << quint16(0) << quint16(0);
    QTest::newRow("fixed 65535")
        << 65535u << 0u << 0u << quint16(65535) << quint16(0) << quint16(0);
    QTest::newRow("fixed 16384")
        << 16384u << 0u << 0u << quint16(16384) << quint16(0) << quint16(0);
    QTest::newRow("min and max above")
        << 64u << 65536u << 70000u
        << quint16(64) << quint16(65535) << quint16(65535);
}

void TestFrameLen::lengthAboveQuint16Saturates()
{
    QFETCH(quint32, len);
    QFETCH(quint32, min);
    QFETCH(quint32, max);
    QFETCH(quint16, expLen);
    QFETCH(quint16, expMin);
    QFETCH(quint16, expMax);

    StreamBase stream;
    setLengths(stream, OstProto::StreamCore::e_fl_fixed, len, min, max);
    QCOMPARE(stream.frameLen(0), expLen);
    QCOMPARE(stream.frameLenMin(), expMin);
    QCOMPARE(stream.frameLenMax(), expMax);
}

void TestFrameLen::rangeAboveQuint16StaysInRange_data()
{
    minOneAboveMaxDoesNotDivide_data();
}

void TestFrameLen::rangeAboveQuint16StaysInRange()
{
    QFETCH(int, mode);
    StreamBase stream;
    setLengths(stream, OstProto::StreamCore::FrameLengthMode(mode),
            0, 65530, 70000);
    for (int i = 0; i < 20; i++) {
        QVERIFY2(stream.frameLen(i) >= 65530,
                qPrintable(QString::number(stream.frameLen(i))));
        QVERIFY2(stream.frameLen(i) <= 65535,
                qPrintable(QString::number(stream.frameLen(i))));
    }
}

void TestFrameLen::frameValueOfLongFrameFillsBuffer_data()
{
    QTest::addColumn<quint32>("len");
    QTest::newRow("70000") << 70000u;
    QTest::newRow("20000") << 20000u;
    QTest::newRow("65536") << 65536u;
}

void TestFrameLen::frameValueOfLongFrameFillsBuffer()
{
    QFETCH(quint32, len);
    StreamBase stream;
    setLengths(stream, OstProto::StreamCore::e_fl_fixed, len, 0, 0);
    QByteArray buf(16384, 0);
    QCOMPARE(stream.frameValue(reinterpret_cast<uchar *>(buf.data()),
                     buf.size(), 0), 16384);
}

void TestFrameLen::frameLenAvgAboveQuint16()
{
    StreamBase stream;
    setLengths(stream, OstProto::StreamCore::e_fl_random, 0, 70000, 80000);
    QCOMPARE(stream.frameLenAvg(), quint16(65535));
}

void TestFrameLen::unknownFindReplaceSizeWarns()
{
    StreamBase stream;
    QTest::ignoreMessage(QtWarningMsg,
            "Unknown find/replace field size 96 bits");
    QCOMPARE(stream.protocolFieldReplace(0, 0, 96, QVariant(), QVariant(),
                     QVariant(), QVariant()), 0);
}

void TestFrameLen::checkFrameLengthInput_data()
{
    QTest::addColumn<int>("mode");
    QTest::addColumn<QString>("len");
    QTest::addColumn<QString>("min");
    QTest::addColumn<QString>("max");
    QTest::addColumn<FrameLengthField>("field");

    const int fix = StreamBase::e_fl_fixed;
    const int inc = StreamBase::e_fl_inc;
    const int dec = StreamBase::e_fl_dec;
    const int rnd = StreamBase::e_fl_random;
    const int imix = StreamBase::e_fl_imix;
    using F = FrameLengthField;

    QTest::newRow("fixed ok") << fix << "128" << "" << "" << F::None;
    QTest::newRow("fixed too small") << fix << "10" << "" << "" << F::Length;
    QTest::newRow("fixed empty") << fix << "" << "" << "" << F::Length;
    QTest::newRow("fixed too big") << fix << "16385" << "" << "" << F::Length;
    QTest::newRow("fixed text") << fix << "abc" << "" << "" << F::Length;
    QTest::newRow("fixed lower limit") << fix << "64" << "" << "" << F::None;
    QTest::newRow("fixed upper limit") << fix << "16384" << "" << "" << F::None;
    QTest::newRow("fixed ignores min and max")
        << fix << "128" << "" << "" << F::None;
    QTest::newRow("inc ok, len ignored")
        << inc << "" << "64" << "1518" << F::None;
    QTest::newRow("inc min above max")
        << inc << "" << "1518" << "64" << F::Min;
    QTest::newRow("inc min too small")
        << inc << "" << "10" << "64" << F::Min;
    QTest::newRow("random max empty")
        << rnd << "" << "64" << "" << F::Max;
    QTest::newRow("random min equals max")
        << rnd << "" << "64" << "64" << F::None;
    QTest::newRow("dec max too big")
        << dec << "" << "64" << "20000" << F::Max;
    QTest::newRow("imix ignores everything")
        << imix << "" << "" << "" << F::None;
}

void TestFrameLen::checkFrameLengthInput()
{
    QFETCH(int, mode);
    QFETCH(QString, len);
    QFETCH(QString, min);
    QFETCH(QString, max);
    QFETCH(FrameLengthField, field);

    const FrameLengthCheck check =
        ::checkFrameLengthInput(mode, len, min, max, 64, 16384);
    QCOMPARE(int(check.field), int(field));
    QCOMPARE(check.error.isEmpty(), field == FrameLengthField::None);
}

void TestFrameLen::errorTexts()
{
    const FrameLengthCheck order = ::checkFrameLengthInput(
            StreamBase::e_fl_inc, "", "1518", "64", 64, 16384);
    QVERIFY(order.error.contains("1518"));
    QVERIFY(order.error.contains("64"));

    const FrameLengthCheck range = ::checkFrameLengthInput(
            StreamBase::e_fl_fixed, "10", "", "", 64, 16384);
    QVERIFY(range.error.contains("64"));
    QVERIFY(range.error.contains("16384"));
}

void TestFrameLen::fieldsEnabledPerMode_data()
{
    QTest::addColumn<int>("mode");
    QTest::addColumn<bool>("len");
    QTest::addColumn<bool>("min");
    QTest::addColumn<bool>("max");

    QTest::newRow("fixed") << int(StreamBase::e_fl_fixed)
        << true << false << false;
    QTest::newRow("increment") << int(StreamBase::e_fl_inc)
        << false << true << true;
    QTest::newRow("decrement") << int(StreamBase::e_fl_dec)
        << false << true << true;
    QTest::newRow("random") << int(StreamBase::e_fl_random)
        << false << true << true;
    QTest::newRow("imix") << int(StreamBase::e_fl_imix)
        << false << false << false;
    QTest::newRow("-1") << -1 << false << false << false;
    QTest::newRow("5") << 5 << false << false << false;
}

void TestFrameLen::fieldsEnabledPerMode()
{
    QFETCH(int, mode);
    QFETCH(bool, len);
    QFETCH(bool, min);
    QFETCH(bool, max);

    const FrameLengthFieldsEnabled e = frameLengthFieldsEnabled(mode);
    QCOMPARE(e.len, len);
    QCOMPARE(e.min, min);
    QCOMPARE(e.max, max);
}

QTEST_GUILESS_MAIN(TestFrameLen)
#include "tst_framelen.moc"
