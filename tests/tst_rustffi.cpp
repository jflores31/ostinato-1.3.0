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

// Smoke test of the CXX bridge of rust/crates/ost-ffi: version, a Vec of
// shared structs inside a shared struct, and Result -> rust::Error.

#include <QtTest>

#include "ostcapture_ffi/lib.h"
#include "rust/cxx.h"

#include <cstdint>
#include <exception>

class TestRustFfi : public QObject
{
    Q_OBJECT

private slots:
    void versionIsOne();
    void vecOfSharedStructsCrossesBridge();
    void countIsClamped();
    void errorBecomesRustError();
};

void TestRustFfi::versionIsOne()
{
    QCOMPARE(ostinato::capture::ffi_version(), 1u);
}

void TestRustFfi::vecOfSharedStructsCrossesBridge()
{
    const ostinato::capture::SmokeBatch batch =
        ostinato::capture::smoke_batch(3);

    QCOMPARE(batch.items.size(), std::size_t(3));
    QCOMPARE(batch.items[2].index, std::uint32_t(2));
    QCOMPARE(batch.items[2].value, std::uint64_t(6));
    QCOMPARE(batch.data.size(), std::size_t(3));
    QCOMPARE(batch.data[1], std::uint8_t(1));
}

void TestRustFfi::countIsClamped()
{
    const ostinato::capture::SmokeBatch batch =
        ostinato::capture::smoke_batch(100000);

    QCOMPARE(batch.items.size(), std::size_t(1024));
}

void TestRustFfi::errorBecomesRustError()
{
    QCOMPARE(ostinato::capture::smoke_checked(false), std::uint32_t(42));

    try {
        ostinato::capture::smoke_checked(true);
    } catch (const rust::Error &e) {
        QVERIFY2(QString::fromUtf8(e.what()).contains("smoke failure"),
                 e.what());
        return;
    }
    QFAIL("smoke_checked(true) did not throw rust::Error");
}

QTEST_GUILESS_MAIN(TestRustFfi)
#include "tst_rustffi.moc"
