// PCAP import (direct path, no tshark): valid files in both byte orders and
// time resolutions, and clear errors instead of out-of-bounds reads or huge
// allocations for truncated or corrupt files. Fixtures are generated here.
#include "hexdump.pb.h"
#include "pcapfileformat.h"
#include "protocolmanager.h"
#include "streambase.h"

#include <QTemporaryDir>
#include <QtTest>

extern ProtocolManager *OstProtocolManager;

namespace {

struct Record
{
    quint32 tsSec;
    quint32 tsUsec;
    quint32 inclLen;
    quint32 origLen;
    QByteArray data;
};

Record record(quint32 sec, quint32 usec, int len)
{
    QByteArray data(len, '\0');
    for (int i = 0; i < len; i++)
        data[i] = char(i * 7 + len);
    return {sec, usec, quint32(len), quint32(len), data};
}

} // namespace

class TestPcapImport : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase_data();
    void initTestCase();

    void validLittleEndianUsec();
    void validBigEndianNsec();
    void truncatedFileHeader();
    void truncatedPacketHeader();
    void truncatedPacketData();
    void inclLenAboveSnapLen();
    void hugeSnapLen();
    void packetAboveMaxImportSnapLen();
    void decreasingTimestamps();
    void unsupportedLinktype();
    void reopenAfterTruncatedFile();
    void saveAfterFailedImport();
    void zeroSnapLen();
    void truncatedMagic();

private:
    QString writeHeader(const QString &name, quint32 magic,
                        QDataStream::ByteOrder order, quint32 snapLen,
                        quint32 network, const QList<Record> &records,
                        int dataBytesOfLast = -1);
    QString writeRaw(const QString &name, const QByteArray &bytes);
    bool importFile(PcapFileFormat &fmt, const QString &path,
                    OstProto::StreamConfigList &streams, QString &error);
    static QByteArray content(const OstProto::StreamConfigList &streams,
                              int index);

    QTemporaryDir dir_;
};

// Every test runs with the current importer and with the Rust one (Preview)
void TestPcapImport::initTestCase_data()
{
    QTest::addColumn<bool>("rustPreview");
    QTest::newRow("legacy") << false;
    QTest::newRow("rust") << true;
}

void TestPcapImport::initTestCase()
{
    QVERIFY(dir_.isValid());
    OstProtocolManager = new ProtocolManager();
}

QString TestPcapImport::writeRaw(const QString &name, const QByteArray &bytes)
{
    const QString path = dir_.filePath(name);
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly))
        qFatal("cannot create %s", qPrintable(path));
    f.write(bytes);
    return path;
}

// dataBytesOfLast >= 0 writes only that many data bytes of the last record
QString TestPcapImport::writeHeader(const QString &name, quint32 magic,
                                    QDataStream::ByteOrder order,
                                    quint32 snapLen, quint32 network,
                                    const QList<Record> &records,
                                    int dataBytesOfLast)
{
    QByteArray bytes;
    QDataStream out(&bytes, QIODevice::WriteOnly);
    out.setByteOrder(order);
    out << magic << quint16(2) << quint16(4) << qint32(0) << quint32(0)
        << snapLen << network;
    for (int i = 0; i < records.size(); i++) {
        const Record &r = records.at(i);
        out << r.tsSec << r.tsUsec << r.inclLen << r.origLen;
        QByteArray data = r.data;
        if (i == records.size() - 1 && dataBytesOfLast >= 0)
            data.truncate(dataBytesOfLast);
        out.writeRawData(data.constData(), data.size());
    }
    return writeRaw(name, bytes);
}

bool TestPcapImport::importFile(PcapFileFormat &fmt, const QString &path,
                                OstProto::StreamConfigList &streams,
                                QString &error)
{
    QFETCH_GLOBAL(bool, rustPreview);
    fmt.setImportOptions({{"ViaPdml", false}, {"DoDiff", false},
                          {"RustPreview", rustPreview}});
    return fmt.open(path, streams, error);
}

QByteArray TestPcapImport::content(const OstProto::StreamConfigList &streams,
                                   int index)
{
    const std::string &c = streams.stream(index)
                               .protocol(0)
                               .GetExtension(OstProto::hexDump)
                               .content();
    return QByteArray(c.data(), int(c.size()));
}

void TestPcapImport::validLittleEndianUsec()
{
    const Record r1 = record(1, 0, 60);
    const Record r2 = record(1, 1000, 70);
    const QString path = writeHeader("le.pcap", 0xa1b2c3d4,
            QDataStream::LittleEndian, 65535, 1, {r1, r2});

    PcapFileFormat fmt;
    OstProto::StreamConfigList streams;
    QString error;
    QVERIFY2(importFile(fmt, path, streams, error), qPrintable(error));
    QCOMPARE(streams.stream_size(), 2);
    QCOMPARE(streams.stream(0).core().frame_len(), 64u);
    QCOMPARE(streams.stream(1).core().frame_len(), 74u);
    QCOMPARE(content(streams, 0), r1.data);
    QCOMPARE(content(streams, 1), r2.data);
    QCOMPARE(streams.stream(0).control().packets_per_sec(), 1000.0);
}

