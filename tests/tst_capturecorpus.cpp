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

// The capture corpus of tests/corpus (made by tools/capture-corpus/make_corpus.py):
// every capture has its .expect, and the current PCAP importer still gives the
// reference recorded in tests/corpus/legacy. The references are the baseline
// other readers are compared with, so a difference here is a change of
// behaviour of the importer. The Rust importer (Preview) has its own references
// in tests/corpus/rust, and every capture where the two differ is listed, with
// its reason, in tests/corpus/expected-differences.txt. See tests/corpus/README.md.
#include "corpusdump.h"
#include "ostprotolib.h"
#include "pcapfileformat.h"
#include "protocolmanager.h"

#include <QDir>
#include <QRegularExpression>
#include <QtTest>

extern ProtocolManager *OstProtocolManager;

#ifndef OST_CORPUS_DIR
#error "OST_CORPUS_DIR must name tests/corpus"
#endif

namespace {

QStringList captureNames()
{
    return QDir(QStringLiteral(OST_CORPUS_DIR))
        .entryList({"*.pcap", "*.pcapng", "*.gz"}, QDir::Files, QDir::Name);
}

QString corpusPath(const QString &name)
{
    return QDir(QStringLiteral(OST_CORPUS_DIR)).filePath(name);
}

// The text of a file of the corpus, empty if it cannot be read
QString readText(const QString &path)
{
    QFile in(path);
    if (!in.open(QIODevice::ReadOnly))
        return QString();
    return QString::fromUtf8(in.readAll());
}

// Compares `actual` with tests/corpus/<subdir>/<name>.txt, or writes that file
// with OST_CORPUS_WRITE_REFERENCES=1
void checkReference(const QString &subdir, const QString &name,
                    const QString &actual)
{
    const QString refDir = corpusPath(subdir);
    const QString refPath = QDir(refDir).filePath(name + ".txt");

    if (qEnvironmentVariable("OST_CORPUS_WRITE_REFERENCES") == "1") {
        QVERIFY(QDir().mkpath(refDir));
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
    QFile in(refPath);
    QVERIFY(in.open(QIODevice::ReadOnly));
    const QString reference = QString::fromUtf8(in.readAll());
    QCOMPARE(actual, reference);
}

// The captures of expected-differences.txt: name -> category (E1..E7)
struct ExpectedDifferences
{
    QHash<QString, QString> category;
    QStringList problems; // malformed lines
};

ExpectedDifferences readExpectedDifferences()
{
    ExpectedDifferences result;
    const QStringList lines =
        readText(corpusPath("expected-differences.txt")).split('\n');
    static const QRegularExpression format(
        QStringLiteral("^(\\S+) (E[1-7]) (\\S.*)$"));
    for (const QString &raw : lines) {
        const QString line = raw.trimmed();
        if (line.isEmpty() || line.startsWith('#'))
            continue;
        const QRegularExpressionMatch m = format.match(line);
        if (!m.hasMatch())
            result.problems << line;
        else
            result.category.insert(m.captured(1), m.captured(2));
    }
    return result;
}

} // namespace

class TestCaptureCorpus : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void allCapturesHaveExpectations();
    void legacyMatchesReference_data();
    void legacyMatchesReference();
    void rustMatchesReference_data();
    void rustMatchesReference();
    void pdmlRustMatchesLegacy_data();
    void pdmlRustMatchesLegacy();
    void pdmlDiffIsQuiet_data();
    void pdmlDiffIsQuiet();
    void referencesAgree_data();
    void referencesAgree();
    void expectedDifferencesNameCaptures();

private:
    QString tshark_;
    QString gzip_;
};

void TestCaptureCorpus::initTestCase()
{
    OstProtocolManager = new ProtocolManager();

    tshark_ = findTool("OST_TEST_TSHARK", "tshark",
                       "C:/Program Files/Wireshark");
    gzip_ = findTool("OST_TEST_GZIP", "gzip", "C:/Program Files/Git/usr/bin");
    OstProtoLib::setExternalApplicationPaths(tshark_, gzip_);
    qInfo("tshark: %s", tshark_.isEmpty() ? "not found" : qPrintable(tshark_));
    qInfo("gzip: %s", gzip_.isEmpty() ? "not found" : qPrintable(gzip_));
}

