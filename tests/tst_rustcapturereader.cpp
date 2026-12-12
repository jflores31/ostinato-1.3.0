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

// RustCaptureReader (common/capture/), the Qt adapter of the Rust capture
// reader, against the corpus of tests/corpus: its .expect files are rendered
// the way rust/crates/ost-capture/tests/support/mod.rs does (render).
#include "capture/rustcapturereader.h"
#include "corpusdump.h"
#include "ostcapture_ffi/lib.h"

#include <QDir>
#include <QTemporaryDir>
#include <QtTest>

#ifndef OST_CORPUS_DIR
#error "OST_CORPUS_DIR must name tests/corpus"
#endif

using namespace OstCapture;

namespace {

QString corpusPath(const QString &name)
{
    return QDir(QStringLiteral(OST_CORPUS_DIR)).filePath(name);
}

QStringList captureNames()
{
    return QDir(QStringLiteral(OST_CORPUS_DIR))
        .entryList({"*.pcap", "*.pcapng", "*.gz"}, QDir::Files, QDir::Name);
}

// The lines of a .expect, in the four parts the Rust test compares
struct Parts
{
    QStringList head, interfaces, packets, end;

    void add(const QString &line)
    {
        const QString kind = line.section(' ', 0, 0);
        if (kind == "interface")
            interfaces << line;
        else if (kind == "packet")
            packets << line;
        else if (kind == "end")
            end << line;
        else
            head << line;
    }
};

Parts parseExpect(const QString &text)
{
    Parts p;
    for (const QString &line : text.split('\n', Qt::SkipEmptyParts))
        p.add(line.trimmed());
    return p;
}

// What the reader says about a file, as the lines a .expect would have. The
// first batch also reports a bad header, so open()'s result is not needed.
Parts render(const QString &path)
{
    RustCaptureReader reader;
    Error openError;
    reader.open(path, OpenOptions(), openError);

    Parts p;
    for (int i = 0; i < 100000; i++) {
        const Batch b = reader.nextBatch(7, 300000);
        for (const Interface &f : b.newInterfaces) {
            p.interfaces << QStringLiteral(
                               "interface %1 %2 link=%3 snaplen=%4 ts=%5^%6 "
                               "offset=%7 fcs=%8")
                                .arg(f.section)
                                .arg(f.id)
                                .arg(f.linkType)
                                .arg(f.snapLen)
                                .arg(int(f.tsBase))
                                .arg(int(f.tsExponent))
                                .arg(f.tsOffsetSeconds)
                                .arg(f.fcsLen);
        }
        for (const PacketMeta &m : b.packets) {
            const QString ts =
                m.hasTimestamp ? QString::number(m.ticks) : QStringLiteral("none");
            const quint64 fnv = fnv1a64(b.data.constData() + m.dataOffset,
                                        qsizetype(m.capturedLen));
            p.packets << QStringLiteral("packet %1 %2 %3 caplen=%4 origlen=%5 "
                                        "ts=%6 sec=%7 ns=%8 fnv=%9")
                             .arg(m.index)
                             .arg(m.section)
                             .arg(m.interfaceId)
                             .arg(m.capturedLen)
                             .arg(m.originalLen)
                             .arg(ts)
                             .arg(m.hasTimestamp ? m.seconds : 0)
                             .arg(m.hasTimestamp ? m.nanos : 0)
                             .arg(fnv, 16, 16, QLatin1Char('0'));
        }
        if (b.status == BatchStatus::Eof) {
            p.end << QStringLiteral("end eof");
            break;
        }
        if (b.status == BatchStatus::Failed) {
            p.end << QStringLiteral("end error %1 %2")
                         .arg(QLatin1String(errorCodeName(b.error.code)))
                         .arg(b.error.packetIndex);
            break;
        }
    }

    const Info info = reader.info();
    p.head << QStringLiteral("format %1")
                  .arg(info.format == Format::Pcap     ? "pcap"
                       : info.format == Format::PcapNg ? "pcapng"
                                                       : "unknown");
    p.head << QStringLiteral("gzip %1").arg(info.gzip ? "yes" : "no");
    if (info.hasHeader) {
        p.head << QStringLiteral("header version=%1.%2 endian=%3")
                      .arg(info.versionMajor)
                      .arg(info.versionMinor)
                      .arg(info.bigEndian ? "be" : "le");
    }
    return p;
}

} // namespace

class TestRustCaptureReader : public QObject
{
    Q_OBJECT

private slots:
    void versionMatches();
    void corpusMatchesExpectations_data();
    void corpusMatchesExpectations();
    void readsPcapInBatches();
    void unicodePath();
    void missingFile();
    void unpairedSurrogatePathFails();
    void notACapture();
    void failedBatchCarriesPacketsBefore();
    void gzipPcapng();
    void limitsFromOptions();
};

void TestRustCaptureReader::versionMatches()
{
    QCOMPARE(ostinato::capture::ffi_version(), RustCaptureReader::kFfiVersion);
}

void TestRustCaptureReader::corpusMatchesExpectations_data()
{
    QTest::addColumn<QString>("name");

    const QStringList names = captureNames();
    for (const QString &name : names)
        QTest::newRow(qPrintable(name)) << name;
    // Qt Test aborts a test function that has no rows at all
    if (names.isEmpty())
        QTest::newRow("no captures") << QString();
}

