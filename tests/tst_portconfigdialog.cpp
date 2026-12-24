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

// Port Configuration (client/portconfigdialog.*): the Exact rates box, the line
// with the deviation of the schedule of the port's streams, and what is sent
#include "packetlistcount.h"
#include "port.h"
#include "portconfigdialog.h"
#include "protocolmanager.h"
#include "settings.h"

#include <QAccessible>
#include <QApplication>
#include <QMainWindow>
#include <QPushButton>
#include <QSettings>
#include <QTemporaryDir>
#include <QtTest>

extern ProtocolManager *OstProtocolManager;

// Defined by the application (client/main.cpp, mainwindow.cpp)
QMainWindow *mainWindow = nullptr;
QSettings *appSettings = nullptr;
QString kUserDefaultValue;

namespace {

void announceExactRates(Port &port, bool announced)
{
    EngineCapabilities caps = legacyCapabilities();
    if (announced)
        caps.features = {QStringLiteral("exact_interleaved_rates")};
    port.setCapabilities(caps);
}

// Packets per second, or bursts per second of burstSize packets
void addStream(Port &port, double rate, quint32 burstSize = 0,
               quint32 frameLen = 64, bool enabled = true)
{
    OstProto::Stream stream;
    stream.mutable_core()->set_is_enabled(enabled);
    stream.mutable_core()->set_frame_len(frameLen);
    if (burstSize) {
        stream.mutable_control()->set_unit(
            OstProto::StreamControl::e_su_bursts);
        stream.mutable_control()->set_bursts_per_sec(rate);
        stream.mutable_control()->set_packets_per_burst(burstSize);
    } else {
        stream.mutable_control()->set_packets_per_sec(rate);
    }
    QVERIFY(port.newStreamAt(port.numStreams(), &stream));
}

// 1000, 7 and 5 pps: today's turn sends the second at 10. The disabled stream
// and the one with no data would hide it, if they counted
void addUnevenStreams(Port &port)
{
    addStream(port, 1000);
    addStream(port, 7);
    addStream(port, 5);
    addStream(port, 0.1, 0, 64, false);
    addStream(port, 0.1, 0, 4);
}

// As PortsWindow fills it
OstProto::Port portConfig(bool interleaved, bool exactRates = false)
{
    OstProto::Port config;
    config.set_transmit_mode(interleaved ? OstProto::kInterleavedTransmit
                                         : OstProto::kSequentialTransmit);
    config.set_exact_interleaved_rates(exactRates);
    return config;
}

} // namespace

class TestPortConfigDialog : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void boxEnabled_data();
    void boxEnabled();
    void deviationLine_data();
    void deviationLine();
    void burstsCountAsInDrone();
    void noLineWithoutRates();
    void noPromiseOverWholeNs();
    void onlyTheChangeIsSent_data();
    void onlyTheChangeIsSent();
    void accessible_data();
    void accessible();
    void sizeIsSteady();

private:
    QTemporaryDir dir_;
};

void TestPortConfigDialog::initTestCase()
{
    QVERIFY(dir_.isValid());
    OstProtocolManager = new ProtocolManager();
    appSettings = new QSettings(dir_.filePath("ostinato.ini"),
                                QSettings::IniFormat, this);
}

void TestPortConfigDialog::boxEnabled_data()
{
    QTest::addColumn<bool>("announced");
    QTest::addColumn<bool>("interleaved");
    QTest::addColumn<bool>("enabled");

    QTest::newRow("interleaved") << true << true << true;
    QTest::newRow("sequential") << true << false << false;
    QTest::newRow("interleaved, old drone") << false << true << false;
    QTest::newRow("sequential, old drone") << false << false << false;
}

