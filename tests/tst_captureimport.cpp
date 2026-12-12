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

// The Rust importer of the capture Preview (common/capture/captureimport.*):
// the streams it builds, the rate rule shared with the current importer
// (capturetiming.h), the comparison of two stream lists and the comparison
// run from PcapFileFormat. Fixtures are generated here or taken from the corpus.
#include "capture/captureimport.h"
#include "capture/capturetiming.h"
#include "capture/packetsource.h"
#include "capture/streamlistdiff.h"
#include "corpusdump.h"
#include "hexdump.pb.h"
#include "ostprotolib.h"
#include "pcapfileformat.h"
#include "protocolmanager.h"

#include <google/protobuf/text_format.h>

#include <QDir>
#include <QTemporaryDir>
#include <QtTest>

#include <atomic>
#include <limits>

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

PacketMeta meta(bool hasTs, qint64 sec, quint32 nanos)
{
    PacketMeta m;
    m.hasTimestamp = hasTs;
    m.seconds = sec;
    m.nanos = nanos;
    return m;
}

QByteArray u32le(quint32 v)
{
    QByteArray b(4, '\0');
    for (int i = 0; i < 4; i++)
        b[i] = char((v >> (8 * i)) & 0xff);
    return b;
}

// A little endian, microsecond PCAP of `count` packets of `len` bytes; packet
// i is stamped at tsUs[i] microseconds (i milliseconds if tsUs is empty)
QByteArray pcapBytes(int count, int len, quint32 network = 1,
                     const QList<qint64> &tsUs = {})
{
    QByteArray out;
    out += u32le(0xa1b2c3d4);
    out += QByteArray::fromHex("02000400");
    out += u32le(0) + u32le(0) + u32le(65535) + u32le(network);
    for (int i = 0; i < count; i++) {
        const qint64 us = tsUs.isEmpty() ? qint64(i) * 1000 : tsUs.at(i);
        out += u32le(quint32(us / 1000000)) + u32le(quint32(us % 1000000));
        out += u32le(len) + u32le(len);
        out += QByteArray(len, char(i & 0xff));
    }
    return out;
}

} // namespace

class TestCaptureImport : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();

    void rateFollowsLegacyRule_data();
    void rateFollowsLegacyRule();
    void frameLenFollowsDeclaredFcs_data();
    void frameLenFollowsDeclaredFcs();
    void declaredFcsIsNotImportedTwice();

    void lastStreamKeepsPreviousRate();
    void singlePacketHasNoRate();
    void cancelStopsBetweenBatches();
    void nonEthernetLinkTypeFails();
    void nonEthernetInterfaceWithoutPacketsIsFine();
    void pcapNonEthernetFailsWithoutPackets();
    void progressOncePerBatch();

    void errorTextsFollowLegacy_data();
    void errorTextsFollowLegacy();

    void diffFindsChangedContent();
    void diffCountsMissingStreams();
    void diffLinesAreBounded();

    void compareWithLegacyIsQuietWhenEqual();
    void compareWithLegacyReportsLegacyFailure();
    void pdmlWithRustFallsBackWithoutTshark();

    void unknownFormatWithoutTsharkSaysWhy();
    void previousImporterWithoutTsharkCannotConvert();
    void unknownFormatConvertedByTshark();
    void unpairedSurrogatePathIsReported();

private:
    QString writeFile(const QString &name, const QByteArray &bytes);
    bool import(const QString &path, OstProto::StreamConfigList &streams,
                QString &error, const std::atomic_bool *stop = nullptr,
                const std::function<void(int)> &progress = {});

    QTemporaryDir dir_;
};

void TestCaptureImport::initTestCase()
{
    QVERIFY(dir_.isValid());
    OstProtocolManager = new ProtocolManager();
}

QString TestCaptureImport::writeFile(const QString &name, const QByteArray &bytes)
{
    const QString path = dir_.filePath(name);
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly))
        qFatal("cannot create %s", qPrintable(path));
    f.write(bytes);
    return path;
}