void TestRustCaptureReader::corpusMatchesExpectations()
{
    QFETCH(QString, name);
    QVERIFY2(!name.isEmpty(), "there are no captures in the corpus");

    QFile f(corpusPath(name + ".expect"));
    QVERIFY2(f.open(QIODevice::ReadOnly), qPrintable(f.fileName()));
    const Parts want = parseExpect(QString::fromUtf8(f.readAll()));
    const Parts got = render(corpusPath(name));

    QCOMPARE(got.head, want.head);
    QCOMPARE(got.interfaces, want.interfaces);
    QCOMPARE(got.packets, want.packets);
    QCOMPARE(got.end, want.end);
}

void TestRustCaptureReader::readsPcapInBatches()
{
    RustCaptureReader reader;
    Error error;
    QVERIFY(reader.open(corpusPath("pcap-le-usec.pcap"), OpenOptions(), error));

    const Batch first = reader.nextBatch(2, 0);
    QCOMPARE(first.packets.size(), 2);
    QCOMPARE(first.packets[1].dataOffset, 60u);

    QFile f(corpusPath("pcap-le-usec.pcap"));
    QVERIFY(f.open(QIODevice::ReadOnly));
    QVERIFY(f.seek(40)); // 24 bytes of file header + 16 of packet header
    QCOMPARE(first.data.left(60), f.read(60));

    const Batch second = reader.nextBatch(2, 0);
    QCOMPARE(second.packets.size(), 1);
    QVERIFY(second.status == BatchStatus::Eof);
}

void TestRustCaptureReader::unicodePath()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(
        QString::fromUtf16(u"captura ñ 日本.pcap"));
    QVERIFY(QFile::copy(corpusPath("pcap-le-usec.pcap"), path));

    RustCaptureReader reader;
    Error error;
    QVERIFY2(reader.open(path, OpenOptions(), error), qPrintable(error.message));
    const Batch b = reader.nextBatch(100, 0);
    QCOMPARE(b.packets.size(), 3);
    QVERIFY(b.status == BatchStatus::Eof);
}

void TestRustCaptureReader::missingFile()
{
    RustCaptureReader reader;
    Error error;
    QVERIFY(!reader.open(corpusPath("does-not-exist.pcap"), OpenOptions(), error));
    QVERIFY(error.code == ErrorCode::Io);

    const Batch b = reader.nextBatch(10, 0);
    QVERIFY(b.status == BatchStatus::Failed);
    QVERIFY(b.error.code == ErrorCode::Io);
}

// Qt would change the lone surrogate to U+FFFD and open another file
void TestRustCaptureReader::unpairedSurrogatePathFails()
{
    RustCaptureReader reader;
    Error error;
    QVERIFY(!reader.open(corpusPath("bad") + QChar(0xD800), OpenOptions(),
                         error));
    QVERIFY(error.code == ErrorCode::Io);
    QCOMPARE(error.message,
             QStringLiteral("The file name has a character that cannot be "
                            "converted to UTF-8"));
}

void TestRustCaptureReader::notACapture()
{
    RustCaptureReader reader;
    Error error;
    QVERIFY(!reader.open(corpusPath("pcapng-not-a-capture.pcapng"),
                         OpenOptions(), error));
    QVERIFY(error.code == ErrorCode::NotACapture);
    QVERIFY(reader.info().format == Format::Unknown);
}

void TestRustCaptureReader::failedBatchCarriesPacketsBefore()
{
    RustCaptureReader reader;
    Error error;
    QVERIFY(reader.open(corpusPath("pcap-trunc-packet-data.pcap"),
                        OpenOptions(), error));

    const Batch b = reader.nextBatch(10, 0);
    QCOMPARE(b.packets.size(), 1);
    QVERIFY(b.status == BatchStatus::Failed);
    QVERIFY(b.error.code == ErrorCode::TruncatedPacketData);
    QCOMPARE(b.error.packetIndex, quint64(1));
}

void TestRustCaptureReader::gzipPcapng()
{
    RustCaptureReader reader;
    Error error;
    QVERIFY2(reader.open(corpusPath("pcapng-le-single.pcapng.gz"),
                         OpenOptions(), error),
             qPrintable(error.message));
    const Info info = reader.info();
    QVERIFY(info.format == Format::PcapNg);
    QVERIFY(info.gzip);
}

void TestRustCaptureReader::limitsFromOptions()
{
    OpenOptions options;
    options.maxDecompressedBytes = 1024;

    RustCaptureReader reader;
    Error error;
    reader.open(corpusPath("pcap-le-usec.pcap.gz"), options, error);

    Batch b;
    for (int i = 0; i < 100 && b.status != BatchStatus::Eof; i++) {
        b = reader.nextBatch(10, 0);
        if (b.status == BatchStatus::Failed)
            break;
    }
    QVERIFY(b.status == BatchStatus::Failed);
    QVERIFY(b.error.code == ErrorCode::DecompressedLimit);
}

QTEST_GUILESS_MAIN(TestRustCaptureReader)
#include "tst_rustcapturereader.moc"