void TestPortConfigDialog::boxEnabled()
{
    QFETCH(bool, announced);
    QFETCH(bool, interleaved);
    QFETCH(bool, enabled);

    Port port(1, 0);
    announceExactRates(port, announced);
    OstProto::Port config = portConfig(interleaved, announced);
    PortConfigDialog dialog(config, OstProto::PortState(), port, nullptr);

    QCOMPARE(dialog.exactRatesButton->text(), QString("Exact rates"));
    QCOMPARE(dialog.exactRatesButton->isEnabled(), enabled);
    QCOMPARE(dialog.exactRatesButton->isChecked(), announced);

    // Changing the mode enables or disables it, and keeps its value
    dialog.sequentialStreamsButton->click();
    QVERIFY(!dialog.exactRatesButton->isEnabled());
    QCOMPARE(dialog.exactRatesButton->isChecked(), announced);
    dialog.interleavedStreamsButton->click();
    QCOMPARE(dialog.exactRatesButton->isEnabled(), announced);
    QCOMPARE(dialog.exactRatesButton->isChecked(), announced);
}

void TestPortConfigDialog::deviationLine_data()
{
    QTest::addColumn<bool>("announced");
    QTest::addColumn<QString>("unchecked");

    QTest::newRow("announced")
        << true
        << "Largest deviation from the rates: 42.9% - Exact rates corrects it";
    QTest::newRow("old drone")
        << false << "Largest deviation from the rates: 42.9%";
}

void TestPortConfigDialog::deviationLine()
{
    QFETCH(bool, announced);
    QFETCH(QString, unchecked);

    Port port(1, 0);
    announceExactRates(port, announced);
    addUnevenStreams(port);
    OstProto::Port config = portConfig(false);
    PortConfigDialog dialog(config, OstProto::PortState(), port, nullptr);

    QVERIFY(dialog.deviationLabel->isHidden()); // sequential
    dialog.interleavedStreamsButton->click();
    QVERIFY(!dialog.deviationLabel->isHidden());
    QCOMPARE(dialog.deviationLabel->text(), unchecked);

    if (announced) {
        dialog.exactRatesButton->click();
        QCOMPARE(dialog.deviationLabel->text(),
                 QString("Largest deviation from the rates: 0.0%"));
        dialog.exactRatesButton->click();
        QCOMPARE(dialog.deviationLabel->text(), unchecked);
    }

    dialog.sequentialStreamsButton->click();
    QVERIFY(dialog.deviationLabel->isHidden());
}

void TestPortConfigDialog::burstsCountAsInDrone()
{
    Port port(1, 0);
    announceExactRates(port, false);
    addStream(port, 1000);
    addStream(port, 7, 3);
    addStream(port, 5, 2);
    OstProto::Port config = portConfig(true);
    PortConfigDialog dialog(config, OstProto::PortState(), port, nullptr);

    const QList<InterleavedRate> rates{{false, 1000}, {true, 7, 3}, {true, 5, 2}};
    const double pct = interleavedDeviationPct(rates, interleavedPlan(rates));
    QVERIFY(pct > 1);
    QCOMPARE(dialog.deviationLabel->text(),
             QString("Largest deviation from the rates: %1%")
                 .arg(pct, 0, 'f', 1));
}

void TestPortConfigDialog::noLineWithoutRates()
{
    Port port(1, 0);
    announceExactRates(port, true);
    addStream(port, 0);                 // top speed
    addStream(port, 7, 0, 64, false);   // disabled
    addStream(port, 7, 0, 4);           // no data to send
    OstProto::Port config = portConfig(true);
    PortConfigDialog dialog(config, OstProto::PortState(), port, nullptr);

    QVERIFY(dialog.deviationLabel->isHidden());
    dialog.exactRatesButton->click();
    QVERIFY(dialog.deviationLabel->isHidden());
}

// Over some 100 Mpps not even exact rates are within 1%: gaps are whole ns
void TestPortConfigDialog::noPromiseOverWholeNs()
{
    Port port(1, 0);
    announceExactRates(port, true);
    addStream(port, 148809523);
    OstProto::Port config = portConfig(true);
    PortConfigDialog dialog(config, OstProto::PortState(), port, nullptr);

    QVERIFY(!dialog.deviationLabel->isHidden());
    QVERIFY(dialog.deviationLabel->text() !=
            QString("Largest deviation from the rates: 0.0%"));
    QVERIFY2(!dialog.deviationLabel->text().contains("corrects"),
             qPrintable(dialog.deviationLabel->text()));
}

