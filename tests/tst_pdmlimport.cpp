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

// The PDML import (common/pdmlreader.*, PcapFileFormat::open()): the packet
// bytes come from a PacketSource, and tshark runs through runTshark(), which
// Cancel stops. The PDML files of tests/corpus/pdml were made by tshark (see
// the README there), so only the rows that run tshark need it; the others use
// faketshark, a program that sleeps, fails or fails after writing a PDML.
#include "capture/captureimport.h"
#include "capture/packetsource.h"
#include "corpusdump.h"
#include "ostprotolib.h"
#include "pcapfileformat.h"
#include "pdmlreader.h"
#include "protocolmanager.h"

#include <google/protobuf/text_format.h>

#include <QDir>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QtTest>

#ifndef OST_CORPUS_DIR
#error "OST_CORPUS_DIR must name tests/corpus"
#endif
#ifndef FAKE_TSHARK
#error "FAKE_TSHARK must name the faketshark program"
#endif

extern ProtocolManager *OstProtocolManager;

using namespace OstCapture;

namespace {

QString corpusPath(const QString &name)
{
    return QDir(QStringLiteral(OST_CORPUS_DIR)).filePath(name);
}

QString readText(const QString &path)
{
    QFile in(path);
    if (!in.open(QIODevice::ReadOnly))
        return QString();
    return QString::fromUtf8(in.readAll());
}

// The streams as text: what dumpImport() cannot show of a PDML stream (it sees
// the first protocol only as a hex dump)
QString streamsText(const OstProto::StreamConfigList &streams)
{
    std::string text;
    (void)google::protobuf::TextFormat::PrintToString(streams, &text);
    return QString::fromStdString(text);
}

// Compares `actual` with the file of tests/corpus/pdml, or writes it with
// OST_CORPUS_WRITE_REFERENCES=1
void checkReference(const QString &fileName, const QString &actual)
{
    const QString refPath = corpusPath("pdml/" + fileName);

    if (qEnvironmentVariable("OST_CORPUS_WRITE_REFERENCES") == "1") {
        QFile out(refPath);
        QVERIFY2(out.open(QIODevice::WriteOnly | QIODevice::Truncate),
                 qPrintable(refPath));
        const QByteArray bytes = actual.toUtf8();
        QCOMPARE(out.write(bytes), qint64(bytes.size()));
        out.close();
        qInfo("wrote %s", qPrintable(refPath));
        return;
    }

    QVERIFY2(QFile::exists(refPath),
             qPrintable(refPath + " is missing: run this test with "
                        "OST_CORPUS_WRITE_REFERENCES=1 to write it"));
    QCOMPARE(actual, readText(refPath));
}

// Reads the PDML of the corpus with the packets of `capture` (through a
// RustPacketSource). On failure, `error` has the text of the first problem.
bool importPdml(const QString &pdmlName, const QString &capture,
                OstProto::StreamConfigList &streams, QString &error)
{
    RustPacketSource source;
    if (!source.open(capture, OpenOptions(), error))
        return false;

    QFile pdml(corpusPath("pdml/" + pdmlName));
    if (!pdml.open(QIODevice::ReadOnly)) {
        error = QStringLiteral("cannot open ") + pdmlName;
        return false;
    }
    PdmlReader reader(&streams);
    const bool ok = reader.read(&pdml, &source);
    error = reader.errorString();
    return ok;
}

// The first error a RustPacketSource gives for `path`: opening it or reading
// all its packets
QString firstSourceError(const QString &path)
{
    RustPacketSource source;
    QString error;
    if (!source.open(path, OpenOptions(), error))
        return error;
    QByteArray data;
    while (source.next(data)) {
    }
    return source.error();
}

} // namespace

class TestPdmlImport : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanup();

    void legacyPdmlMatchesReference();
    void pdmlRustSourceMatchesLegacy();
    void pdmlGzipMatchesPlain();
    void pdmlMorePacketsThanCaptureFails();
    void sourceErrorFailsPdmlImport();
    void sourceErrorsMatchImportCapture_data();
    void sourceErrorsMatchImportCapture();
    void cancelStopsTshark_data();
    void cancelStopsTshark();
    void tsharkFailureIsReported_data();
    void tsharkFailureIsReported();
    void tsharkWarningKeepsPdml_data();
    void tsharkWarningKeepsPdml();
    void truncatedCaptureKeepsPdmlPackets_data();
    void truncatedCaptureKeepsPdmlPackets();
    void doDiffQuietWhenEqual_data();
    void doDiffQuietWhenEqual();
    void doDiffReportsChangedByte_data();
    void doDiffReportsChangedByte();
    void pdmlGapBeyondCapturedBytes_data();
    void pdmlGapBeyondCapturedBytes();