void TestCaptureCorpus::allCapturesHaveExpectations()
{
    const QStringList captures = captureNames();
    QCOMPARE(captures.size(), 44);

    for (const QString &name : captures) {
        const QString expectPath = corpusPath(name + ".expect");
        QVERIFY2(QFile::exists(expectPath),
                 qPrintable(name + " has no .expect"));

        QFile f(expectPath);
        QVERIFY2(f.open(QIODevice::ReadOnly), qPrintable(expectPath));
        const QStringList lines = QString::fromUtf8(f.readAll()).split('\n');
        QString last;
        for (const QString &line : lines) {
            if (!line.trimmed().isEmpty())
                last = line;
        }
        QVERIFY2(last.startsWith("end "),
                 qPrintable(name + ".expect does not end with an end line"));
    }
}

// The tools the current importer runs for a capture: gzip for a .gz, tshark
// for PCAPNG (inside the .gz too)
static QString toolsOf(const QString &name)
{
    QStringList tools;
    if (name.endsWith(".gz"))
        tools << "gzip";
    if (name.contains(".pcapng"))
        tools << "tshark";
    return tools.isEmpty() ? QStringLiteral("none") : tools.join(',');
}

void TestCaptureCorpus::legacyMatchesReference_data()
{
    QTest::addColumn<QString>("name");
    QTest::addColumn<QString>("tools");

    const QStringList names = captureNames();
    for (const QString &name : names)
        QTest::newRow(qPrintable(name)) << name << toolsOf(name);
    // Qt Test aborts a test function that has no rows at all
    if (names.isEmpty())
        QTest::newRow("no captures") << QString() << QStringLiteral("none");
}

void TestCaptureCorpus::legacyMatchesReference()
{
    QFETCH(QString, name);
    QFETCH(QString, tools);

    QVERIFY2(!name.isEmpty(), "there are no captures in the corpus");
    if (tools.contains("tshark") && tshark_.isEmpty())
        QSKIP("tshark not found");
    if (tools.contains("gzip") && gzip_.isEmpty())
        QSKIP("gzip not found");

    PcapFileFormat fmt;
    fmt.setImportOptions({{"ViaPdml", false}, {"DoDiff", false},
                          {"UseLegacyImporter", true}});
    OstProto::StreamConfigList streams;
    QString error;
    const bool ok = fmt.open(corpusPath(name), streams, error);
    // A tshark that ends with an error after writing the PCAP now leaves a
    // warning (OST-112); the references were made when 1.3.0 said nothing
    const QString actual =
        QStringLiteral("tools %1\n").arg(tools)
        + dumpImport(ok, ok ? QString() : error, streams);

    checkReference(QStringLiteral("legacy"), name, actual);
}

void TestCaptureCorpus::rustMatchesReference_data()
{
    QTest::addColumn<QString>("name");

    const QStringList names = captureNames();
    for (const QString &name : names)
        QTest::newRow(qPrintable(name)) << name;
    if (names.isEmpty())
        QTest::newRow("no captures") << QString();
}

// The Rust importer needs no external tool for a capture it reads, so no row
// is skipped
void TestCaptureCorpus::rustMatchesReference()
{
    QFETCH(QString, name);
    QVERIFY2(!name.isEmpty(), "there are no captures in the corpus");

    PcapFileFormat fmt;
    fmt.setImportOptions({{"ViaPdml", false}, {"DoDiff", false}});
    OstProto::StreamConfigList streams;
    QString error;
    const bool ok = fmt.open(corpusPath(name), streams, error);

    checkReference(QStringLiteral("rust"), name,
                   dumpImport(ok, error, streams));
}

void TestCaptureCorpus::pdmlRustMatchesLegacy_data()
{
    QTest::addColumn<QString>("name");

    // the captures that need no tool for the current importer and that it
    // reads (the PDML path needs the packets of a capture it can read)
    int rows = 0;
    for (const QString &name : captureNames()) {
        if (toolsOf(name) != "none")
            continue;
        if (!readText(corpusPath("legacy/" + name + ".txt"))
                 .contains("\nresult ok\n"))
            continue;
        QTest::newRow(qPrintable(name)) << name;
        rows++;
    }
    if (rows == 0)
        QTest::newRow("no captures") << QString();
}