bool TestCaptureImport::import(const QString &path,
                               OstProto::StreamConfigList &streams,
                               QString &error, const std::atomic_bool *stop,
                               const std::function<void(int)> &progress)
{
    return importCapture(path, OpenOptions(), streams, error, stop,
                         progress ? progress : [](int) {});
}

void TestCaptureImport::rateFollowsLegacyRule_data()
{
    QTest::addColumn<bool>("fromHas");
    QTest::addColumn<qint64>("fromSec");
    QTest::addColumn<quint32>("fromNs");
    QTest::addColumn<bool>("toHas");
    QTest::addColumn<qint64>("toSec");
    QTest::addColumn<quint32>("toNs");
    QTest::addColumn<bool>("hasRate");
    QTest::addColumn<double>("rate");

    const qint64 kMax = std::numeric_limits<qint64>::max() / 1000000000;
    const qint64 kMin = std::numeric_limits<qint64>::min() / 1000000000;

    QTest::newRow("usec") << true << qint64(1) << 0u << true << qint64(1)
                          << 1000000u << true << 1000.0;
    QTest::newRow("nsec") << true << qint64(0) << 0u << true << qint64(0)
                          << 500000u << true << 2000.0;
    QTest::newRow("equal") << true << qint64(5) << 7u << true << qint64(5)
                           << 7u << false << 0.0;
    QTest::newRow("decreasing") << true << qint64(10) << 0u << true
                                << qint64(5) << 0u << false << 0.0;
    QTest::newRow("missing") << false << qint64(0) << 0u << true << qint64(1)
                             << 0u << false << 0.0;
    QTest::newRow("cross-interface") << true << qint64(1) << 999999999u << true
                                     << qint64(2) << 0u << true << 1e9;
    QTest::newRow("overflow") << true << kMin << 0u << true << kMax << 0u
                              << false << 0.0;
}

void TestCaptureImport::rateFollowsLegacyRule()
{
    QFETCH(bool, fromHas);
    QFETCH(qint64, fromSec);
    QFETCH(quint32, fromNs);
    QFETCH(bool, toHas);
    QFETCH(qint64, toSec);
    QFETCH(quint32, toNs);
    QFETCH(bool, hasRate);
    QFETCH(double, rate);

    const std::optional<double> got =
        packetRate(meta(fromHas, fromSec, fromNs), meta(toHas, toSec, toNs));
    QCOMPARE(got.has_value(), hasRate);
    if (hasRate)
        QCOMPARE(*got, rate);
}

void TestCaptureImport::frameLenFollowsDeclaredFcs_data()
{
    QTest::addColumn<quint32>("capLen");
    QTest::addColumn<quint32>("origLen");
    QTest::addColumn<int>("fcsLen");
    QTest::addColumn<quint32>("content");
    QTest::addColumn<quint32>("frameLen");

    QTest::newRow("undeclared") << 60u << 60u << -1 << 60u << 64u;
    QTest::newRow("fcs-0") << 60u << 60u << 0 << 60u << 64u;
    QTest::newRow("fcs-4") << 64u << 64u << 4 << 60u << 64u;
    // not the whole frame: the FCS is not in the captured bytes
    QTest::newRow("fcs-4-cut") << 60u << 64u << 4 << 60u << 64u;
    QTest::newRow("too-short") << 3u << 3u << 4 << 3u << 7u;
    // only the Ethernet FCS, 4 bytes: a writer that declares bits is ignored
    QTest::newRow("fcs-32") << 64u << 64u << 32 << 64u << 68u;
    QTest::newRow("max") << 262144u << 262144u << -1 << 262144u << 262148u;
}

void TestCaptureImport::frameLenFollowsDeclaredFcs()
{
    QFETCH(quint32, capLen);
    QFETCH(quint32, origLen);
    QFETCH(int, fcsLen);
    QFETCH(quint32, content);
    QFETCH(quint32, frameLen);

    const quint32 got = importedContentLen(capLen, origLen, fcsLen);
    QCOMPARE(got, content);
    QCOMPARE(importedFrameLen(got), frameLen);
}