private:
    // A copy of a file of the corpus cut to its first `size` bytes
    QString truncatedCopy(const QString &name, qint64 size);

    QString tshark_;
    QTemporaryDir dir_;
};

void TestPdmlImport::initTestCase()
{
    QVERIFY(dir_.isValid());
    OstProtocolManager = new ProtocolManager();

    tshark_ = findTool("OST_TEST_TSHARK", "tshark",
                       "C:/Program Files/Wireshark");
    qInfo("tshark: %s", tshark_.isEmpty() ? "not found" : qPrintable(tshark_));
    cleanup();
}

// Every test starts with the real tshark and no gzip
void TestPdmlImport::cleanup()
{
    qunsetenv("FAKE_TSHARK_MODE");
    qunsetenv("FAKE_TSHARK_PDML");
    OstProtoLib::setExternalApplicationPaths(tshark_, QString());
}

QString TestPdmlImport::truncatedCopy(const QString &name, qint64 size)
{
    QFile in(corpusPath(name));
    if (!in.open(QIODevice::ReadOnly))
        qFatal("cannot read %s", qPrintable(in.fileName()));
    const QByteArray bytes = in.read(size);

    const QString path = dir_.filePath(QStringLiteral("cut-%1-%2").arg(size).arg(name));
    QFile out(path);
    if (!out.open(QIODevice::WriteOnly) || out.write(bytes) != bytes.size())
        qFatal("cannot write %s", qPrintable(path));
    return path;
}

// The reference was written by the code of the PDML import before
// PacketSource existed: the old path must still give exactly that
void TestPdmlImport::legacyPdmlMatchesReference()
{
    if (tshark_.isEmpty())
        QSKIP("tshark not found");

    PcapFileFormat fmt;
    fmt.setImportOptions({{"ViaPdml", true}, {"DoDiff", false},
                          {"UseLegacyImporter", true}});
    OstProto::StreamConfigList streams;
    QString error;
    const bool ok = fmt.open(corpusPath("pcap-le-usec.pcap"), streams, error);
    QVERIFY2(ok, qPrintable(error));

    checkReference("pcap-le-usec.pcap.txt", dumpImport(ok, error, streams));
    checkReference("pcap-le-usec.pcap.streams.txt", streamsText(streams));

    // nothing of this PC in a file of the repository
    static const QRegularExpression absolutePath(
        QStringLiteral("[A-Za-z]:[\\\\/]|/home/|/Users/|/tmp/"));
    QVERIFY(!readText(corpusPath("pdml/pcap-le-usec.pcap.streams.txt"))
                 .contains(absolutePath));
}

void TestPdmlImport::pdmlRustSourceMatchesLegacy()
{
    OstProto::StreamConfigList streams;
    QString error;
    QVERIFY2(importPdml("pcap-le-usec.pcap.pdml",
                        corpusPath("pcap-le-usec.pcap"), streams, error),
             qPrintable(error));
    QCOMPARE(streams.stream_size(), 3);

    QCOMPARE(dumpImport(true, QString(), streams),
             readText(corpusPath("pdml/pcap-le-usec.pcap.txt")));
    QCOMPARE(streamsText(streams),
             readText(corpusPath("pdml/pcap-le-usec.pcap.streams.txt")));
}

// The gzip is read by the Rust reader itself: no gzip program is needed
void TestPdmlImport::pdmlGzipMatchesPlain()
{
    OstProtoLib::setExternalApplicationPaths(QString(),
                                             QStringLiteral("no-such-gzip"));

    OstProto::StreamConfigList plain;
    OstProto::StreamConfigList gzipped;
    QString error;
    QVERIFY2(importPdml("pcapng-le-single.pcapng.pdml",
                        corpusPath("pcapng-le-single.pcapng"), plain, error),
             qPrintable(error));
    QVERIFY2(importPdml("pcapng-le-single.pcapng.pdml",
                        corpusPath("pcapng-le-single.pcapng.gz"), gzipped,
                        error),
             qPrintable(error));

    const QString plainDump = dumpImport(true, QString(), plain);
    QVERIFY(plainDump.startsWith("result ok"));
    QCOMPARE(plain.stream_size(), 3);
    QCOMPARE(dumpImport(true, QString(), gzipped), plainDump);
    QCOMPARE(streamsText(gzipped), streamsText(plain));
}