void TestPortConfigDialog::onlyTheChangeIsSent_data()
{
    QTest::addColumn<bool>("announced");
    QTest::addColumn<bool>("before");
    QTest::addColumn<bool>("click");
    QTest::addColumn<bool>("sent");

    QTest::newRow("turned on") << true << false << true << true;
    QTest::newRow("turned off") << true << true << true << true;
    QTest::newRow("left on") << true << true << false << false;
    QTest::newRow("left off") << true << false << false << false;
    QTest::newRow("old drone") << false << false << true << false;
}

void TestPortConfigDialog::onlyTheChangeIsSent()
{
    QFETCH(bool, announced);
    QFETCH(bool, before);
    QFETCH(bool, click);
    QFETCH(bool, sent);

    Port port(1, 0);
    announceExactRates(port, announced);
    OstProto::Port config = portConfig(true, before);
    PortConfigDialog dialog(config, OstProto::PortState(), port, nullptr);

    if (click)
        dialog.exactRatesButton->click();
    dialog.buttonBox->button(QDialogButtonBox::Ok)->click();

    QCOMPARE(dialog.result(), int(QDialog::Accepted));
    QCOMPARE(config.has_exact_interleaved_rates(), sent);
    if (sent)
        QCOMPARE(config.exact_interleaved_rates(), !before);
}

void TestPortConfigDialog::accessible_data()
{
    QTest::addColumn<bool>("announced");
    QTest::addColumn<QString>("help");

    QTest::newRow("announced")
        << true
        << "Sends each stream within 1% of its rate, with a longer packet "
           "list. Without it, streams of very different rates can be far from "
           "theirs.";
    QTest::newRow("old drone") << false << "This drone does not have it.";
}

void TestPortConfigDialog::accessible()
{
    QFETCH(bool, announced);
    QFETCH(QString, help);

    Port port(1, 0);
    announceExactRates(port, announced);
    addUnevenStreams(port);
    OstProto::Port config = portConfig(true);
    PortConfigDialog dialog(config, OstProto::PortState(), port, nullptr);

    QCOMPARE(dialog.exactRatesButton->toolTip(), help);
    QCOMPARE(dialog.exactRatesButton->accessibleDescription(), help);
    QCOMPARE(QAccessible::queryAccessibleInterface(dialog.exactRatesButton)
                 ->text(QAccessible::Name),
             QString("Exact rates"));
    // The line is read as what it says
    QCOMPARE(QAccessible::queryAccessibleInterface(dialog.deviationLabel)
                 ->text(QAccessible::Name),
             dialog.deviationLabel->text());
    QCOMPARE(dialog.interleavedStreamsButton->nextInFocusChain(),
             static_cast<QWidget*>(dialog.exactRatesButton));
}

void TestPortConfigDialog::sizeIsSteady()
{
    Port port(1, 0);
    announceExactRates(port, true);
    addUnevenStreams(port);
    OstProto::Port config = portConfig(false);
    PortConfigDialog dialog(config, OstProto::PortState(), port, nullptr);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));

    const auto notSqueezed = [&dialog]() {
        const auto widgets = dialog.findChildren<QWidget*>();
        for (const QWidget *w : widgets) {
            const int needed = w->hasHeightForWidth()
                ? w->heightForWidth(w->width()) : w->minimumSizeHint().height();
            if (w->isVisible() && w->height() < needed) {
                qWarning() << w << "is" << w->height() << "high, needs"
                           << needed;
                return false;
            }
        }
        return true;
    };
    const QSize size = dialog.size();
    QVERIFY(notSqueezed());
    dialog.interleavedStreamsButton->click();
    QCoreApplication::processEvents();
    QCOMPARE(dialog.size(), size);
    QVERIFY(notSqueezed());
    dialog.exactRatesButton->click();
    QCoreApplication::processEvents();
    QCOMPARE(dialog.size(), size);
    QVERIFY(notSqueezed());
}

int main(int argc, char *argv[])
{
    // No display needed
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    TestPortConfigDialog test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_portconfigdialog.moc"