// pcapng-fcslen.pcapng declares if_fcslen=4: the frame length is what the
// capture says (64 and 74), once, and the content leaves the FCS out
void TestCaptureImport::declaredFcsIsNotImportedTwice()
{
    const QString path = corpusPath("pcapng-fcslen.pcapng");
    OstProto::StreamConfigList streams;
    QString error;
    QVERIFY2(import(path, streams, error), qPrintable(error));
    QCOMPARE(streams.stream_size(), 2);

    RustPacketSource packets;
    QVERIFY2(packets.open(path, OpenOptions(), error), qPrintable(error));
    for (int i = 0; i < 2; i++) {
        QByteArray all;
        QVERIFY(packets.next(all));
        const std::string &c = streams.stream(i)
                                   .protocol(0)
                                   .GetExtension(OstProto::hexDump)
                                   .content();
        QCOMPARE(qsizetype(c.size()), all.size() - 4);
        QCOMPARE(QByteArray(c.data(), qsizetype(c.size())),
                 all.left(all.size() - 4));
        QCOMPARE(streams.stream(i).core().frame_len(), quint32(all.size()));
    }
}

void TestCaptureImport::lastStreamKeepsPreviousRate()
{
    const QString path =
        writeFile("rates.pcap", pcapBytes(3, 60, 1, {0, 1000, 3000}));
    OstProto::StreamConfigList streams;
    QString error;
    QVERIFY2(import(path, streams, error), qPrintable(error));
    QCOMPARE(streams.stream_size(), 3);
    QCOMPARE(streams.stream(0).control().packets_per_sec(), 1000.0);
    QCOMPARE(streams.stream(1).control().packets_per_sec(), 500.0);
    QCOMPARE(streams.stream(2).control().packets_per_sec(), 500.0);
    for (int i = 0; i < 3; i++) {
        QCOMPARE(streams.stream(i).stream_id().id(), quint32(i + 1));
        QCOMPARE(streams.stream(i).core().frame_len(), 64u);
        QCOMPARE(streams.stream(i).control().num_packets(), 1u);
        QVERIFY(streams.stream(i).core().is_enabled());
    }
}

void TestCaptureImport::singlePacketHasNoRate()
{
    const QString path = writeFile("one.pcap", pcapBytes(1, 60));
    OstProto::StreamConfigList streams;
    QString error;
    QVERIFY2(import(path, streams, error), qPrintable(error));
    QCOMPARE(streams.stream_size(), 1);
    QVERIFY(!streams.stream(0).control().has_packets_per_sec());
}

void TestCaptureImport::cancelStopsBetweenBatches()
{
    const QString path = writeFile("many.pcap", pcapBytes(5000, 60));
    OstProto::StreamConfigList streams;
    QString error;
    std::atomic_bool stop{false};
    QVERIFY2(import(path, streams, error, &stop, [&](int) { stop = true; }),
             qPrintable(error));
    QCOMPARE(streams.stream_size(), 1024);
    QCOMPARE(streams.stream(0).stream_id().id(), 1u);
    QCOMPARE(streams.stream(1023).stream_id().id(), 1024u);
}

void TestCaptureImport::nonEthernetLinkTypeFails()
{
    OstProto::StreamConfigList streams;
    QString error;
    QVERIFY(!import(corpusPath("pcapng-linktype-105-used.pcapng"), streams,
                    error));
    QCOMPARE(error,
             QStringLiteral("pcapng-linktype-105-used.pcapng: packet 2 has "
                            "link type 105, which is not supported (only "
                            "Ethernet, 1)"));
}

void TestCaptureImport::nonEthernetInterfaceWithoutPacketsIsFine()
{
    OstProto::StreamConfigList streams;
    QString error;
    QVERIFY2(import(corpusPath("pcapng-linktype-105-unused.pcapng"), streams,
                    error),
             qPrintable(error));
    QCOMPARE(streams.stream_size(), 3);
}