// 24 (header) + 16 + 60 + 16 + 70: the capture ends after its second packet
void TestPdmlImport::pdmlMorePacketsThanCaptureFails()
{
    const QString path = truncatedCopy("pcap-le-usec.pcap", 186);

    OstProto::StreamConfigList streams;
    QString error;
    QVERIFY(!importPdml("pcap-le-usec.pcap.pdml", path, streams, error));
    QVERIFY2(error.contains("packet 3"), qPrintable(error));
}

// The third packet has its header and 18 of its 1514 bytes
void TestPdmlImport::sourceErrorFailsPdmlImport()
{
    const QString path = truncatedCopy("pcap-le-usec.pcap", 220);

    OstProto::StreamConfigList streams;
    QString error;
    QVERIFY(!importPdml("pcap-le-usec.pcap.pdml", path, streams, error));
    QVERIFY2(error.contains("Truncated packet data"), qPrintable(error));
}

void TestPdmlImport::sourceErrorsMatchImportCapture_data()
{
    QTest::addColumn<QString>("name");

    QTest::newRow("truncated packet data") << "pcap-trunc-packet-data.pcap";
    QTest::newRow("pcapng link type, used") << "pcapng-linktype-105-used.pcapng";
    QTest::newRow("pcap link type") << "pcap-linktype-105.pcap";
    QTest::newRow("not a capture") << "pcapng-not-a-capture.pcapng";
}

// The texts of the errors are the ones of importCapture(): same file, same text
void TestPdmlImport::sourceErrorsMatchImportCapture()
{
    QFETCH(QString, name);
    const QString path = corpusPath(name);

    OstProto::StreamConfigList streams;
    QString expected;
    QVERIFY(!importCapture(path, OpenOptions(), streams, expected, nullptr, {}));
    QVERIFY(!expected.isEmpty());

    QCOMPARE(firstSourceError(path), expected);
}

void TestPdmlImport::cancelStopsTshark_data()
{
    QTest::addColumn<bool>("rust");

    QTest::newRow("legacy") << false;
    QTest::newRow("rust") << true;
}

// tshark sleeps for a minute: Cancel has to stop it, and the import ends as a
// cancelled one (a success with no streams)
void TestPdmlImport::cancelStopsTshark()
{
    QFETCH(bool, rust);

    qputenv("FAKE_TSHARK_MODE", "sleep");
    OstProtoLib::setExternalApplicationPaths(QStringLiteral(FAKE_TSHARK),
                                             QString());

    PcapFileFormat fmt;
    fmt.setImportOptions({{"ViaPdml", true}, {"DoDiff", false},
                          {"UseLegacyImporter", !rust}});
    OstProto::StreamConfigList streams;
    QString error;
    fmt.openAsync(corpusPath("pcap-le-usec.pcap"), streams, error);

    QTest::qWait(300);
    fmt.cancel();

    QTRY_VERIFY_WITH_TIMEOUT(fmt.isFinished(), 3000);
    QVERIFY2(fmt.result(), qPrintable(error));
    QCOMPARE(streams.stream_size(), 0);
}

void TestPdmlImport::tsharkFailureIsReported_data()
{
    cancelStopsTshark_data();
}

// tshark exits with 2 and "boom": the import goes on with the direct path and
// the warning says what tshark said
void TestPdmlImport::tsharkFailureIsReported()
{
    QFETCH(bool, rust);

    qputenv("FAKE_TSHARK_MODE", "fail");
    OstProtoLib::setExternalApplicationPaths(QStringLiteral(FAKE_TSHARK),
                                             QString());

    PcapFileFormat fmt;
    fmt.setImportOptions({{"ViaPdml", true}, {"DoDiff", false},
                          {"UseLegacyImporter", !rust}});
    OstProto::StreamConfigList streams;
    QString error;
    QVERIFY2(fmt.open(corpusPath("pcap-le-usec.pcap"), streams, error),
             qPrintable(error));

    QCOMPARE(streams.stream_size(), 3);
    QVERIFY2(error.contains("boom"), qPrintable(error));
    QVERIFY2(error.contains("code 2"), qPrintable(error));
}

void TestPdmlImport::tsharkWarningKeepsPdml_data()
{
    cancelStopsTshark_data();
}

