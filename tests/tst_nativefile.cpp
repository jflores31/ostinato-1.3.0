/*
Copyright (C) 2010 Srivats P.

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

// Native files (common/nativefileformat.*) that lie about their size: they are
// refused, and nothing is read past the end of the file

#include "crc32c.h"
#include "nativefileformat.h"

#include <QTemporaryDir>
#include <QTest>
#include <QtEndian>

namespace {

// magic, meta data (key, length and message as given), content, and the
// checksum of all of it: anybody can compute a right one
QByteArray nativeFile(const QByteArray &meta, const QByteArray &content = {})
{
    QByteArray buf = QByteArray::fromHex("120aa7b74f5354494e41544f") + meta
                     + content + QByteArray("\x7d\0\0\0\0", 5);
    const quint32 crc = checksumCrc32C(
        reinterpret_cast<quint8 *>(buf.data()), uint(buf.size()));
    qToLittleEndian(crc, buf.data() + buf.size() - 4);
    return buf;
}

QByteArray metaData(const std::string &revision = "1")
{
    OstProto::FileMetaData data;
    data.set_file_type(OstProto::kStreamsFileType);
    data.set_format_version_major(0);
    data.set_format_version_minor(2);
    data.set_format_version_revision(4);
    data.set_generator_name("test");
    data.set_generator_version("1");
    data.set_generator_revision(revision);
    return QByteArray::fromStdString(data.SerializeAsString());
}

// The meta data field: its key, 'length' as written in the file, and 'data'
QByteArray field(const QByteArray &length, const QByteArray &data,
                 char key = 0x1a)
{
    return QByteArray(1, key) + length + data;
}

QByteArray varint(quint32 value)
{
    QByteArray bytes;
    while (value > 0x7f) {
        bytes += char(0x80 | (value & 0x7f));
        value >>= 7;
    }
    bytes += char(value);
    return bytes;
}

// The content of a streams file with one stream, of id 7
QByteArray oneStream()
{
    OstProto::FileContent content;
    auto *streams = content.mutable_matter()->mutable_streams();
    streams->mutable_port_id()->set_id(0);
    streams->add_stream()->mutable_stream_id()->set_id(7);
    return QByteArray::fromStdString(content.SerializeAsString());
}

} // namespace

class TestNativeFile : public QObject
{
    Q_OBJECT

    QTemporaryDir dir_;

    QString write(const QByteArray &bytes)
    {
        QFile file(dir_.filePath("streams.ostm"));
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)
                || file.write(bytes) != bytes.size())
            qFatal("cannot write the test file");
        return file.fileName();
    }

    static bool open(const QString &fileName, QString &error,
                     OstProto::FileContent *read = nullptr)
    {
        OstProto::FileMeta meta;
        OstProto::FileContent content;
        return NativeFileFormat().open(fileName, OstProto::kStreamsFileType,
                                       meta, read ? *read : content, error);
    }

    // The file opens and what follows 'data', its meta data, is read
    void opensWithItsContent(const QByteArray &data)
    {
        const QString fileName = write(
            nativeFile(field(varint(data.size()), data), oneStream()));
        OstProto::FileContent content;
        QString error;
        QVERIFY2(open(fileName, error, &content), qPrintable(error));
        QCOMPARE(content.matter().streams().stream_size(), 1);
        QCOMPARE(content.matter().streams().stream(0).stream_id().id(), 7u);
        QVERIFY(NativeFileFormat().isNativeFileFormat(
            fileName, OstProto::kStreamsFileType));
    }

private slots:
    void savedFileOpens()
    {
        const QString fileName = dir_.filePath("saved.ostm");
        const OstProto::FileContent content;
        QString error;
        QVERIFY(NativeFileFormat().save(OstProto::kStreamsFileType, content,
                                        fileName, error));
        QVERIFY2(open(fileName, error), qPrintable(error));
        QVERIFY(NativeFileFormat().isNativeFileFormat(
            fileName, OstProto::kStreamsFileType));
        QVERIFY(!NativeFileFormat().isNativeFileFormat(
            fileName, OstProto::kSessionFileType));
    }

    // The helpers above write a file that opens
    void handMadeFileOpens()
    {
        const QByteArray data = metaData();
        QString error;
        QVERIFY2(open(write(nativeFile(field(varint(data.size()), data))),
                      error),
                 qPrintable(error));
    }

    void hugeFileRefused()
    {
        QFile file(dir_.filePath("huge.ostm"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.resize((qint64(1) << 30) + 1));
        file.close();
        QString error;
        QVERIFY(!open(file.fileName(), error));
        QVERIFY2(error.contains("larger than 1 GiB"), qPrintable(error));
        QVERIFY(file.remove());
    }

    void shorterThanTheMagicIsNotNative()
    {
        const QString fileName = write(QByteArray("\x12\x0a\xa7", 3));
        QVERIFY(!NativeFileFormat().isNativeFileFormat(
            fileName, OstProto::kStreamsFileType));
        QString error;
        QVERIFY(!open(fileName, error));
    }

    void hostileMetadataSize_data()
    {
        QTest::addColumn<QByteArray>("meta");
        QTest::addColumn<QString>("where");
        const QString metaError("meta data");
        const QByteArray data = metaData();
        const quint32 size = quint32(data.size());
        // what follows the length in the file: the message and the checksum
        const quint32 remaining = size + 5;

        QTest::newRow("length 0") << field(varint(0), data) << metaError;
        QTest::newRow("one byte past the end")
            << field(varint(remaining + 1), data) << metaError;
        QTest::newRow("0x7fffffff")
            << field(varint(0x7fffffff), data) << metaError;
        QTest::newRow("0xffffffff")
            << field(varint(0xffffffff), data) << metaError;
        QTest::newRow("varint of 10 bytes")
            << field(char(0x80 | size) + QByteArray(8, '\x80') + '\0', data)
            << metaError;
        QTest::newRow("another key")
            << field(varint(size), data, 0x12) << metaError;
        // the checksum reads as one more field of the meta data
        QTest::newRow("takes the checksum")
            << field(varint(remaining), data) << QString("contents");
    }

    void hostileMetadataSize()
    {
        QFETCH(QByteArray, meta);
        QFETCH(QString, where);
        const QString fileName = write(nativeFile(meta));
        QString error;
        QVERIFY(!open(fileName, error));
        QVERIFY2(error.endsWith(where), qPrintable(error));
        // only the meta data says whether a file is native
        QCOMPARE(NativeFileFormat().isNativeFileFormat(
                     fileName, OstProto::kStreamsFileType),
                 where == "contents");
    }

    // Meta data of 128 bytes or more has a length of 2 bytes
    void longMetadataOpens()
    {
        opensWithItsContent(metaData(std::string(200, 'r')));
    }

    // A file_type of -1 after the right one is kept as an unknown field, and is
    // written again 5 bytes longer than it is in the file
    void unknownFieldsInMetadata()
    {
        opensWithItsContent(
            metaData() + QByteArray::fromHex("08ffffffff0f").repeated(3));
    }
};

QTEST_GUILESS_MAIN(TestNativeFile)
#include "tst_nativefile.moc"
