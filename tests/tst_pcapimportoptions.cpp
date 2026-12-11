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

// The PCAP import options dialog: the Rust Preview and comparison check boxes,
// the states they get from "Intelligent Import (via PDML)" and from each other,
// and the options the dialog stores.
#include "pcapfileformat.h"

#include <QApplication>
#include <QtTest>

class TestPcapImportOptions : public QObject
{
    Q_OBJECT

private slots:
    void rustPreviewOffByDefault();
    void uncheckingPdmlEnablesRust();
    void pdmlKeepsRustPreviewEnabled();
    void uncheckingRustDisablesCompare();
    void acceptStoresOptions();
};

namespace {

// The dialog deletes itself on close: here it lives on the stack
void keepOnStack(PcapImportOptionsDialog &dialog)
{
    dialog.setAttribute(Qt::WA_DeleteOnClose, false);
}

} // namespace

void TestPcapImportOptions::rustPreviewOffByDefault()
{
    QVariantMap options{{"ViaPdml", true}};
    PcapImportOptionsDialog dialog(&options);
    keepOnStack(dialog);

    QVERIFY(dialog.viaPdml->isChecked());
    QVERIFY(!dialog.rustPreview->isChecked());
    QVERIFY(dialog.rustPreview->isEnabled());
    QVERIFY(!dialog.compareWithLegacy->isChecked());
    QVERIFY(!dialog.compareWithLegacy->isEnabled());
}

void TestPcapImportOptions::uncheckingPdmlEnablesRust()
{
    QVariantMap options{{"ViaPdml", true}};
    PcapImportOptionsDialog dialog(&options);
    keepOnStack(dialog);

    dialog.viaPdml->setChecked(false);
    QVERIFY(dialog.rustPreview->isEnabled());
    QVERIFY(!dialog.rustPreview->isChecked());
    QVERIFY(!dialog.compareWithLegacy->isEnabled());
    QVERIFY(!dialog.compareWithLegacy->isChecked());

    dialog.rustPreview->setChecked(true);
    QVERIFY(dialog.compareWithLegacy->isEnabled());
}

// With Intelligent Import tshark dissects and Rust only reads the bytes, so
// the Preview stays available; the comparison is for the direct path only
void TestPcapImportOptions::pdmlKeepsRustPreviewEnabled()
{
    QVariantMap options{{"ViaPdml", false},
                        {"RustPreview", true},
                        {"CompareWithLegacy", true}};
    PcapImportOptionsDialog dialog(&options);
    keepOnStack(dialog);
    QVERIFY(dialog.rustPreview->isChecked());
    QVERIFY(dialog.compareWithLegacy->isChecked());
    QVERIFY(dialog.compareWithLegacy->isEnabled());

    dialog.viaPdml->setChecked(true);
    QVERIFY(dialog.rustPreview->isChecked());
    QVERIFY(dialog.rustPreview->isEnabled());
    QVERIFY(!dialog.compareWithLegacy->isChecked());
    QVERIFY(!dialog.compareWithLegacy->isEnabled());
}

void TestPcapImportOptions::uncheckingRustDisablesCompare()
{
    QVariantMap options{{"ViaPdml", false},
                        {"RustPreview", true},
                        {"CompareWithLegacy", true}};
    PcapImportOptionsDialog dialog(&options);
    keepOnStack(dialog);

    dialog.rustPreview->setChecked(false);
    QVERIFY(!dialog.compareWithLegacy->isChecked());
    QVERIFY(!dialog.compareWithLegacy->isEnabled());
}

void TestPcapImportOptions::acceptStoresOptions()
{
    QVariantMap options{{"ViaPdml", true}};
    PcapImportOptionsDialog dialog(&options);
    keepOnStack(dialog);

    dialog.viaPdml->setChecked(false);
    dialog.rustPreview->setChecked(true);
    dialog.compareWithLegacy->setChecked(true);
    // accept() is a private override: go through the base class
    static_cast<QDialog *>(&dialog)->accept();

    QCOMPARE(options.value("RustPreview").toBool(), true);
    QCOMPARE(options.value("CompareWithLegacy").toBool(), true);
    QCOMPARE(options.value("ViaPdml").toBool(), false);

    // both at once: the Rust reader gives tshark its bytes
    dialog.viaPdml->setChecked(true);
    static_cast<QDialog *>(&dialog)->accept();

    QCOMPARE(options.value("RustPreview").toBool(), true);
    QCOMPARE(options.value("CompareWithLegacy").toBool(), false);
    QCOMPARE(options.value("ViaPdml").toBool(), true);
}

int main(int argc, char *argv[])
{
    // Widgets are created without showing them; no display needed
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    TestPcapImportOptions test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_pcapimportoptions.moc"