// tshark exits with 14 after writing the PDML of the packets it could read (a
// truncated capture): the PDML is used and the exit code goes to the warning
void TestPdmlImport::tsharkWarningKeepsPdml()
{
    QFETCH(bool, rust);

    qputenv("FAKE_TSHARK_MODE", "partial");
    qputenv("FAKE_TSHARK_PDML",
            QFile::encodeName(corpusPath("pdml/pcap-le-usec.pcap.pdml")));
    OstProtoLib::setExternalApplicationPaths(QStringLiteral(FAKE_TSHARK),
                                             QString());

    PcapFileFormat fmt;
    fmt.setImportOptions({{"ViaPdml", true}, {"DoDiff", false},
                          {"UseLegacyImporter", !rust}});
    OstProto::StreamConfigList streams;
    QString error;
    QVERIFY2(fmt.open(corpusPath("pcap-le-usec.pcap"), streams, error),
             qPrintable(error));

    QCOMPARE(streams.stream_size(), 3);
    QVERIFY2(error.contains("tshark exited with code 14"), qPrintable(error));
    QCOMPARE(streamsText(streams),
             readText(corpusPath("pdml/pcap-le-usec.pcap.streams.txt")));
}

void TestPdmlImport::truncatedCaptureKeepsPdmlPackets_data()
{
    cancelStopsTshark_data();
}

// The real tshark reads what it can of a truncated capture and says so with
// its exit code (14 in 5.0.0, not checked: it may change): the packets before
// the cut are imported
void TestPdmlImport::truncatedCaptureKeepsPdmlPackets()
{
    QFETCH(bool, rust);
    if (tshark_.isEmpty())
        QSKIP("tshark not found");

    // "end error TruncatedPacketData 1": the packets before the cut
    const QStringList expect =
        readText(corpusPath("pcap-trunc-packet-data.pcap.expect"))
            .trimmed().split('\n');
    QVERIFY(expect.last().startsWith("end error "));
    const int before = expect.last().section(' ', -1).toInt();
    QVERIFY(before > 0);

    PcapFileFormat fmt;
    fmt.setImportOptions({{"ViaPdml", true}, {"DoDiff", false},
                          {"UseLegacyImporter", !rust}});
    OstProto::StreamConfigList streams;
    QString error;
    QVERIFY2(fmt.open(corpusPath("pcap-trunc-packet-data.pcap"), streams,
                      error),
             qPrintable(error));
    qInfo().noquote() << "import error text [" + error + "]";

    QCOMPARE(streams.stream_size(), before);
}

void TestPdmlImport::doDiffQuietWhenEqual_data()
{
    cancelStopsTshark_data();
}

// The PDML import of a capture that tshark describes whole gives the bytes of
// the capture back: the DoDiff step has nothing to say. tshark is the fake one
// (the PDML of the corpus), so the test runs without the real tshark.
void TestPdmlImport::doDiffQuietWhenEqual()
{
    QFETCH(bool, rust);

    qputenv("FAKE_TSHARK_MODE", "partial");
    qputenv("FAKE_TSHARK_PDML",
            QFile::encodeName(corpusPath("pdml/pcap-le-usec.pcap.pdml")));
    OstProtoLib::setExternalApplicationPaths(QStringLiteral(FAKE_TSHARK),
                                             QString());

    PcapFileFormat fmt;
    fmt.setImportOptions({{"ViaPdml", true}, {"DoDiff", true},
                          {"UseLegacyImporter", !rust}});
    OstProto::StreamConfigList streams;
    QString error;
    QVERIFY2(fmt.open(corpusPath("pcap-le-usec.pcap"), streams, error),
             qPrintable(error));

    QCOMPARE(streams.stream_size(), 3);
    QVERIFY2(!error.contains("There is a diff"), qPrintable(error));
    QVERIFY2(!error.contains("could not be read again"), qPrintable(error));
}

void TestPdmlImport::doDiffReportsChangedByte_data()
{
    cancelStopsTshark_data();
}

// The PDML says what the capture said before the byte changed: the streams
// come from the PDML, so they differ from the capture at that byte. Byte 8 of
// packet 2 is inside its source MAC, a field the PDML describes (the packets
// of the corpus are Ethernet and data only: they have no IPv4 TTL).
void TestPdmlImport::doDiffReportsChangedByte()
{
    QFETCH(bool, rust);

    QFile in(corpusPath("pcap-le-usec.pcap"));
    QVERIFY(in.open(QIODevice::ReadOnly));
    QByteArray bytes = in.readAll();
    // 24 (header) + 16 + 60 (packet 1) + 16 (header of packet 2) + 8
    const int offset = 24 + 16 + 60 + 16 + 8;
    bytes[offset] = char(bytes[offset] ^ 0x55);
    const QString path = dir_.filePath(QStringLiteral("changed.pcap"));
    QFile out(path);
    QVERIFY(out.open(QIODevice::WriteOnly));
    QCOMPARE(out.write(bytes), qint64(bytes.size()));
    out.close();

    qputenv("FAKE_TSHARK_MODE", "partial");
    qputenv("FAKE_TSHARK_PDML",
            QFile::encodeName(corpusPath("pdml/pcap-le-usec.pcap.pdml")));
    OstProtoLib::setExternalApplicationPaths(QStringLiteral(FAKE_TSHARK),
                                             QString());

    PcapFileFormat fmt;
    fmt.setImportOptions({{"ViaPdml", true}, {"DoDiff", true},
                          {"UseLegacyImporter", !rust}});
    OstProto::StreamConfigList streams;
    QString error;
    QVERIFY2(fmt.open(path, streams, error), qPrintable(error));

    QCOMPARE(streams.stream_size(), 3);
    QVERIFY2(error.contains("There is a diff"), qPrintable(error));
    QVERIFY2(error.contains("packet 2: "), qPrintable(error));
    QVERIFY2(error.contains("first difference at offset 8"),
             qPrintable(error));
    QVERIFY2(!error.contains("packet 1: ") && !error.contains("packet 3: "),
             qPrintable(error));
}