// With Intelligent Import, the Rust reader only gives the bytes of the packets
// to the PDML reader, and the result is the one of the previous importer.
// dumpImport() hashes the first protocol of a stream, which for a PDML stream
// is not a hex dump: the streams are compared as well.
void TestCaptureCorpus::pdmlRustMatchesLegacy()
{
    QFETCH(QString, name);
    QVERIFY2(!name.isEmpty(), "there are no captures in the corpus");
    if (tshark_.isEmpty())
        QSKIP("tshark not found");

    QString dumps[2];
    std::string bytes[2];
    int count[2];
    for (int i = 0; i < 2; i++) {
        PcapFileFormat fmt;
        fmt.setImportOptions({{"ViaPdml", true}, {"DoDiff", false},
                              {"UseLegacyImporter", i == 0}});
        OstProto::StreamConfigList streams;
        QString error;
        const bool ok = fmt.open(corpusPath(name), streams, error);
        QVERIFY2(ok, qPrintable(error));

        // dumpImport() reads protocol(0) of every stream: a PDML stream may
        // have none (a zero-length packet)
        bool dumpable = true;
        for (int s = 0; s < streams.stream_size(); s++)
            dumpable = dumpable && streams.stream(s).protocol_size() > 0;
        if (dumpable)
            dumps[i] = dumpImport(ok, error, streams);
        count[i] = streams.stream_size();
        // partial: the list has no port_id, a required field
        bytes[i] = streams.SerializePartialAsString();
    }

    QCOMPARE(dumps[1], dumps[0]);
    QCOMPARE(count[1], count[0]);
    QVERIFY2(bytes[1] == bytes[0],
             "the streams differ between the previous importer and Rust");
}

void TestCaptureCorpus::pdmlDiffIsQuiet_data()
{
    QTest::addColumn<bool>("rust");
    QTest::addColumn<QString>("name");

    // the PCAPNG goes through the conversion by tshark on the previous path,
    // and the diff reads the converted file again
    for (const QString &name :
         {QStringLiteral("pcap-le-usec.pcap"),
          QStringLiteral("pcapng-le-single.pcapng")}) {
        QTest::newRow(qPrintable("rust " + name)) << true << name;
        QTest::newRow(qPrintable("legacy " + name)) << false << name;
    }
}

// "Do a diff after import" with the real tshark: what it describes of a
// capture it dissects whole is the capture, byte for byte
void TestCaptureCorpus::pdmlDiffIsQuiet()
{
    QFETCH(bool, rust);
    QFETCH(QString, name);
    if (tshark_.isEmpty())
        QSKIP("tshark not found");

    PcapFileFormat fmt;
    fmt.setImportOptions({{"ViaPdml", true}, {"DoDiff", true},
                          {"UseLegacyImporter", !rust}});
    OstProto::StreamConfigList streams;
    QString error;
    const bool ok = fmt.open(corpusPath(name), streams, error);
    QVERIFY2(ok, qPrintable(error));
    QVERIFY2(error.isEmpty(), qPrintable(error));
}

void TestCaptureCorpus::referencesAgree_data()
{
    rustMatchesReference_data();
}

// The two references of a capture are equal unless expected-differences.txt
// says why not; an entry whose capture no longer differs is an error too
void TestCaptureCorpus::referencesAgree()
{
    QFETCH(QString, name);
    QVERIFY2(!name.isEmpty(), "there are no captures in the corpus");

    const ExpectedDifferences expected = readExpectedDifferences();
    QVERIFY2(expected.problems.isEmpty(),
             qPrintable("malformed lines in expected-differences.txt: "
                        + expected.problems.join(" | ")));

    // the legacy reference starts with its "tools" line
    const QString legacyFull =
        readText(corpusPath("legacy/" + name + ".txt"));
    QVERIFY2(legacyFull.startsWith("tools "),
             qPrintable(name + ": no legacy reference"));
    const QString legacy = legacyFull.section('\n', 1);
    const QString rust = readText(corpusPath("rust/" + name + ".txt"));
    QVERIFY2(!rust.isEmpty(), qPrintable(name + ": no Rust reference"));

    if (legacy == rust) {
        QVERIFY2(!expected.category.contains(name),
                 qPrintable(name + " is in expected-differences.txt but "
                            "both importers agree now: remove the entry"));
    } else {
        QVERIFY2(expected.category.contains(name),
                 qPrintable(name + ": the importers differ and "
                            "expected-differences.txt does not say why"));
    }
}

void TestCaptureCorpus::expectedDifferencesNameCaptures()
{
    const ExpectedDifferences expected = readExpectedDifferences();
    QVERIFY2(expected.problems.isEmpty(),
             qPrintable("malformed lines in expected-differences.txt: "
                        + expected.problems.join(" | ")));
    const QStringList names = captureNames();
    for (auto it = expected.category.cbegin(); it != expected.category.cend();
         ++it)
        QVERIFY2(names.contains(it.key()),
                 qPrintable(it.key() + " is not a capture of the corpus"));
}

QTEST_GUILESS_MAIN(TestCaptureCorpus)
#include "tst_capturecorpus.moc"