void TestCaptureImport::pcapNonEthernetFailsWithoutPackets()
{
    const QString path = writeFile("dlt105.pcap", pcapBytes(0, 0, 105));
    OstProto::StreamConfigList streams;
    QString error;
    QVERIFY(!import(path, streams, error));
    QVERIFY2(error.contains("non-ethernet encapsulation (105)"),
             qPrintable(error));
}

void TestCaptureImport::progressOncePerBatch()
{
    const QString path = writeFile("p3000.pcap", pcapBytes(3000, 60));
    OstProto::StreamConfigList streams;
    QString error;
    QList<int> calls;
    QVERIFY2(import(path, streams, error, nullptr,
                    [&](int p) { calls << p; }),
             qPrintable(error));
    QCOMPARE(streams.stream_size(), 3000);
    QCOMPARE(calls.size(), 3);
    QVERIFY(calls.at(0) <= calls.at(1) && calls.at(1) <= calls.at(2));
    QCOMPARE(calls.last(), 100);
}

void TestCaptureImport::errorTextsFollowLegacy_data()
{
    QTest::addColumn<QString>("path");
    QTest::addColumn<QString>("expected");
    QTest::addColumn<bool>("exact");

    QTest::newRow("missing")
        << dir_.filePath("nothing.pcap") << "Unable to open file: " << false;
    QTest::newRow("1-byte") << corpusPath("pcap-1-byte.pcap")
                            << "Unable to read magic from " << false;
    QTest::newRow("2-bytes") << corpusPath("pcap-2-bytes.pcap")
                             << "is too short" << false;
    QTest::newRow("not-a-capture")
        << corpusPath("pcapng-not-a-capture.pcapng")
        << "is not a valid PCAP or PCAPNG file" << false;
    QTest::newRow("version")
        << corpusPath("pcap-version-2-3.pcap") << "is in PCAP version 2.3 format"
        << false;
    // the same text as the current importer's, whatever the numbers are
    QTest::newRow("trunc-data") << corpusPath("pcap-trunc-packet-data.pcap")
                                << "legacy" << true;
    QTest::newRow("above-snaplen") << corpusPath("pcap-incl-above-snaplen.pcap")
                                   << ": packet 2: captured length "
                                   << false;
}

void TestCaptureImport::errorTextsFollowLegacy()
{
    QFETCH(QString, path);
    QFETCH(QString, expected);
    QFETCH(bool, exact);

    OstProto::StreamConfigList streams;
    QString error;
    QVERIFY(!import(path, streams, error));

    if (exact) {
        PcapFileFormat fmt;
        fmt.setImportOptions({{"ViaPdml", false}, {"DoDiff", false},
                              {"UseLegacyImporter", true}});
        OstProto::StreamConfigList legacyStreams;
        QString legacyError;
        QVERIFY(!fmt.open(path, legacyStreams, legacyError));
        QVERIFY(error.startsWith("pcap-trunc-packet-data.pcap: packet 2: "
                                 "Truncated packet data ("));
        QCOMPARE(error, legacyError);
        return;
    }
    QVERIFY2(error.contains(expected), qPrintable(error));
    if (expected.startsWith("Unable"))
        QVERIFY2(error.startsWith(expected), qPrintable(error));
    if (path.endsWith("pcap-incl-above-snaplen.pcap"))
        QVERIFY2(error.contains("exceeds the snapshot length"),
                 qPrintable(error));
}

