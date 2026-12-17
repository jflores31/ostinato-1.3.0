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

// Saving streams as PCAP or PCAPNG (PcapFileFormat::save(), through the Rust
// writer): the bytes of the PCAP, the byte order, long frames and errors.
// The reference tests/corpus/export/streams-3.pcap was written by the save()
// of 1.3.0 (OST_CORPUS_WRITE_REFERENCES=1) before the Rust writer replaced it.
#include "capture/rustcapturereader.h"
#include "capture/rustcapturewriter.h"
#include "capture/streamlistdiff.h"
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

QByteArray readFile(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return QByteArray();
    return f.readAll();
}

// One HexDump stream: `len` bytes, the byte j being (j * 7 + k) & 0xff, the
// frame length with the FCS, one packet, `rate` packets per second if not 0
void addStream(OstProto::StreamConfigList &streams, int k, int len,
               double rate)
{
    OstProto::Stream *stream = streams.add_stream();
    OstProto::Protocol *proto = stream->add_protocol();
    OstProto::HexDump *hexDump = proto->MutableExtension(OstProto::hexDump);

    proto->mutable_protocol_id()->set_id(
        OstProto::Protocol::kHexDumpFieldNumber);
    QByteArray content(len, '\0');
    for (int j = 0; j < len; j++)
        content[j] = char((j * 7 + k) & 0xff);
    hexDump->set_content(content.constData(), size_t(len));
    hexDump->set_pad_until_end(false);

    stream->mutable_stream_id()->set_id(quint32(k));
    stream->mutable_core()->set_is_enabled(true);
    stream->mutable_core()->set_frame_len(quint32(len + 4));
    stream->mutable_control()->set_num_packets(1);
    if (rate > 0)
        stream->mutable_control()->set_packets_per_sec(rate);
}

// The three fixed streams of the reference: 60, 61 and 1514 bytes, 1000 and
// 2000 packets per second and no rate
OstProto::StreamConfigList threeStreams()
{
    OstProto::StreamConfigList streams;
    addStream(streams, 0, 60, 1000);
    addStream(streams, 1, 61, 2000);
    addStream(streams, 2, 1514, 0);
    return streams;
}

OstProto::StreamConfigList oneStream(int len)
{
    OstProto::StreamConfigList streams;
    addStream(streams, 0, len, 0);
    return streams;
}

} // namespace

class TestPcapExport : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();

    void pcapOutputIsUnchanged();
    void pcapByteOrderDoesNotDependOnLastImport();
    void pcapngRoundTrip();
    void exportToUnwritablePathFails();
    void exportEmptyStreamListIsValid();
    void longFrameIsNotCut_data();
    void longFrameIsNotCut();
    void failureClosesTheFile();
    void tooLongFrameFails();
    void saveFiltersOfferPcapng();
    void unpairedSurrogatePathFails();
    void saveTiming();

private:
    bool openCapture(const QString &path, OstProto::StreamConfigList &streams,
                     QString &error);
    // The snaplen the capture declares for its interface
    quint32 snapLenOf(const QString &path);

    QTemporaryDir dir_;
};

void TestPcapExport::initTestCase()
{
    QVERIFY(dir_.isValid());
    OstProtocolManager = new ProtocolManager();
}

bool TestPcapExport::openCapture(const QString &path,
                                 OstProto::StreamConfigList &streams,
                                 QString &error)
{
    PcapFileFormat fmt;
    fmt.setImportOptions({{"ViaPdml", false}, {"DoDiff", false}});
    return fmt.open(path, streams, error);
}

quint32 TestPcapExport::snapLenOf(const QString &path)
{
    RustCaptureReader reader;
    Error error;
    if (!reader.open(path, OpenOptions(), error))
        qFatal("cannot open %s: %s", qPrintable(path),
               qPrintable(error.message));
    const Batch batch = reader.nextBatch(1, 0);
    if (batch.newInterfaces.isEmpty())
        qFatal("%s has no interface", qPrintable(path));
    return batch.newInterfaces.first().snapLen;
}

