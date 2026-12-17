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

// The comparison of "Do a diff after import" (common/capture/framediff.*): the
// captured bytes of a file against the frames of the imported streams. The
// fixtures are generated here or taken from the corpus.
#include "capture/captureimport.h"
#include "capture/framediff.h"
#include "capture/packetsource.h"
#include "hexdump.pb.h"
#include "pcapfileformat.h"
#include "protocolmanager.h"

#include <QDir>
#include <QTemporaryDir>
#include <QtTest>

#ifndef OST_CORPUS_DIR
#error "OST_CORPUS_DIR must name tests/corpus"
#endif

extern ProtocolManager *OstProtocolManager;

using namespace OstCapture;

namespace {

QString corpusPath(const QString &name)
{
    return QDir(QStringLiteral(OST_CORPUS_DIR)).filePath(name);
}

QByteArray u32le(quint32 v)
{
    QByteArray b(4, '\0');
    for (int i = 0; i < 4; i++)
        b[i] = char((v >> (8 * i)) & 0xff);
    return b;
}

// A little endian, microsecond Ethernet PCAP of `count` packets of 60 bytes;
// every byte of packet i is i + fill
QByteArray pcapBytes(int count, int fill)
{
    QByteArray out;
    out += u32le(0xa1b2c3d4);
    out += QByteArray::fromHex("02000400");
    out += u32le(0) + u32le(0) + u32le(65535) + u32le(1);
    for (int i = 0; i < count; i++) {
        out += u32le(quint32(i)) + u32le(0) + u32le(60) + u32le(60);
        out += QByteArray(60, char((i + fill) & 0xff));
    }
    return out;
}

} // namespace

class TestFrameDiff : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();

    void identicalFramesHaveNoDiff();
    void changedByteIsReported();
    void missingStreamIsReported();
    void extraStreamIsReported();
    void detailsAreBounded();
    void importedFrameMatchesSave();
    void readErrorStopsComparison();

private:
    // The streams importCapture() makes of the capture `path`
    OstProto::StreamConfigList streamsOf(const QString &path);
    // The hex dump of the first protocol of stream `index` of `streams`
    static std::string *content(OstProto::StreamConfigList &streams, int index);
    QString writeFile(const QString &name, const QByteArray &bytes);

    QTemporaryDir dir_;
};

void TestFrameDiff::initTestCase()
{
    QVERIFY(dir_.isValid());
    OstProtocolManager = new ProtocolManager();
}

OstProto::StreamConfigList TestFrameDiff::streamsOf(const QString &path)
{
    OstProto::StreamConfigList streams;
    QString error;
    const bool ok = importCapture(path, OpenOptions(), streams, error, nullptr,
                                  [](int) {});
    if (!ok)
        qFatal("cannot import %s: %s", qPrintable(path), qPrintable(error));
    return streams;
}

std::string *TestFrameDiff::content(OstProto::StreamConfigList &streams,
                                    int index)
{
    return streams.mutable_stream(index)
        ->mutable_protocol(0)
        ->MutableExtension(OstProto::hexDump)
        ->mutable_content();
}

QString TestFrameDiff::writeFile(const QString &name, const QByteArray &bytes)
{
    const QString path = dir_.filePath(name);
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly) || f.write(bytes) != bytes.size())
        qFatal("cannot write %s", qPrintable(path));
    return path;
}

void TestFrameDiff::identicalFramesHaveNoDiff()
{
    const QString path = corpusPath("pcap-le-usec.pcap");
    const OstProto::StreamConfigList streams = streamsOf(path);

    RustPacketSource source;
    QString error;
    QVERIFY2(source.open(path, OpenOptions(), error), qPrintable(error));

    const FrameDiff diff = compareFrames(source, streams);
    QCOMPARE(diff.compared, 3);
    QCOMPARE(diff.differing, 0);
    QVERIFY2(diff.details.isEmpty(), qPrintable(diff.details));
}

void TestFrameDiff::changedByteIsReported()
{
    const QString path = corpusPath("pcap-le-usec.pcap");
    OstProto::StreamConfigList streams = streamsOf(path);
    std::string *bytes = content(streams, 1);
    QVERIFY(bytes->size() > 10);
    (*bytes)[10] = char((*bytes)[10] ^ 0x55);

    RustPacketSource source;
    QString error;
    QVERIFY2(source.open(path, OpenOptions(), error), qPrintable(error));

    const FrameDiff diff = compareFrames(source, streams);
    QCOMPARE(diff.compared, 3);
    QCOMPARE(diff.differing, 1);
    QVERIFY2(diff.details.contains("packet 2"), qPrintable(diff.details));
    QVERIFY2(diff.details.contains("offset 10"), qPrintable(diff.details));
}