void TestCaptureImport::diffFindsChangedContent()
{
    const QString path = writeFile("diff.pcap", pcapBytes(3, 60));
    OstProto::StreamConfigList a, b;
    QString error;
    QVERIFY2(import(path, a, error), qPrintable(error));
    QVERIFY2(import(path, b, error), qPrintable(error));

    StreamListDiff same = compareStreamLists(a, b);
    QCOMPARE(same.compared, 3);
    QCOMPARE(same.differing, 0);

    std::string *content = b.mutable_stream(2)
                               ->mutable_protocol(0)
                               ->MutableExtension(OstProto::hexDump)
                               ->mutable_content();
    (*content)[0] = char((*content)[0] ^ 0x01);
    StreamListDiff d = compareStreamLists(a, b);
    QCOMPARE(d.compared, 3);
    QCOMPARE(d.differing, 1);
    QVERIFY2(d.details.contains("stream 3"), qPrintable(d.details));
}

void TestCaptureImport::diffCountsMissingStreams()
{
    const QString path3 = writeFile("three.pcap", pcapBytes(3, 60));
    const QString path2 = writeFile("two.pcap", pcapBytes(2, 60));
    OstProto::StreamConfigList three, two;
    QString error;
    QVERIFY2(import(path3, three, error), qPrintable(error));
    QVERIFY2(import(path2, two, error), qPrintable(error));

    // the two streams they share are equal; the third exists only in `three`
    StreamListDiff d = compareStreamLists(three, two);
    QCOMPARE(d.compared, 3);
    QCOMPARE(d.differing, 1);
}

// MessageDifferencer prints the whole bytes of a changed hexDump content: the
// line of a stream must stay short whatever the packet size
void TestCaptureImport::diffLinesAreBounded()
{
    OstProto::StreamConfigList a, b;
    for (OstProto::StreamConfigList *list : {&a, &b}) {
        OstProto::Protocol *proto = list->add_stream()->add_protocol();
        proto->mutable_protocol_id()->set_id(
            OstProto::Protocol::kHexDumpFieldNumber);
        proto->MutableExtension(OstProto::hexDump)
            ->set_content(std::string(262144, 'a'));
    }
    b.mutable_stream(0)
        ->mutable_protocol(0)
        ->MutableExtension(OstProto::hexDump)
        ->mutable_content()
        ->at(1000) = 'b';

    const StreamListDiff d = compareStreamLists(a, b);
    QCOMPARE(d.differing, 1);
    QVERIFY2(d.details.startsWith("stream 1: "), qPrintable(d.details.left(80)));
    QVERIFY2(d.details.size() <= 400, qPrintable(QString::number(d.details.size())));
}

void TestCaptureImport::compareWithLegacyIsQuietWhenEqual()
{
    PcapFileFormat fmt;
    fmt.setImportOptions({{"ViaPdml", false}, {"DoDiff", false},
                          {"CompareWithLegacy", true}});
    OstProto::StreamConfigList streams;
    QString error;
    QVERIFY2(fmt.open(corpusPath("pcap-le-usec.pcap"), streams, error),
             qPrintable(error));
    QCOMPARE(streams.stream_size(), 3);
    QVERIFY2(error.isEmpty(), qPrintable(error));
}

void TestCaptureImport::compareWithLegacyReportsLegacyFailure()
{
    // no tshark path: the current importer cannot read PCAPNG
    PcapFileFormat fmt;
    fmt.setImportOptions({{"ViaPdml", false}, {"DoDiff", false},
                          {"CompareWithLegacy", true}});
    OstProto::StreamConfigList streams;
    QString error;
    QVERIFY2(fmt.open(corpusPath("pcapng-le-single.pcapng"), streams, error),
             qPrintable(error));
    QCOMPARE(streams.stream_size(), 3);
    QVERIFY2(error.contains("The previous importer could not read this file"),
             qPrintable(error));
}

// With the PDML import, a tshark that does not start leaves
// the Rust direct path to import the capture
void TestCaptureImport::pdmlWithRustFallsBackWithoutTshark()
{
    // not the tshark of the PATH, if there is one
    OstProtoLib::setExternalApplicationPaths(QStringLiteral("no-such-tshark"),
                                             QString(), QString(), QString());

    PcapFileFormat fmt;
    fmt.setImportOptions({{"ViaPdml", true}, {"DoDiff", false}});
    OstProto::StreamConfigList streams;
    QString error;
    QVERIFY2(fmt.open(corpusPath("pcap-le-usec.pcap"), streams, error),
             qPrintable(error));
    QCOMPARE(streams.stream_size(), 3);
    QVERIFY2(error.contains("Unable to start tshark"), qPrintable(error));
}