// The first thing that ran, with the save() of 1.3.0: the reference
void TestPcapExport::pcapOutputIsUnchanged()
{
    const QString reference = corpusPath("export/streams-3.pcap");
    const QString out = dir_.filePath("streams-3.pcap");

    PcapFileFormat fmt;
    QString error;
    QVERIFY2(fmt.save(threeStreams(), out, error), qPrintable(error));
    const QByteArray bytes = readFile(out);
    QVERIFY(!bytes.isEmpty());

    if (qEnvironmentVariable("OST_CORPUS_WRITE_REFERENCES") == "1") {
        QVERIFY(QDir().mkpath(QFileInfo(reference).absolutePath()));
        QFile f(reference);
        QVERIFY2(f.open(QIODevice::WriteOnly), qPrintable(reference));
        QCOMPARE(f.write(bytes), qint64(bytes.size()));
        return;
    }

    const QByteArray expected = readFile(reference);
    QVERIFY2(!expected.isEmpty(), qPrintable(QStringLiteral(
        "%1 is missing: run with OST_CORPUS_WRITE_REFERENCES=1 to write it")
        .arg(reference)));
    QVERIFY(bytes == expected);
}

// The previous importer reads a big endian file as little endian from then on;
// a later save() with the same PcapFileFormat wrote little endian
void TestPcapExport::pcapByteOrderDoesNotDependOnLastImport()
{
    PcapFileFormat fmt;
    fmt.setImportOptions({{"ViaPdml", false}, {"DoDiff", false},
                          {"UseLegacyImporter", true}});
    OstProto::StreamConfigList imported;
    QString error;
    QVERIFY2(fmt.open(corpusPath("pcap-le-usec.pcap"), imported, error),
             qPrintable(error));
    QCOMPARE(imported.stream_size(), 3);

    const QString out = dir_.filePath("after-import.pcap");
    QVERIFY2(fmt.save(threeStreams(), out, error), qPrintable(error));
    const QByteArray expected = readFile(corpusPath("export/streams-3.pcap"));
    QVERIFY(!expected.isEmpty());
    QVERIFY(readFile(out) == expected);
}

void TestPcapExport::pcapngRoundTrip()
{
    PcapFileFormat fmt;
    QString error;
    const QString pcap = dir_.filePath("round.pcap");
    const QString pcapng = dir_.filePath("round.pcapng");
    QVERIFY2(fmt.save(threeStreams(), pcap, error), qPrintable(error));
    QVERIFY2(fmt.save(threeStreams(), pcapng, error), qPrintable(error));

    // a PCAPNG file starts with a Section Header Block
    QCOMPARE(readFile(pcapng).left(4), QByteArray::fromHex("0a0d0d0a"));

    OstProto::StreamConfigList fromPcap, fromPcapng;
    QVERIFY2(openCapture(pcap, fromPcap, error), qPrintable(error));
    QVERIFY2(openCapture(pcapng, fromPcapng, error), qPrintable(error));
    QCOMPARE(fromPcap.stream_size(), 3);
    QCOMPARE(fromPcapng.stream_size(), 3);
    const StreamListDiff diff = compareStreamLists(fromPcapng, fromPcap);
    QCOMPARE(diff.differing, 0);
    QCOMPARE(diff.compared, 3);
}

