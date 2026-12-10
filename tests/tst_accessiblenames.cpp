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

// Accessible names of the inputs that shared the name of their group box
// (frame length, rates, MAC grid), the Port Configuration dialog in English,
// the accessible text of the Apply hint (no object replacement character for
// the icon) and the buttons of the preflight box. The names are read through
// QAccessible, which is what UI Automation sees.
#include "applyhinttext.h"
#include "macconfig.h"
#include "preflightbox.h"
#include "statuscolor.h"
#include "ui_portconfigdialog.h"
#include "ui_portwidget.h"
#include "ui_streamconfigdialog.h"

#include <QAccessible>
#include <QAbstractButton>
#include <QComboBox>
#include <QDialog>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QMessageBox>
#include <QRegularExpression>
#include <QtTest>

#include <algorithm>

// Referenced by client/port.cpp, which VariableFieldsWidget (through Stream)
// links in
QMainWindow *mainWindow = nullptr;

static QString accessibleName(QWidget *w)
{
#ifdef Q_OS_UNIX
    // Qt's combo box interface reports the current text as its name there
    // (the accessibleName property is what AT-SPI gets as a separate field)
    if (qobject_cast<QComboBox*>(w))
        return w->accessibleName();
#endif
    QAccessibleInterface *iface = QAccessible::queryAccessibleInterface(w);
    return iface ? iface->text(QAccessible::Name) : QString("<no interface>");
}

class TestAccessibleNames : public QObject
{
    Q_OBJECT

private slots:
    void macConfigNames();
    void streamConfigNames();
    void portConfigIsEnglish();
    void applyHintAccessibleText_data();
    void applyHintAccessibleText();
    void preflightBox();
    void portWidgetNames();
    void portWidgetRateMessage();
    void packetDumpName();
    void hexFieldColors();
};

void TestAccessibleNames::macConfigNames()
{
    MacConfigForm form;
    const QList<QPair<QString, QString>> expected = {
        {"cmbDstMacMode", "Destination MAC mode"},
        {"leDstMac", "Destination MAC address"},
        {"leDstMacCount", "Destination MAC count"},
        {"leDstMacStep", "Destination MAC step"},
        {"cmbSrcMacMode", "Source MAC mode"},
        {"leSrcMac", "Source MAC address"},
        {"leSrcMacCount", "Source MAC count"},
        {"leSrcMacStep", "Source MAC step"},
    };
    for (const auto &e : expected) {
        auto *w = form.findChild<QWidget*>(e.first);
        QVERIFY2(w, qPrintable(e.first));
        QCOMPARE(accessibleName(w), e.second);
    }
}

void TestAccessibleNames::streamConfigNames()
{
    QDialog dlg;
    Ui::StreamConfigDialog ui;
    ui.setupUi(&dlg);

    const QList<QPair<QWidget*, QString>> expected = {
        {ui.cmbPktLenMode, "Frame length mode"},
        {ui.lePktLen, "Frame length"},
        {ui.lePktLenMin, "Min frame length"},
        {ui.lePktLenMax, "Max frame length"},
        {ui.lePacketsPerSec, "Packets/Sec"},
        {ui.leBurstsPerSec, "Bursts/Sec"},
        {ui.leBitsPerSec, "Bits/Sec"},
        // "None" and "Other" are heard with the name of their group
        {ui.rbL1None, "L1: None"},
        {ui.rbFtNone, "L2: None"},
        {ui.rbL3None, "L3: None"},
        {ui.rbVlanNone, "VLAN: None"},
        {ui.rbL4None, "L4: None"},
        {ui.rbL5None, "L5: None"},
        {ui.rbPayloadNone, "Payload: None"},
        {ui.rbSpecialNone, "Special: None"},
        {ui.rbTrailerNone, "Trailer: None"},
        {ui.rbL1Other, "L1: Other"},
        {ui.rbFtOther, "L2: Other"},
        {ui.rbL3Other, "L3: Other"},
        {ui.rbL4Other, "L4: Other"},
        {ui.rbL5Other, "L5: Other"},
        {ui.rbPayloadOther, "Payload: Other"},
        {ui.rbTrailerOther, "Trailer: Other"},
        {ui.tvPacketTree, "Packet fields"},
    };
    for (const auto &e : expected)
        QCOMPARE(accessibleName(e.first), e.second);
    QVERIFY(ui.tvPacketTree->accessibleDescription().contains("hex dump"));

    QCOMPARE(ui.label_18->buddy(), ui.lePktLenMin);
    QCOMPARE(ui.label_19->buddy(), ui.lePktLenMax);
}