// A format Rust does not read goes through tshark: without it the error says
// both things, on the direct path and on the PDML one
void TestCaptureImport::unknownFormatWithoutTsharkSaysWhy()
{
    OstProtoLib::setExternalApplicationPaths(QStringLiteral("no-such-tshark"),
                                             QString(), QString(), QString());

    for (const bool viaPdml : {false, true}) {
        PcapFileFormat fmt;
        fmt.setImportOptions({{"ViaPdml", viaPdml}, {"DoDiff", false}});
        OstProto::StreamConfigList streams;
        QString error;
        QVERIFY(!fmt.open(corpusPath("pcapng-not-a-capture.pcapng"), streams,
                          error));
        QVERIFY2(error.contains("not a valid PCAP or PCAPNG"),
                 qPrintable(error));
        QVERIFY2(error.contains("Unable to start tshark"), qPrintable(error));
        QCOMPARE(streams.stream_size(), 0);
    }
}

// The previous importer keeps the text of 1.3.0 when tshark cannot start (one
// that ran and failed leaves an empty file, which reads as "is too short")
void TestCaptureImport::previousImporterWithoutTsharkCannotConvert()
{
    OstProtoLib::setExternalApplicationPaths(QStringLiteral("no-such-tshark"),
                                             QString(), QString(), QString());

    PcapFileFormat fmt;
    fmt.setImportOptions({{"ViaPdml", false}, {"DoDiff", false},
                          {"UseLegacyImporter", true}});
    OstProto::StreamConfigList streams;
    QString error;
    QVERIFY(!fmt.open(corpusPath("pcapng-le-single.pcapng"), streams, error));
    QVERIFY2(error.contains("Unable to convert"), qPrintable(error));
}

void TestCaptureImport::unknownFormatConvertedByTshark()
{
    const QString tshark = findTool("OST_TEST_TSHARK", "tshark",
                                    "C:/Program Files/Wireshark");
    if (tshark.isEmpty())
        QSKIP("tshark not found");
    OstProtoLib::setExternalApplicationPaths(tshark, QString(), QString(),
                                             QString());

    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString snoop = tmp.filePath("x.snoop");
    QProcess make;
    make.start(tshark, {"-r", corpusPath("pcap-le-usec.pcap"), "-F", "snoop",
                        "-w", snoop});
    QVERIFY(make.waitForFinished(60000));
    QCOMPARE(make.exitCode(), 0);

    const auto text = [](const QString &path) {
        PcapFileFormat fmt;
        fmt.setImportOptions({{"ViaPdml", false}, {"DoDiff", false}});
        OstProto::StreamConfigList streams;
        QString error;
        if (!fmt.open(path, streams, error))
            return QStringLiteral("failed: ") + error;
        std::string out;
        google::protobuf::TextFormat::PrintToString(streams, &out);
        return QStringLiteral("%1 streams\n").arg(streams.stream_size())
               + QString::fromStdString(out);
    };
    const QString converted = text(snoop);
    QVERIFY2(converted.startsWith("3 streams"), qPrintable(converted));
    QCOMPARE(converted, text(corpusPath("pcap-le-usec.pcap")));
}

void TestCaptureImport::unpairedSurrogatePathIsReported()
{
    OstProto::StreamConfigList streams;
    QString error;
    const QString path = dir_.filePath(QStringLiteral("bad") + QChar(0xD800));
    QVERIFY(!import(path, streams, error));
    QVERIFY2(error.contains("cannot be converted to UTF-8"), qPrintable(error));
}

QTEST_GUILESS_MAIN(TestCaptureImport)
#include "tst_captureimport.moc"