void TestPcapExport::exportToUnwritablePathFails()
{
    PcapFileFormat fmt;
    QString error;
    const QString missing = dir_.filePath("no/such/folder/out.pcap");
    QVERIFY(!fmt.save(threeStreams(), missing, error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!QFileInfo::exists(missing));
}

void TestPcapExport::exportEmptyStreamListIsValid()
{
    for (const QString name : {"empty.pcap", "empty.pcapng"}) {
        PcapFileFormat fmt;
        QString error;
        const QString path = dir_.filePath(name);
        QVERIFY2(fmt.save(OstProto::StreamConfigList(), path, error),
                 qPrintable(error));
        OstProto::StreamConfigList streams;
        QVERIFY2(openCapture(path, streams, error), qPrintable(name + error));
        QCOMPARE(streams.stream_size(), 0);
    }
}

// M2: a frame above 65535 bytes was cut to 65535 without a word. The snaplen
// is 65535 up to a frame of 65535 bytes and 262144 above it
void TestPcapExport::longFrameIsNotCut_data()
{
    QTest::addColumn<int>("len");
    QTest::addColumn<quint32>("snapLen");
    QTest::newRow("65535") << 65535 << 65535u;
    QTest::newRow("65536") << 65536 << 262144u;
    QTest::newRow("70000") << 70000 << 262144u;
    QTest::newRow("262144") << 262144 << 262144u;
}

void TestPcapExport::longFrameIsNotCut()
{
    QFETCH(int, len);
    QFETCH(quint32, snapLen);
    for (const QString name : {"long.pcap", "long.pcapng"}) {
        PcapFileFormat fmt;
        QString error;
        const QString path = dir_.filePath(name);
        QVERIFY2(fmt.save(oneStream(len), path, error), qPrintable(error));

        OstProto::StreamConfigList streams;
        QVERIFY2(openCapture(path, streams, error), qPrintable(name + error));
        QCOMPARE(streams.stream_size(), 1);
        const std::string &content = streams.stream(0)
                                         .protocol(0)
                                         .GetExtension(OstProto::hexDump)
                                         .content();
        QCOMPARE(int(content.size()), len);
        QCOMPARE(snapLenOf(path), snapLen);
    }
}

// Any failure of the writer closes the file: it can be removed while the
// writer object is still alive (Windows does not remove an open file)
void TestPcapExport::failureClosesTheFile()
{
    const QString path = dir_.filePath("refused.pcap");
    RustCaptureWriter writer;
    Error error;
    QVERIFY2(writer.create(path, Format::Pcap, 100, error),
             qPrintable(error.message));
    // buffered here, refused when it is sent: more than the snaplen
    writer.write(0, 0, 200, QByteArray(200, 'x'), error);
    QVERIFY(!writer.finish(error));
    QCOMPARE(error.code, ErrorCode::InvalidExportPacket);
    QVERIFY(QFile::remove(path));

    // later calls repeat the error
    Error again;
    QVERIFY(!writer.write(0, 0, 60, QByteArray(60, 'x'), again));
    QCOMPARE(again.code, ErrorCode::InvalidExportPacket);
}

void TestPcapExport::tooLongFrameFails()
{
    const QString path = dir_.filePath("too-long.pcap");
    PcapFileFormat fmt;
    QString error;
    QVERIFY(!fmt.save(oneStream(262145), path, error));
    QVERIFY(error.contains("262145"));
    QVERIFY(!QFileInfo::exists(path));
}

void TestPcapExport::saveFiltersOfferPcapng()
{
    const QStringList filters =
        StreamFileFormat::supportedFileTypes(StreamFileFormat::kSaveFile);
    QVERIFY(filters.contains("PCAP (*.pcap)"));
    QVERIFY(filters.contains("PCAPNG (*.pcapng)"));
    QVERIFY(pcapFileFormat.isMyFileType("PCAPNG"));
}

// A name with a lone surrogate cannot be written in UTF-8 as it is: the
// writer refuses it and nothing is created
void TestPcapExport::unpairedSurrogatePathFails()
{
    QTemporaryDir own;
    QVERIFY(own.isValid());
    const QString path =
        own.filePath(QStringLiteral("lone") + QChar(0xd800)
                     + QStringLiteral(".pcap"));

    PcapFileFormat fmt;
    QString error;
    QVERIFY(!fmt.save(threeStreams(), path, error));
    QVERIFY(!error.isEmpty());
    QVERIFY(QDir(own.path()).isEmpty());
}

// Not a check: the time of save() for OST_EXPORT_TIMING_STREAMS streams of 60
// bytes (OST-114 compares it with the save() of 1.3.0)
void TestPcapExport::saveTiming()
{
    const int count = qEnvironmentVariableIntValue("OST_EXPORT_TIMING_STREAMS");
    if (count <= 0)
        QSKIP("set OST_EXPORT_TIMING_STREAMS to measure save()");

    OstProto::StreamConfigList streams;
    for (int i = 0; i < count; i++)
        addStream(streams, i, 60, 1000);

    PcapFileFormat fmt;
    QString error;
    for (int round = 0; round < 3; round++) {
        QElapsedTimer timer;
        timer.start();
        QVERIFY2(fmt.save(streams, dir_.filePath("timing.pcap"), error),
                 qPrintable(error));
        fprintf(stderr, "save() of %d streams: %lld ms\n", count,
                qint64(timer.elapsed()));
    }
}

QTEST_GUILESS_MAIN(TestPcapExport)
#include "tst_pcapexport.moc"