static void collectTexts(QWidget *root, QStringList *texts)
{
    texts->append(root->windowTitle());
    const auto children = root->findChildren<QWidget*>();
    for (QWidget *w : children) {
        if (auto *l = qobject_cast<QLabel*>(w))
            texts->append(l->text());
        if (auto *b = qobject_cast<QAbstractButton*>(w))
            texts->append(b->text());
        if (auto *g = qobject_cast<QGroupBox*>(w))
            texts->append(g->title());
        if (auto *e = qobject_cast<QLineEdit*>(w))
            texts->append(e->placeholderText());
    }
}

void TestAccessibleNames::portConfigIsEnglish()
{
    QDialog dlg;
    Ui::PortConfigDialog ui;
    ui.setupUi(&dlg);

    QCOMPARE(dlg.windowTitle(), QString("Port Configuration"));
    QCOMPARE(ui.sequentialStreamsButton->text(), QString("Sequential Streams"));
    QCOMPARE(ui.interleavedStreamsButton->text(), QString("Interleaved Streams"));
    QCOMPARE(ui.exclusiveControlButton->text(), QString("Exclusive Control"));
    QCOMPARE(ui.streamStatsButton->text(), QString("Stream Statistics"));

    QStringList texts;
    collectTexts(&dlg, &texts);
    for (const QString &t : texts) {
        for (const QChar c : t)
            QVERIFY2(c.unicode() < 128,
                     qPrintable("non-ASCII text: " + t));
    }

    // Size and colour come from the theme (WCAG 1.4.3, 1.4.4)
    QVERIFY(!ui.label->styleSheet().contains("font-size"));
    QVERIFY(!ui.label->styleSheet().contains("color"));
    QVERIFY(!ui.reservedBy->styleSheet().contains("font-size"));
    QVERIFY(!ui.reservedBy->styleSheet().contains("color"));
}

void TestAccessibleNames::applyHintAccessibleText_data()
{
    QTest::addColumn<QString>("hint");
    QTest::addColumn<QString>("expected");

    QTest::newRow("transmit")
        << "Click {transmit} to transmit packets"
        << "Click the Start Tx button to transmit packets";
    QTest::newRow("error")
        << "Configuration has changed - <font color='{error}'><b>click Apply"
           "</b></font> to activate the changes"
        << "Configuration has changed - click Apply to activate the changes";
    QTest::newRow("plain")
        << "Configuration activated" << "Configuration activated";
    QTest::newRow("activated with icon")
        << "Configuration activated - click {transmit} to transmit packets"
        << "Configuration activated - click the Start Tx button to transmit "
           "packets";
    QTest::newRow("empty") << QString() << QString();
}

void TestAccessibleNames::applyHintAccessibleText()
{
    // The HTML parser warns about an unknown colour name: that fires in the
    // app every time the hint is rendered
    QTest::failOnWarning(QRegularExpression(".*"));

    QFETCH(QString, hint);
    QFETCH(QString, expected);

    const QString text = ::applyHintAccessibleText(hint);
    QCOMPARE(text, expected);
    QVERIFY(!text.contains(QChar(0xFFFC)));
}

void TestAccessibleNames::preflightBox()
{
    QMessageBox box;
    auto b = setupPreflightBox(box, {"Problem one", "Problem two"});

    QCOMPARE(box.windowTitle(), QString("Preflight Check"));
    QCOMPARE(box.icon(), QMessageBox::Warning);
    QVERIFY(b.goBack);
    QVERIFY(b.continueAnyway);
    QCOMPARE(b.goBack->text(), QString("Go Back"));
    QCOMPARE(b.continueAnyway->text(), QString("Continue Anyway"));
    QCOMPARE(box.defaultButton(), b.goBack);
    QCOMPARE(box.escapeButton(), b.goBack);
    QCOMPARE(box.buttonRole(b.goBack), QMessageBox::RejectRole);
    QCOMPARE(box.buttonRole(b.continueAnyway), QMessageBox::AcceptRole);
    QVERIFY(box.text().contains("<li>Problem one</li>"));
    QVERIFY(box.text().contains("<li>Problem two</li>"));
    QVERIFY(box.text().contains("Continue anyway?"));
    QCOMPARE(box.buttons().size(), 2);
    QVERIFY(!box.button(QMessageBox::Yes));
    QVERIFY(!box.button(QMessageBox::No));
}