void TestFrameDiff::missingStreamIsReported()
{
    const QString path = corpusPath("pcap-le-usec.pcap");
    OstProto::StreamConfigList streams = streamsOf(path);
    streams.mutable_stream()->RemoveLast();
    QCOMPARE(streams.stream_size(), 2);

    RustPacketSource source;
    QString error;
    QVERIFY2(source.open(path, OpenOptions(), error), qPrintable(error));

    const FrameDiff diff = compareFrames(source, streams);
    QCOMPARE(diff.compared, 2);
    QCOMPARE(diff.differing, 1);
    QVERIFY2(diff.details.contains("packet 3"), qPrintable(diff.details));
    QVERIFY2(diff.details.contains("in the capture, not imported"),
             qPrintable(diff.details));
}

void TestFrameDiff::extraStreamIsReported()
{
    const QString path = corpusPath("pcap-le-usec.pcap");
    OstProto::StreamConfigList streams = streamsOf(path);
    streams.add_stream()->CopyFrom(streams.stream(2));
    QCOMPARE(streams.stream_size(), 4);

    RustPacketSource source;
    QString error;
    QVERIFY2(source.open(path, OpenOptions(), error), qPrintable(error));

    const FrameDiff diff = compareFrames(source, streams);
    QCOMPARE(diff.compared, 3);
    QCOMPARE(diff.differing, 1);
    const QString last = diff.details.split('\n').last();
    QVERIFY2(last.contains("packet 4"), qPrintable(diff.details));
    QVERIFY2(last.contains("imported, not in the capture"),
             qPrintable(diff.details));
}

// Every one of 3000 packets differs: the report lists 50 of them and says how
// many more, each line within 300 characters
void TestFrameDiff::detailsAreBounded()
{
    const int count = 3000;
    const QString imported = writeFile("imported.pcap", pcapBytes(count, 0));
    const QString original = writeFile("original.pcap", pcapBytes(count, 1));
    const OstProto::StreamConfigList streams = streamsOf(imported);
    QCOMPARE(streams.stream_size(), count);

    RustPacketSource source;
    QString error;
    QVERIFY2(source.open(original, OpenOptions(), error), qPrintable(error));

    const FrameDiff diff = compareFrames(source, streams);
    QCOMPARE(diff.compared, count);
    QCOMPARE(diff.differing, count);
    const QStringList lines = diff.details.split('\n');
    QVERIFY2(lines.size() <= 51, qPrintable(QString::number(lines.size())));
    QVERIFY(lines.size() > 1);
    for (const QString &line : lines)
        QVERIFY2(line.size() <= 300, qPrintable(line));
}

// save() writes importedFrame() of every stream: the PCAP it makes has the
// bytes of the packets that were imported
void TestFrameDiff::importedFrameMatchesSave()
{
    const OstProto::StreamConfigList streams =
        streamsOf(corpusPath("pcap-le-usec.pcap"));
    QCOMPARE(streams.stream_size(), 3);

    const QString saved = dir_.filePath("saved.pcap");
    PcapFileFormat fmt;
    QString error;
    QVERIFY2(fmt.save(streams, saved, error), qPrintable(error));

    RustPacketSource source;
    QVERIFY2(source.open(saved, OpenOptions(), error), qPrintable(error));
    for (int i = 0; i < streams.stream_size(); i++) {
        QByteArray packet;
        QVERIFY2(source.next(packet), qPrintable(source.error()));
        QVERIFY(!packet.isEmpty());
        QCOMPARE(importedFrame(streams.stream(i)), packet);
    }
    QByteArray extra;
    QVERIFY(!source.next(extra));
    QVERIFY2(source.error().isEmpty(), qPrintable(source.error()));
}

// The capture ends in a truncated packet: the comparison stops there and the
// error is the source's
void TestFrameDiff::readErrorStopsComparison()
{
    const OstProto::StreamConfigList streams =
        streamsOf(corpusPath("pcap-le-usec.pcap"));

    RustPacketSource source;
    QString error;
    QVERIFY2(source.open(corpusPath("pcap-trunc-packet-data.pcap"),
                         OpenOptions(), error),
             qPrintable(error));

    const FrameDiff diff = compareFrames(source, streams);
    QVERIFY(!source.error().isEmpty());
    QVERIFY(diff.compared <= streams.stream_size());
}

QTEST_GUILESS_MAIN(TestFrameDiff)
#include "tst_framediff.moc"