void TestPcapImport::validBigEndianNsec()
{
    const Record r1 = record(1, 0, 60);
    const Record r2 = record(1, 500000, 70);
    const QString path = writeHeader("be.pcap", 0xa1b23c4d,
            QDataStream::BigEndian, 65535, 1, {r1, r2});

    PcapFileFormat fmt;
    OstProto::StreamConfigList streams;
    QString error;
    QVERIFY2(importFile(fmt, path, streams, error), qPrintable(error));
    QCOMPARE(streams.stream_size(), 2);
    QCOMPARE(streams.stream(0).control().packets_per_sec(), 2000.0);
    QCOMPARE(streams.stream(0).core().frame_len(), 64u);
    QCOMPARE(streams.stream(1).core().frame_len(), 74u);
    QCOMPARE(content(streams, 1), r2.data);
}

void TestPcapImport::truncatedFileHeader()
{
    QByteArray bytes;
    QDataStream out(&bytes, QIODevice::WriteOnly);
    out.setByteOrder(QDataStream::LittleEndian);
    out << quint32(0xa1b2c3d4);
    bytes.append(QByteArray(6, '\0'));
    QCOMPARE(bytes.size(), 10);
    const QString path = writeRaw("short.pcap", bytes);

    PcapFileFormat fmt;
    OstProto::StreamConfigList streams;
    QString error;
    QVERIFY(!importFile(fmt, path, streams, error));
    QVERIFY2(error.contains("too short"), qPrintable(error));
}

void TestPcapImport::truncatedPacketHeader()
{
    QByteArray bytes;
    {
        const QString base = writeHeader("hdr.pcap", 0xa1b2c3d4,
                QDataStream::LittleEndian, 65535, 1, {});
        QFile f(base);
        QVERIFY(f.open(QIODevice::ReadOnly));
        bytes = f.readAll();
    }
    bytes.append(QByteArray(8, '\1'));
    const QString path = writeRaw("hdr8.pcap", bytes);

    PcapFileFormat fmt;
    OstProto::StreamConfigList streams;
    QString error;
    QVERIFY(!importFile(fmt, path, streams, error));
    QVERIFY2(error.contains("Truncated packet header"), qPrintable(error));
}

void TestPcapImport::truncatedPacketData()
{
    Record r = record(1, 0, 100);
    const QString path = writeHeader("data.pcap", 0xa1b2c3d4,
            QDataStream::LittleEndian, 65535, 1, {r}, 40);

    PcapFileFormat fmt;
    OstProto::StreamConfigList streams;
    QString error;
    QVERIFY(!importFile(fmt, path, streams, error));
    QVERIFY2(error.contains("Truncated packet data"), qPrintable(error));
}

void TestPcapImport::inclLenAboveSnapLen()
{
    const QString path = writeHeader("snap.pcap", 0xa1b2c3d4,
            QDataStream::LittleEndian, 64, 1, {record(1, 0, 100)});

    PcapFileFormat fmt;
    OstProto::StreamConfigList streams;
    QString error;
    QVERIFY(!importFile(fmt, path, streams, error));
    QVERIFY2(error.contains("snapshot length"), qPrintable(error));
}

void TestPcapImport::hugeSnapLen()
{
    const QString path = writeHeader("huge.pcap", 0xa1b2c3d4,
            QDataStream::LittleEndian, 0xFFFFFFFFu, 1, {record(1, 0, 60)});

    PcapFileFormat fmt;
    OstProto::StreamConfigList streams;
    QString error;
    QVERIFY2(importFile(fmt, path, streams, error), qPrintable(error));
    QCOMPARE(streams.stream_size(), 1);
    QCOMPARE(streams.stream(0).core().frame_len(), 64u);
}

void TestPcapImport::packetAboveMaxImportSnapLen()
{
    Record r = record(1, 0, 0);
    r.inclLen = PcapFileFormat::kMaxImportSnapLen + 1;
    r.origLen = r.inclLen;
    const QString path = writeHeader("max.pcap", 0xa1b2c3d4,
            QDataStream::LittleEndian, 0xFFFFFFFFu, 1, {r});

    PcapFileFormat fmt;
    OstProto::StreamConfigList streams;
    QString error;
    QVERIFY(!importFile(fmt, path, streams, error));
    QVERIFY2(error.contains("maximum"), qPrintable(error));
}

