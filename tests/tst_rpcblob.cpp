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

// Length limit and bounded copy of the binary blob that drone sends in reply
// to an RPC call (rpc/rpcblob.h): exactly the declared number of bytes, and
// never more than the header can declare.
#include "rpcblob.h"

#include <QBuffer>
#include <QtTest>

namespace {

QByteArray pattern(int size)
{
    QByteArray data(size, Qt::Uninitialized);
    for (int i = 0; i < size; i++)
        data[i] = char((i * 31 + i / 251) & 0xFF);
    return data;
}

} // namespace

class TestRpcBlob : public QObject
{
    Q_OBJECT

private slots:
    void lengthLimit_data();
    void lengthLimit();
    void copiesWholeBlob();
    void stopsAtDeclaredLength();
    void shortBlobReturnsWhatItHad();
    void startsFromTheBeginning();
    void writeFailureStops();
    void emptyBlob();
};

void TestRpcBlob::lengthLimit_data()
{
    QTest::addColumn<qint64>("len");
    QTest::addColumn<bool>("acceptable");

    QTest::newRow("zero") << qint64(0) << true;
    QTest::newRow("one") << qint64(1) << true;
    QTest::newRow("max 32 bits") << qint64(0xFFFFFFFF) << true;
    QTest::newRow("max 32 bits + 1") << qint64(0x100000000) << false;
    QTest::newRow("negative") << qint64(-1) << false;
}

void TestRpcBlob::lengthLimit()
{
    QFETCH(qint64, len);
    QFETCH(bool, acceptable);

    QCOMPARE(rpcBlobLengthAcceptable(len), acceptable);
}

void TestRpcBlob::copiesWholeBlob()
{
    const QByteArray data = pattern(200000);
    QBuffer blob;
    blob.setData(data);
    QVERIFY(blob.open(QIODevice::ReadOnly));
    QBuffer out;
    QVERIFY(out.open(QIODevice::WriteOnly));

    QCOMPARE(rpcCopyBlobBody(&blob, &out, data.size()), qint64(200000));
    QCOMPARE(out.data(), data);
}

void TestRpcBlob::stopsAtDeclaredLength()
{
    const QByteArray data = pattern(300);
    QBuffer blob;
    blob.setData(data);
    QVERIFY(blob.open(QIODevice::ReadOnly));
    QBuffer out;
    QVERIFY(out.open(QIODevice::WriteOnly));

    QCOMPARE(rpcCopyBlobBody(&blob, &out, 100), qint64(100));
    QCOMPARE(out.data(), data.left(100));
}

void TestRpcBlob::shortBlobReturnsWhatItHad()
{
    const QByteArray data = pattern(50);
    QBuffer blob;
    blob.setData(data);
    QVERIFY(blob.open(QIODevice::ReadOnly));
    QBuffer out;
    QVERIFY(out.open(QIODevice::WriteOnly));

    QCOMPARE(rpcCopyBlobBody(&blob, &out, 100), qint64(50));
    QCOMPARE(out.data(), data);
}

void TestRpcBlob::startsFromTheBeginning()
{
    const QByteArray data = pattern(1000);
    QBuffer blob;
    blob.setData(data);
    QVERIFY(blob.open(QIODevice::ReadOnly));
    QVERIFY(blob.seek(blob.size()));
    QVERIFY(blob.atEnd());
    QBuffer out;
    QVERIFY(out.open(QIODevice::WriteOnly));

    QCOMPARE(rpcCopyBlobBody(&blob, &out, data.size()), qint64(1000));
    QCOMPARE(out.data(), data);
}

void TestRpcBlob::writeFailureStops()
{
    const QByteArray data = pattern(1000);
    QBuffer blob;
    blob.setData(data);
    QVERIFY(blob.open(QIODevice::ReadOnly));
    QBuffer out;
    QVERIFY(out.open(QIODevice::ReadOnly));

    QCOMPARE(rpcCopyBlobBody(&blob, &out, data.size()), qint64(0));
}

void TestRpcBlob::emptyBlob()
{
    QBuffer blob;
    QVERIFY(blob.open(QIODevice::ReadOnly));
    QBuffer out;
    QVERIFY(out.open(QIODevice::WriteOnly));

    QCOMPARE(rpcCopyBlobBody(&blob, &out, 0), qint64(0));
    QVERIFY(out.data().isEmpty());
}

QTEST_APPLESS_MAIN(TestRpcBlob)

#include "tst_rpcblob.moc"