void TestPdmlImport::pdmlGapBeyondCapturedBytes_data()
{
    cancelStopsTshark_data();
}

// Packet 1 has 60 captured bytes, but its PDML says it had 200 and has a
// protocol at byte 100: the gap before it is filled with the captured bytes
// only (14 to 60), never with what lies beyond them
void TestPdmlImport::pdmlGapBeyondCapturedBytes()
{
    QFETCH(bool, rust);

    QString pdml = readText(corpusPath("pdml/pcap-le-usec.pcap.pdml"));
    const QString lenField = QStringLiteral(
        "name=\"frame.len\" showname=\"Frame Length: 60 bytes (480 bits)\" "
        "size=\"0\" pos=\"0\" show=\"60\"");
    QVERIFY(pdml.contains(lenField));
    pdml.replace(lenField, QString(lenField).replace("show=\"60\"",
                                                     "show=\"200\""));
    const qsizetype eth = pdml.indexOf(QStringLiteral("<proto name=\"eth\""));
    QVERIFY(eth > 0);
    const QString endTag = QStringLiteral("</proto>");
    const qsizetype ethEnd = pdml.indexOf(endTag, eth) + endTag.size();
    pdml.insert(ethEnd, QStringLiteral(
        "\n  <proto name=\"ostgap\" pos=\"100\" size=\"4\" showname=\"gap\">"
        "</proto>"));
    const QString pdmlPath = dir_.filePath(QStringLiteral("gap.pdml"));
    QFile pdmlFile(pdmlPath);
    QVERIFY(pdmlFile.open(QIODevice::WriteOnly));
    QVERIFY(pdmlFile.write(pdml.toUtf8()) > 0);
    pdmlFile.close();

    // the bytes 14 to 60 of packet 1: after the file header (24) and the
    // record header (16)
    QFile pcap(corpusPath("pcap-le-usec.pcap"));
    QVERIFY(pcap.open(QIODevice::ReadOnly));
    const QByteArray expected = pcap.readAll().mid(24 + 16 + 14, 60 - 14);
    QCOMPARE(expected.size(), 46);

    qputenv("FAKE_TSHARK_MODE", "partial");
    qputenv("FAKE_TSHARK_PDML", QFile::encodeName(pdmlPath));
    OstProtoLib::setExternalApplicationPaths(QStringLiteral(FAKE_TSHARK),
                                             QString());

    PcapFileFormat fmt;
    fmt.setImportOptions({{"ViaPdml", true}, {"DoDiff", false},
                          {"UseLegacyImporter", !rust}});
    OstProto::StreamConfigList streams;
    QString error;
    QVERIFY2(fmt.open(corpusPath("pcap-le-usec.pcap"), streams, error),
             qPrintable(error));
    QCOMPARE(streams.stream_size(), 3);

    // the first HexDump is the gap; the ostgap protocol that follows adds
    // its own 4 bytes, zero padded (they are not read from the capture)
    const OstProto::Stream &stream = streams.stream(0);
    QByteArray gap;
    for (int i = 0; i < stream.protocol_size(); ++i) {
        const OstProto::Protocol &proto = stream.protocol(i);
        if (proto.protocol_id().id() != OstProto::Protocol::kHexDumpFieldNumber)
            continue;
        const std::string &content =
            proto.GetExtension(OstProto::hexDump).content();
        gap = QByteArray(content.data(), qsizetype(content.size()));
        break;
    }
    QCOMPARE(gap, expected);
}

QTEST_GUILESS_MAIN(TestPdmlImport)
#include "tst_pdmlimport.moc"
