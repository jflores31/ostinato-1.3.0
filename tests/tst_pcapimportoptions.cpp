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

// The PCAP import options dialog: the "previous importer" and comparison
// check boxes, the states they get from "Intelligent Import (via PDML)" and
// from each other, the options the dialog stores and the file filters.
#include "pcapfileformat.h"

#include <QApplication>
#include <QtTest>

class TestPcapImportOptions : public QObject
{
    Q_OBJECT

private slots:
    void previousImporterOffByDefault();
    void compareNeedsDirectRust();
    void acceptStoresOptions();
    void openFiltersOfferPcapng();
};

namespace {

// The dialog deletes itself on close: here it lives on the stack
void keepOnStack(PcapImportOptionsDialog &dialog)
{
    dialog.setAttribute(Qt::WA_DeleteOnClose, false);
}

} // namespace

void TestPcapImportOptions::previousImporterOffByDefault()
{
    QVariantMap options{{"ViaPdml", true}};
    PcapImportOptionsDialog dialog(&options);
    keepOnStack(dialog);

    QVERIFY(dialog.viaPdml->isChecked());
    QVERIFY(!dialog.useLegacyImporter->isChecked());
    QVERIFY(dialog.useLegacyImporter->isEnabled());
    QVERIFY(!dialog.compareWithLegacy->isChecked());
    QVERIFY(!dialog.compareWithLegacy->isEnabled());
}

// The comparison reads the file again with the previous importer, after the
// direct Rust import: it needs Intelligent Import and the previous importer off
void TestPcapImportOptions::compareNeedsDirectRust()
{
    QVariantMap options{{"ViaPdml", false}, {"CompareWithLegacy", true}};
    PcapImportOptionsDialog dialog(&options);
    keepOnStack(dialog);
    QVERIFY(!dialog.viaPdml->isChecked());
    QVERIFY(!dialog.useLegacyImporter->isChecked());
    QVERIFY(dialog.compareWithLegacy->isChecked());
    QVERIFY(dialog.compareWithLegacy->isEnabled());

    dialog.viaPdml->setChecked(true);
    QVERIFY(!dialog.compareWithLegacy->isChecked());
    QVERIFY(!dialog.compareWithLegacy->isEnabled());

    dialog.viaPdml->setChecked(false);
    QVERIFY(dialog.compareWithLegacy->isEnabled());
    dialog.compareWithLegacy->setChecked(true);

    dialog.useLegacyImporter->setChecked(true);
    QVERIFY(!dialog.compareWithLegacy->isChecked());
    QVERIFY(!dialog.compareWithLegacy->isEnabled());

    dialog.useLegacyImporter->setChecked(false);
    QVERIFY(dialog.compareWithLegacy->isEnabled());
}

void TestPcapImportOptions::acceptStoresOptions()
{
    QVariantMap options{{"ViaPdml", true}};
    PcapImportOptionsDialog dialog(&options);
    keepOnStack(dialog);

    dialog.viaPdml->setChecked(false);
    dialog.compareWithLegacy->setChecked(true);
    // accept() is a private override: go through the base class
    static_cast<QDialog *>(&dialog)->accept();

    QCOMPARE(options.value("UseLegacyImporter").toBool(), false);
    QCOMPARE(options.value("CompareWithLegacy").toBool(), true);
    QCOMPARE(options.value("ViaPdml").toBool(), false);
    QVERIFY(!options.contains("RustPreview")); // the option of the Preview, removed

    dialog.useLegacyImporter->setChecked(true);
    dialog.viaPdml->setChecked(true);
    static_cast<QDialog *>(&dialog)->accept();

    QCOMPARE(options.value("UseLegacyImporter").toBool(), true);
    QCOMPARE(options.value("CompareWithLegacy").toBool(), false);
    QCOMPARE(options.value("ViaPdml").toBool(), true);
    QVERIFY(!options.contains("RustPreview")); // the option of the Preview, removed
}

// Opening reads PCAPNG and gzip too; saving writes only PCAP
void TestPcapImportOptions::openFiltersOfferPcapng()
{
    const QStringList open =
        StreamFileFormat::supportedFileTypes(StreamFileFormat::kOpenFile);
    const auto pcapOf = [](const QStringList &types) {
        for (const QString &t : types)
            if (t.startsWith("PCAP"))
                return t;
        return QString();
    };
    const QString filter = pcapOf(open);
    QVERIFY2(!filter.isEmpty(), qPrintable(open.join(';')));
    QVERIFY2(filter.contains("*.pcapng"), qPrintable(filter));
    QVERIFY2(filter.contains("*.pcap.gz"), qPrintable(filter));
    QVERIFY2(filter.contains("*.pcapng.gz"), qPrintable(filter));

    QVERIFY(StreamFileFormat::supportedFileTypes(StreamFileFormat::kSaveFile)
                .contains("PCAP (*.pcap)"));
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