void TestPcapImport::decreasingTimestamps()
{
    const QString path = writeHeader("dec.pcap", 0xa1b2c3d4,
            QDataStream::LittleEndian, 65535, 1,
            {record(10, 0, 60), record(5, 0, 60), record(5, 500, 60)});

    PcapFileFormat fmt;
    OstProto::StreamConfigList streams;
    QString error;
    QVERIFY2(importFile(fmt, path, streams, error), qPrintable(error));
    QCOMPARE(streams.stream_size(), 3);
    QVERIFY(!streams.stream(0).control().has_packets_per_sec());
    QCOMPARE(streams.stream(1).control().packets_per_sec(), 2000.0);
}

void TestPcapImport::unsupportedLinktype()
{
    const QString path = writeHeader("dlt105.pcap", 0xa1b2c3d4,
            QDataStream::LittleEndian, 65535, 105, {record(1, 0, 60)});

    PcapFileFormat fmt;
    OstProto::StreamConfigList streams;
    QString error;
    QVERIFY(!importFile(fmt, path, streams, error));
    QVERIFY2(error.contains("105"), qPrintable(error));
}

void TestPcapImport::reopenAfterTruncatedFile()
{
    const QString bad = writeHeader("bad.pcap", 0xa1b2c3d4,
            QDataStream::LittleEndian, 65535, 1, {record(1, 0, 100)}, 40);
    const QString good = writeHeader("good.pcap", 0xa1b2c3d4,
            QDataStream::LittleEndian, 65535, 1,
            {record(1, 0, 60), record(1, 1000, 70)});

    PcapFileFormat fmt;
    {
        OstProto::StreamConfigList streams;
        QString error;
        QVERIFY(!importFile(fmt, bad, streams, error));
    }
    {
        OstProto::StreamConfigList streams;
        QString error;
        QVERIFY2(importFile(fmt, good, streams, error), qPrintable(error));
        QCOMPARE(streams.stream_size(), 2);
    }
}

void TestPcapImport::saveAfterFailedImport()
{
    const Record r1 = record(1, 0, 60);
    const Record r2 = record(1, 1000, 70);
    const QString good = writeHeader("good2.pcap", 0xa1b2c3d4,
            QDataStream::LittleEndian, 65535, 1, {r1, r2});
    const QString bad = writeHeader("bad2.pcap", 0xa1b2c3d4,
            QDataStream::LittleEndian, 65535, 1, {record(1, 0, 100)}, 40);
    const QString out = dir_.filePath("saved.pcap");

    PcapFileFormat fmt;
    OstProto::StreamConfigList streams;
    QString error;
    QVERIFY2(importFile(fmt, good, streams, error), qPrintable(error));
    QCOMPARE(streams.stream_size(), 2);

    {
        OstProto::StreamConfigList badStreams;
        QString badError;
        QVERIFY(!importFile(fmt, bad, badStreams, badError));
    }

    QVERIFY2(fmt.save(streams, out, error), qPrintable(error));

    PcapFileFormat fmt2;
    OstProto::StreamConfigList reread;
    QVERIFY2(importFile(fmt2, out, reread, error), qPrintable(error));
    QCOMPARE(reread.stream_size(), 2);
    QCOMPARE(reread.stream(0).core().frame_len(), 64u);
    QCOMPARE(reread.stream(1).core().frame_len(), 74u);
    QCOMPARE(content(reread, 0), r1.data);
    QCOMPARE(content(reread, 1), r2.data);
}

void TestPcapImport::zeroSnapLen()
{
    const QString path = writeHeader("zero.pcap", 0xa1b2c3d4,
            QDataStream::LittleEndian, 0, 1,
            {record(1, 0, 60), record(1, 1000, 70)});

    PcapFileFormat fmt;
    OstProto::StreamConfigList streams;
    QString error;
    QVERIFY2(importFile(fmt, path, streams, error), qPrintable(error));
    QCOMPARE(streams.stream_size(), 2);
    QCOMPARE(streams.stream(0).core().frame_len(), 64u);
    QCOMPARE(streams.stream(1).core().frame_len(), 74u);
}

void TestPcapImport::truncatedMagic()
{
    // 2 bytes: not the gzip magic, and too few for the 4-byte pcap magic
    const QString path = writeRaw("magic2.pcap", QByteArray("\xa1\xb2", 2));

    PcapFileFormat fmt;
    OstProto::StreamConfigList streams;
    QString error;
    QVERIFY(!importFile(fmt, path, streams, error));
    QVERIFY2(error.contains("too short"), qPrintable(error));
}

QTEST_GUILESS_MAIN(TestPcapImport)
#include "tst_pcapimport.moc"
