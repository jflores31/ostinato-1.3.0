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

// The CXX bridge of rust/crates/ost-ffi used directly, without the Qt adapter
// of common/capture: the version and a whole capture read through it.
#include <QDir>
#include <QtTest>

#include "ostcapture_ffi/lib.h"
#include "rust/cxx.h"

#include <cstdint>
#include <string>

#ifndef OST_CORPUS_DIR
#error "OST_CORPUS_DIR must name tests/corpus"
#endif

class TestRustFfi : public QObject
{
    Q_OBJECT

private slots:
    void versionIsOne();
    void rawBridgeReadsAPcap();
};

void TestRustFfi::versionIsOne()
{
    QCOMPARE(ostinato::capture::ffi_version(), 1u);
}

void TestRustFfi::rawBridgeReadsAPcap()
{
    using namespace ostinato::capture;

    const std::string path = QDir(QStringLiteral(OST_CORPUS_DIR))
                                 .filePath("pcap-le-usec.pcap")
                                 .toUtf8()
                                 .toStdString();
    const OpenOptions options{262144u, 4294967296ULL};
    rust::Box<CaptureReader> reader = open(rust::Str(path), options);

    PacketBatch batch = next_batch(*reader, 65536, 0);
    QCOMPARE(batch.packets.size(), std::size_t(3));
    std::size_t total = 0;
    for (const PacketMeta &p : batch.packets)
        total += p.captured_len;
    QCOMPARE(batch.data.size(), total);

    batch = next_batch(*reader, 65536, 0);
    QVERIFY(batch.status == BatchStatus::Eof);
    QCOMPARE(batch.packets.size(), std::size_t(0));
}

QTEST_GUILESS_MAIN(TestRustFfi)
#include "tst_rustffi.moc"