void TestAccessibleNames::portWidgetNames()
{
    QWidget w;
    Ui::PortWidget ui;
    ui.setupUi(&w);

    QCOMPARE(accessibleName(ui.averagePacketsPerSec), QString("Frame Rate"));
    QCOMPARE(accessibleName(ui.averageBitsPerSec), QString("Bit Rate"));
}

void TestAccessibleNames::portWidgetRateMessage()
{
    QWidget w;
    Ui::PortWidget ui;
    ui.setupUi(&w);

    QVERIFY(ui.lblPortRateError);
    QVERIFY(ui.lblPortRateError->wordWrap());
    QVERIFY(ui.lblPortRateError->text().isEmpty());
    // Below the row of controls
    QCOMPARE(ui.verticalLayout->count(), 2);
    QCOMPARE(ui.verticalLayout->itemAt(1)->widget(),
             static_cast<QWidget*>(ui.lblPortRateError));

    // Load has no 0 %: the port would send at full speed
    QVERIFY(qFuzzyCompare(ui.averageLoadPercent->minimum(), 0.0001));
}

void TestAccessibleNames::packetDumpName()
{
    QDialog dlg;
    Ui::StreamConfigDialog ui;
    ui.setupUi(&dlg);

    QCOMPARE(ui.vwPacketDump->accessibleName(), QString("Packet hex dump"));
    QVERIFY(ui.vwPacketDump->accessibleDescription()
            .contains("hexadecimal"));
}

// The hex fields of the protocols keep their lilac background whatever the
// theme: with the text colour of a dark theme (light) they had a contrast of
// about 1.3:1, so the style sheet sets black text on it. Qt does not show the
// colours of a style sheet rule in the widget's palette (the background is
// painted by the style sheet, and an explicit palette, such as a theme's,
// wins over its text colour), so the rule is read from the style sheet of the
// dialog.
void TestAccessibleNames::hexFieldColors()
{
    QDialog dlg;
    Ui::StreamConfigDialog ui;
    ui.setupUi(&dlg);

    // The last selector of the rule is the longest mask; its block follows
    const QString sheet = dlg.styleSheet();
    const int selector = sheet.indexOf("\"HH HH HH HH HH HH; \"]");
    QVERIFY(selector >= 0);
    const int open = sheet.indexOf('{', selector);
    const int close = sheet.indexOf('}', open);
    QVERIFY((open > 0) && (close > open));
    const QString block = sheet.mid(open + 1, close - open - 1);

    const QRegularExpression background("(?:^|[;\\s])background-color:\\s*(#[0-9a-fA-F]{6})");
    const QRegularExpression color("(?:^|[;\\s])color:\\s*(#[0-9a-fA-F]{6})");
    const QRegularExpressionMatch bg = background.match(block);
    const QRegularExpressionMatch fg = color.match(block);
    QVERIFY2(bg.hasMatch(), qPrintable(block));
    QVERIFY2(fg.hasMatch(), qPrintable(block));
    QCOMPARE(QColor(bg.captured(1)), QColor("#ccccff"));
    QCOMPARE(QColor(fg.captured(1)), QColor("#000000"));

    const double lt = relativeLuminance(QColor(fg.captured(1)));
    const double lb = relativeLuminance(QColor(bg.captured(1)));
    QVERIFY(((std::max)(lt, lb) + 0.05) / ((std::min)(lt, lb) + 0.05) >= 4.5);
}

int main(int argc, char *argv[])
{
    // Widgets are created without showing them; no display needed
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    TestAccessibleNames test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_accessiblenames.moc"
