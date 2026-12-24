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

// Pieces of the stream dialog and the streams list: the frame length message
// shown next to the length group, the Delete Streams confirmation box, the
// rate arithmetic that keeps what the user typed in Bits/Sec, and the checks
// of the packet and burst counts and of the port rates.
#include "countcheck.h"
#include "deletebox.h"
#include "fieldfeedback.h"
#include "framelenfeedback.h"
#include "portratecheck.h"
#include "protocollistiterator.h"
#include "protocolmanager.h"
#include "ratecalc.h"
#include "sign.pb.h"
#include "signconfig.h"
#include "statuscolor.h"
#include "streambase.h"
#include "streamchecks.h"
#include "pythonfileformat.h"
#include "ui_streamconfigdialog.h"

#include <google/protobuf/text_format.h>

#include <QComboBox>
#include <QDialog>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMainWindow>
#include <QMessageBox>
#include <QTabWidget>
#include <QTextDocumentFragment>
#include <QtTest>

extern ProtocolManager *OstProtocolManager;

// Referenced by client/port.cpp, which VariableFieldsWidget (through Stream)
// links in
QMainWindow *mainWindow = nullptr;

static const char *kFixedError =
    "Frame length must be a whole number from 64 to 16384 bytes.";

class TestStreamDialog : public QObject
{
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    void messageOnFocusOut();
    void noMessageWhileTyping();
    void messageClearsWhenFixed();
    void minAboveMax();
    void modeChangeRechecks();
    void popupFocusIgnored();
    void clearHides();

    void deleteStreamsBox();
    void deleteDeviceGroupsBox();
    void deletePortGroupBox();
    void breakLeaseBox();
    void deleteShortcut();

    void lineBitRateRoundTrip_data();
    void lineBitRateRoundTrip();
    void oneMegabitAt16384();
    void zeroDivisor();
    void exactRate();

    void checkRate_data();
    void checkRate();
    void checkRateGerman();
    void rateErrorExamples();
    void exactRateCheck();

    void rateMessageOnFocusOut();
    void noRateMessageWhileTyping();
    void rateMessageClearsWhenFixed();
    void rateMessageMovesToField();
    void rateMessageClearsWhenDisabled();
    void ratePopupFocusIgnored();
    void rateExactTextAccepted();
    void rateClearHides();

    void fieldFeedbackShowError();

    void checkCount_data();
    void checkCount();
    void checkCountGerman();
    void countErrorPerField();
    void countErrorLabelInNumbersGroup();

    void checkPortRate_data();
    void checkPortRate();
    void checkPortRateGerman();
    void portRateErrorExamples();

    void streamControlTabName();

    void editorUnknownFeatures_data();
    void editorUnknownFeatures();
    void editorRefusalNamesStream();
    void editorKeepsSequenceNumbers();
    void applyRefusalText();
    void pythonExportRefusesNewFeatures();

private:
    void focusOut(QWidget *w, Qt::FocusReason reason = Qt::TabFocusReason)
    {
        QFocusEvent ev(QEvent::FocusOut, reason);
        QCoreApplication::sendEvent(w, &ev);
    }
    static QString plain(const QString &html)
    {
        return QTextDocumentFragment::fromHtml(html).toPlainText();
    }

    QDialog *dlg_ = nullptr;
    Ui::StreamConfigDialog ui;
    FrameLengthFeedback *fb_ = nullptr;
    FieldFeedback *rateFb_ = nullptr;
    ExactRate packetShown_;
    ExactRate burstShown_;
    ExactRate bitShown_;
};

void TestStreamDialog::init()
{
    dlg_ = new QDialog;
    ui.setupUi(dlg_);
    fb_ = new FrameLengthFeedback(ui.cmbPktLenMode, ui.lePktLen,
            ui.lePktLenMin, ui.lePktLenMax, ui.lblPktLenError, 64, 16384,
            dlg_);
    ui.cmbPktLenMode->setCurrentIndex(0);

    ui.leBurstsPerSec->setEnabled(true);
    ui.leBitsPerSec->setEnabled(true);
    packetShown_ = ExactRate();
    burstShown_ = ExactRate();
    bitShown_ = ExactRate();
    rateFb_ = new FieldFeedback(ui.lblRateError, dlg_);
    rateFb_->addField(ui.lePacketsPerSec, [this](const QString &t) {
        return packetShown_.check(t).error;
    });
    rateFb_->addField(ui.leBurstsPerSec, [this](const QString &t) {
        return burstShown_.check(t).error;
    });
    rateFb_->addField(ui.leBitsPerSec, [this](const QString &t) {
        return bitShown_.check(t).error;
    });
}

void TestStreamDialog::cleanup()
{
    delete dlg_;
    dlg_ = nullptr;
    fb_ = nullptr;
    rateFb_ = nullptr;
}

void TestStreamDialog::messageOnFocusOut()
{
    ui.lePktLen->setText("6");
    QVERIFY(ui.lblPktLenError->isHidden());

    focusOut(ui.lePktLen);

    QVERIFY(!ui.lblPktLenError->isHidden());
    QCOMPARE(plain(ui.lblPktLenError->text()), QString(kFixedError));
    QCOMPARE(ui.lePktLen->accessibleDescription(), QString(kFixedError));
    QVERIFY(ui.lblPktLenError->text().contains(
            statusColor(StatusColor::Error, ui.lblPktLenError).name()));
}

void TestStreamDialog::noMessageWhileTyping()
{
    ui.lePktLen->setText("6");
    QVERIFY(ui.lblPktLenError->isHidden());
    QVERIFY(ui.lePktLen->accessibleDescription().isEmpty());
}

void TestStreamDialog::messageClearsWhenFixed()
{
    ui.lePktLen->setText("6");
    focusOut(ui.lePktLen);
    QVERIFY(!ui.lblPktLenError->isHidden());

    ui.lePktLen->setText("128");

    QVERIFY(ui.lblPktLenError->isHidden());
    QVERIFY(ui.lePktLen->accessibleDescription().isEmpty());
}

void TestStreamDialog::minAboveMax()
{
    ui.cmbPktLenMode->setCurrentIndex(3);   // Random
    ui.lePktLenMin->setText("256");
    ui.lePktLenMax->setText("64");

    focusOut(ui.lePktLenMax);

    QVERIFY(!ui.lblPktLenError->isHidden());
    QVERIFY(plain(ui.lblPktLenError->text()).contains("must not be greater"));
    QVERIFY(!ui.lePktLenMin->accessibleDescription().isEmpty());
    QVERIFY(ui.lePktLenMax->accessibleDescription().isEmpty());
    QVERIFY(ui.lePktLen->accessibleDescription().isEmpty());
}

void TestStreamDialog::modeChangeRechecks()
{
    ui.cmbPktLenMode->setCurrentIndex(3);   // Random
    ui.lePktLenMin->setText("6");
    ui.lePktLenMax->setText("64");
    ui.lePktLen->setText("64");
    focusOut(ui.lePktLenMin);
    QVERIFY(!ui.lblPktLenError->isHidden());
    QVERIFY(!ui.lePktLenMin->accessibleDescription().isEmpty());

    ui.cmbPktLenMode->setCurrentIndex(0);   // Fixed

    QVERIFY(ui.lblPktLenError->isHidden());
    QVERIFY(ui.lePktLenMin->accessibleDescription().isEmpty());
}

void TestStreamDialog::popupFocusIgnored()
{
    ui.lePktLen->setText("6");

    focusOut(ui.lePktLen, Qt::PopupFocusReason);

    QVERIFY(ui.lblPktLenError->isHidden());
    QVERIFY(ui.lePktLen->accessibleDescription().isEmpty());
}

void TestStreamDialog::clearHides()
{
    ui.lePktLen->setText("6");
    focusOut(ui.lePktLen);
    QVERIFY(!ui.lblPktLenError->isHidden());

    fb_->clear();

    QVERIFY(ui.lblPktLenError->isHidden());
    QVERIFY(ui.lePktLen->accessibleDescription().isEmpty());
    QVERIFY(ui.lePktLenMin->accessibleDescription().isEmpty());
    QVERIFY(ui.lePktLenMax->accessibleDescription().isEmpty());
}

void TestStreamDialog::deleteStreamsBox()
{
    {
        QMessageBox box;
        DeleteBoxButtons b = setupDeleteStreamsBox(box, 1);
        QCOMPARE(box.windowTitle(), QString("Delete Streams"));
        QCOMPARE(box.text(), QString("Delete the selected stream?"));
        QCOMPARE(box.informativeText(), QString("You cannot undo this."));
        QCOMPARE(box.icon(), QMessageBox::Warning);
        QVERIFY(b.del);
        QVERIFY(b.cancel);
        QCOMPARE(b.del->text(), QString("Delete"));
        QCOMPARE(b.cancel->text(), QString("Cancel"));
        QCOMPARE(box.buttonRole(b.del), QMessageBox::AcceptRole);
        QCOMPARE(box.buttonRole(b.cancel), QMessageBox::RejectRole);
        QCOMPARE(box.defaultButton(), b.cancel);
        QCOMPARE(box.escapeButton(), b.cancel);
        QCOMPARE(box.buttons().size(), 2);
    }
    {
        QMessageBox box;
        DeleteBoxButtons b = setupDeleteStreamsBox(box, 3);
        QCOMPARE(box.text(), QString("Delete the 3 selected streams?"));
        QCOMPARE(box.defaultButton(), b.cancel);
        QCOMPARE(box.escapeButton(), b.cancel);
    }
}

void TestStreamDialog::deleteDeviceGroupsBox()
{
    {
        QMessageBox box;
        DeleteBoxButtons b = setupDeleteDeviceGroupsBox(box, 1);
        QCOMPARE(box.windowTitle(), QString("Delete Device Groups"));
        QCOMPARE(box.text(), QString("Delete the selected device group?"));
        QCOMPARE(box.informativeText(), QString("You cannot undo this."));
        QCOMPARE(box.icon(), QMessageBox::Warning);
        QVERIFY(b.del);
        QVERIFY(b.cancel);
        QCOMPARE(box.buttonRole(b.del), QMessageBox::AcceptRole);
        QCOMPARE(box.buttonRole(b.cancel), QMessageBox::RejectRole);
        QCOMPARE(box.defaultButton(), b.cancel);
        QCOMPARE(box.escapeButton(), b.cancel);
        QCOMPARE(box.buttons().size(), 2);
    }
    {
        QMessageBox box;
        DeleteBoxButtons b = setupDeleteDeviceGroupsBox(box, 3);
        QCOMPARE(box.text(), QString("Delete the 3 selected device groups?"));
        QCOMPARE(box.defaultButton(), b.cancel);
        QCOMPARE(box.escapeButton(), b.cancel);
    }
}

void TestStreamDialog::deletePortGroupBox()
{
    QMessageBox box;
    DeleteBoxButtons b = setupDeletePortGroupBox(box, "[127.0.0.1]:7878");
    QCOMPARE(box.windowTitle(), QString("Delete Port Group"));
    QCOMPARE(box.text(), QString("Delete the port group [127.0.0.1]:7878?"));
    QVERIFY(box.informativeText().contains("drone keeps"));
    QCOMPARE(box.icon(), QMessageBox::Warning);
    QVERIFY(b.del);
    QVERIFY(b.cancel);
    QCOMPARE(box.buttonRole(b.del), QMessageBox::AcceptRole);
    QCOMPARE(box.buttonRole(b.cancel), QMessageBox::RejectRole);
    QCOMPARE(box.defaultButton(), b.cancel);
    QCOMPARE(box.escapeButton(), b.cancel);
    QCOMPARE(box.buttons().size(), 2);
}

// Break Lease: the owner and the port come from the network
void TestStreamDialog::breakLeaseBox()
{
    const QString port = "0-1 (<i>eth1</i>)";
    const QString owner = "%2 <b>x</b>";
    QMessageBox box;
    const DeleteBoxButtons b = setupBreakLeaseBox(box, port, owner);
    QCOMPARE(box.windowTitle(), QString("Break Lease"));
    QCOMPARE(box.textFormat(), Qt::PlainText);
    QCOMPARE(box.text(), QString("Break the lease that \"%2 <b>x</b>\" holds "
                                 "on port 0-1 (<i>eth1</i>)?"));
    QVERIFY(box.informativeText().contains("whole lease"));
    QVERIFY(box.informativeText().contains("drone stops"));
    QCOMPARE(box.icon(), QMessageBox::Warning);
    QCOMPARE(b.del->text(), QString("Break Lease"));
    QCOMPARE(b.cancel->text(), QString("Cancel"));
    QCOMPARE(box.buttonRole(b.del), QMessageBox::AcceptRole);
    QCOMPARE(box.buttonRole(b.cancel), QMessageBox::RejectRole);
    QCOMPARE(box.defaultButton(), b.cancel);
    QCOMPARE(box.escapeButton(), b.cancel);
    QCOMPARE(box.buttons().size(), 2);

    box.show();
    QVERIFY(QTest::qWaitForWindowExposed(&box));
    QCOMPARE(box.focusWidget(), b.cancel);
    QTest::keyClick(&box, Qt::Key_Escape);
    QCOMPARE(box.clickedButton(), b.cancel);
}

void TestStreamDialog::deleteShortcut()
{
    QAction action;
    setDeleteShortcut(&action);
    QCOMPARE(action.shortcut(), QKeySequence(QKeySequence::Delete));
    QCOMPARE(action.shortcutContext(), Qt::WidgetShortcut);
}

void TestStreamDialog::lineBitRateRoundTrip_data()
{
    QTest::addColumn<double>("rate");
    QTest::addColumn<double>("frameLen");
    QTest::addColumn<double>("burst");

    QTest::newRow("84 bytes, burst 1") << 1234.5678 << 84.0 << 1.0;
    QTest::newRow("16384 bytes, burst 1") << 7.62013 << 16384.0 << 1.0;
    QTest::newRow("1518 bytes, burst 10") << 99.125 << 1518.0 << 10.0;
}

void TestStreamDialog::lineBitRateRoundTrip()
{
    QFETCH(double, rate);
    QFETCH(double, frameLen);
    QFETCH(double, burst);

    const double bits = lineBitRate(rate, frameLen, burst);
    QVERIFY(bits > 0);
    QVERIFY(qFuzzyCompare(rateForLineBitRate(bits, frameLen, burst), rate));
}

void TestStreamDialog::oneMegabitAt16384()
{
    // What the dialog stores when the user types 1,000,000 Bits/Sec
    const double exact = rateForLineBitRate(1e6, 16384);
    QCOMPARE(qRound64(lineBitRate(exact, 16384)), qint64(1000000));

    // What was stored before: the rate as the dialog showed it, 4 decimals
    QVERIFY(qRound64(lineBitRate(7.6201, 16384)) != qint64(1000000));
}

void TestStreamDialog::zeroDivisor()
{
    QCOMPARE(rateForLineBitRate(1e6, 0, 0), 0.0);
}

void TestStreamDialog::exactRate()
{
    ExactRate r;
    r.shownText = "7.6201";
    r.value = 7.62013;

    // Untouched field: the exact value
    QCOMPARE(r.toStore("7.6201", 7.6201), 7.62013);
    // The user typed something else: what they typed
    QCOMPARE(r.toStore("7.62", 7.62), 7.62);
}

void TestStreamDialog::checkRate_data()
{
    QTest::addColumn<QString>("text");
    QTest::addColumn<bool>("ok");
    QTest::addColumn<double>("value");

    QTest::newRow("1") << "1" << true << 1.0;
    QTest::newRow("2.5") << "2.5" << true << 2.5;
    QTest::newRow("1,500.5") << "1,500.5" << true << 1500.5;
    QTest::newRow("padded") << " 7 " << true << 7.0;
    QTest::newRow("empty") << "" << false << 0.0;
    QTest::newRow("letters") << "abc" << false << 0.0;
    QTest::newRow("zero") << "0" << false << 0.0;
    QTest::newRow("negative") << "-3" << false << 0.0;
    QTest::newRow("misplaced group") << "1,5" << false << 0.0;
    QTest::newRow("overflow") << "1e400" << false << 0.0;
    QTest::newRow("inf") << "inf" << false << 0.0;
}

void TestStreamDialog::checkRate()
{
    QFETCH(QString, text);
    QFETCH(bool, ok);
    QFETCH(double, value);

    const QLocale en(QLocale::English, QLocale::UnitedStates);
    const RateCheck r = checkRateInput(text, en);
    QCOMPARE(r.ok, ok);
    QCOMPARE(r.value, value);
    if (ok)
        QVERIFY(r.error.isEmpty());
    else
        QCOMPARE(r.error, rateInputError(en));
}

void TestStreamDialog::checkRateGerman()
{
    const QLocale de(QLocale::German, QLocale::Germany);
    const RateCheck r = checkRateInput("1,5", de);
    QVERIFY(r.ok);
    QCOMPARE(r.value, 1.5);
}

void TestStreamDialog::rateErrorExamples()
{
    const QString en = rateInputError(QLocale(QLocale::English,
                                              QLocale::UnitedStates));
    QVERIFY(en.contains("2.5"));
    QVERIFY(en.contains("1,500"));

    const QString de = rateInputError(QLocale(QLocale::German,
                                              QLocale::Germany));
    QVERIFY(de.contains("2,5"));
    QVERIFY(de.contains("1.500"));
}

void TestStreamDialog::exactRateCheck()
{
    const QLocale en(QLocale::English, QLocale::UnitedStates);

    ExactRate small;
    small.shownText = "0.0000";
    small.value = 7.6e-6;
    const RateCheck a = small.check("0.0000", en);
    QVERIFY(a.ok);
    QCOMPARE(a.value, 7.6e-6);

    ExactRate zero;
    zero.shownText = "0.0000";
    zero.value = 0;
    const RateCheck b = zero.check("0.0000", en);
    QVERIFY(!b.ok);
    QCOMPARE(b.error, rateInputError(en));

    const RateCheck c = small.check("12", en);
    const RateCheck d = checkRateInput("12", en);
    QCOMPARE(c.ok, d.ok);
    QCOMPARE(c.value, d.value);
    QCOMPARE(c.error, d.error);

    const RateCheck e = small.check("abc", en);
    const RateCheck f = checkRateInput("abc", en);
    QCOMPARE(e.ok, f.ok);
    QCOMPARE(e.error, f.error);
}

void TestStreamDialog::rateMessageOnFocusOut()
{
    ui.lePacketsPerSec->setText("abc");
    QVERIFY(ui.lblRateError->isHidden());

    focusOut(ui.lePacketsPerSec);

    QVERIFY(!ui.lblRateError->isHidden());
    QCOMPARE(plain(ui.lblRateError->text()), rateInputError(QLocale()));
    QCOMPARE(ui.lePacketsPerSec->accessibleDescription(),
             rateInputError(QLocale()));
    QVERIFY(ui.lblRateError->text().contains(
            statusColor(StatusColor::Error, ui.lblRateError).name()));
}

void TestStreamDialog::noRateMessageWhileTyping()
{
    ui.lePacketsPerSec->setText("abc");
    QVERIFY(ui.lblRateError->isHidden());
    QVERIFY(ui.lePacketsPerSec->accessibleDescription().isEmpty());
}

void TestStreamDialog::rateMessageClearsWhenFixed()
{
    ui.lePacketsPerSec->setText("abc");
    focusOut(ui.lePacketsPerSec);
    QVERIFY(!ui.lblRateError->isHidden());

    ui.lePacketsPerSec->setText("5");

    QVERIFY(ui.lblRateError->isHidden());
    QVERIFY(ui.lePacketsPerSec->accessibleDescription().isEmpty());
}

void TestStreamDialog::rateMessageMovesToField()
{
    ui.lePacketsPerSec->setText("abc");
    focusOut(ui.lePacketsPerSec);
    QVERIFY(!ui.lePacketsPerSec->accessibleDescription().isEmpty());

    ui.leBitsPerSec->setText("0");
    focusOut(ui.leBitsPerSec);

    QVERIFY(!ui.lblRateError->isHidden());
    QVERIFY(ui.lePacketsPerSec->accessibleDescription().isEmpty());
    QVERIFY(!ui.leBitsPerSec->accessibleDescription().isEmpty());
    QVERIFY(ui.leBurstsPerSec->accessibleDescription().isEmpty());
}

void TestStreamDialog::rateMessageClearsWhenDisabled()
{
    ui.leBitsPerSec->setText("abc");
    focusOut(ui.leBitsPerSec);
    QVERIFY(!ui.lblRateError->isHidden());

    ui.leBitsPerSec->setEnabled(false);

    QVERIFY(ui.lblRateError->isHidden());
    QVERIFY(ui.leBitsPerSec->accessibleDescription().isEmpty());
}

void TestStreamDialog::ratePopupFocusIgnored()
{
    ui.lePacketsPerSec->setText("abc");

    focusOut(ui.lePacketsPerSec, Qt::PopupFocusReason);

    QVERIFY(ui.lblRateError->isHidden());
    QVERIFY(ui.lePacketsPerSec->accessibleDescription().isEmpty());
}

void TestStreamDialog::rateExactTextAccepted()
{
    packetShown_.shownText = "0.0000";
    packetShown_.value = 7.6e-6;
    ui.lePacketsPerSec->setText("0.0000");

    focusOut(ui.lePacketsPerSec);

    QVERIFY(ui.lblRateError->isHidden());
    QVERIFY(ui.lePacketsPerSec->accessibleDescription().isEmpty());
}

void TestStreamDialog::rateClearHides()
{
    ui.lePacketsPerSec->setText("abc");
    focusOut(ui.lePacketsPerSec);
    QVERIFY(!ui.lblRateError->isHidden());

    rateFb_->clear();

    QVERIFY(ui.lblRateError->isHidden());
    QVERIFY(ui.lePacketsPerSec->accessibleDescription().isEmpty());
    QVERIFY(ui.leBurstsPerSec->accessibleDescription().isEmpty());
    QVERIFY(ui.leBitsPerSec->accessibleDescription().isEmpty());
}

void TestStreamDialog::fieldFeedbackShowError()
{
    const QString error = "Value <b> must be here";

    // A field FieldFeedback does not watch
    rateFb_->showError(ui.leNumPackets, error);

    QVERIFY(!ui.lblRateError->isHidden());
    QVERIFY(ui.lblRateError->text().contains(error.toHtmlEscaped()));
    QVERIFY(!ui.lblRateError->text().contains("<b>"));
    QCOMPARE(plain(ui.lblRateError->text()), error);
    QCOMPARE(ui.leNumPackets->accessibleDescription(), error);

    // It takes the description away from a watched field that had one
    ui.lePacketsPerSec->setText("abc");
    focusOut(ui.lePacketsPerSec);
    QVERIFY(!ui.lePacketsPerSec->accessibleDescription().isEmpty());
    rateFb_->showError(ui.leNumPackets, error);
    QVERIFY(ui.lePacketsPerSec->accessibleDescription().isEmpty());
    QCOMPARE(ui.leNumPackets->accessibleDescription(), error);

    rateFb_->clear();

    QVERIFY(ui.lblRateError->isHidden());
    QVERIFY(ui.leNumPackets->accessibleDescription().isEmpty());
}

void TestStreamDialog::checkCount_data()
{
    QTest::addColumn<QString>("text");
    QTest::addColumn<bool>("ok");
    QTest::addColumn<quint32>("value");

    QTest::newRow("1") << "1" << true << quint32(1);
    QTest::newRow("max") << "4294967295" << true << quint32(4294967295u);
    QTest::newRow("1,000") << "1,000" << true << quint32(1000);
    QTest::newRow("padded") << " 42 " << true << quint32(42);
    QTest::newRow("empty") << "" << false << quint32(0);
    QTest::newRow("letters") << "abc" << false << quint32(0);
    QTest::newRow("zero") << "0" << false << quint32(0);
    QTest::newRow("negative") << "-5" << false << quint32(0);
    QTest::newRow("decimal") << "1.5" << false << quint32(0);
    QTest::newRow("above max") << "4294967296" << false << quint32(0);
    QTest::newRow("misplaced group") << "1,00" << false << quint32(0);
}

void TestStreamDialog::checkCount()
{
    QFETCH(QString, text);
    QFETCH(bool, ok);
    QFETCH(quint32, value);

    const QLocale en(QLocale::English, QLocale::UnitedStates);
    const CountCheck c = checkCountInput(text, CountField::Packets, en);
    QCOMPARE(c.ok, ok);
    QCOMPARE(c.value, value);
    if (ok)
        QVERIFY(c.error.isEmpty());
    else
        QCOMPARE(c.error, countInputError(CountField::Packets, en));
}

void TestStreamDialog::checkCountGerman()
{
    const QLocale de(QLocale::German, QLocale::Germany);

    const CountCheck a = checkCountInput("1.000", CountField::Bursts, de);
    QVERIFY(a.ok);
    QCOMPARE(a.value, quint32(1000));

    const CountCheck b = checkCountInput("1,5", CountField::Bursts, de);
    QVERIFY(!b.ok);
}

void TestStreamDialog::countErrorPerField()
{
    const QLocale en(QLocale::English, QLocale::UnitedStates);

    QCOMPARE(countInputError(CountField::Packets, en), QString(
        "Number of packets must be a whole number from 1 to 4,294,967,295."));
    QCOMPARE(countInputError(CountField::Bursts, en), QString(
        "Number of bursts must be a whole number from 1 to 4,294,967,295."));
    QCOMPARE(countInputError(CountField::PacketsPerBurst, en), QString(
        "Packets per burst must be a whole number from 1 to 4,294,967,295."));
}

void TestStreamDialog::countErrorLabelInNumbersGroup()
{
    QVERIFY(ui.lblCountError);
    QLayout *layout = ui.groupBox_13->layout();
    QVERIFY(layout);
    QVERIFY(layout->count() > 0);
    QCOMPARE(layout->itemAt(layout->count() - 1)->widget(),
             static_cast<QWidget*>(ui.lblCountError));
    QVERIFY(ui.lblCountError->wordWrap());
    QVERIFY(ui.lblCountError->text().isEmpty());
}

void TestStreamDialog::checkPortRate_data()
{
    QTest::addColumn<QString>("text");
    QTest::addColumn<int>("kind");
    QTest::addColumn<bool>("ok");
    QTest::addColumn<double>("value");

    const int frame = int(PortRateKind::Frame);
    const int bit = int(PortRateKind::Bit);

    QTest::newRow("frame 1500") << "1500" << frame << true << 1500.0;
    QTest::newRow("frame 1,500") << "1,500" << frame << true << 1500.0;
    QTest::newRow("frame 2.5 kpps") << "2.5 kpps" << frame << true << 2500.0;
    QTest::newRow("frame 1.5M") << "1.5M" << frame << true << 1.5e6;
    QTest::newRow("frame 1.5 Mpps") << "1.5 Mpps" << frame << true << 1.5e6;
    QTest::newRow("frame 10 pps") << "10 pps" << frame << true << 10.0;
    QTest::newRow("frame misplaced group") << "1,5" << frame << false << 0.0;
    QTest::newRow("frame zero") << "0" << frame << false << 0.0;
    QTest::newRow("frame negative") << "-5" << frame << false << 0.0;
    QTest::newRow("frame letters") << "abc" << frame << false << 0.0;
    QTest::newRow("frame empty") << "" << frame << false << 0.0;
    QTest::newRow("frame unknown unit") << "5 xyz" << frame << false << 0.0;
    QTest::newRow("frame infinite") << "1e308 Mpps" << frame << false << 0.0;

    QTest::newRow("bit 100 Mbps") << "100 Mbps" << bit << true << 1e8;
    QTest::newRow("bit 1 Gb/s") << "1 Gb/s" << bit << true << 1e9;
    QTest::newRow("bit 1g") << "1g" << bit << true << 1e9;
    QTest::newRow("bit 64 kb/s") << "64 kb/s" << bit << true << 64000.0;
    QTest::newRow("bit 1,000 bps") << "1,000 bps" << bit << true << 1000.0;
    QTest::newRow("bit zero") << "0 Mbps" << bit << false << 0.0;
}

void TestStreamDialog::checkPortRate()
{
    QFETCH(QString, text);
    QFETCH(int, kind);
    QFETCH(bool, ok);
    QFETCH(double, value);

    const QLocale en(QLocale::English, QLocale::UnitedStates);
    const PortRateKind k = PortRateKind(kind);
    const RateCheck r = checkPortRateInput(text, k, en);
    QCOMPARE(r.ok, ok);
    QCOMPARE(r.value, value);
    if (ok)
        QVERIFY(r.error.isEmpty());
    else
        QCOMPARE(r.error, portRateInputError(k, en));
}

void TestStreamDialog::checkPortRateGerman()
{
    const QLocale de(QLocale::German, QLocale::Germany);

    const RateCheck a = checkPortRateInput("1.500", PortRateKind::Frame, de);
    QVERIFY(a.ok);
    QCOMPARE(a.value, 1500.0);

    const RateCheck b = checkPortRateInput("2,5 Mpps", PortRateKind::Frame, de);
    QVERIFY(b.ok);
    QCOMPARE(b.value, 2.5e6);

    const RateCheck c = checkPortRateInput("1,5", PortRateKind::Frame, de);
    QVERIFY(c.ok);
    QCOMPARE(c.value, 1.5);
}

void TestStreamDialog::portRateErrorExamples()
{
    const QLocale en(QLocale::English, QLocale::UnitedStates);
    const QString frame = portRateInputError(PortRateKind::Frame, en);
    QVERIFY(frame.contains("2.5"));
    QVERIFY(frame.contains("1,500"));
    QVERIFY(frame.contains("1.5 Mpps"));

    const QString bit = portRateInputError(PortRateKind::Bit, en);
    QVERIFY(bit.contains("1,500"));
    QVERIFY(bit.contains("2.5 Mbps"));
    QVERIFY(bit.contains("1 Gbps"));

    const QString de = portRateInputError(PortRateKind::Frame,
            QLocale(QLocale::German, QLocale::Germany));
    QVERIFY(de.contains("2,5"));
    QVERIFY(de.contains("1.500"));
}

void TestStreamDialog::streamControlTabName()
{
    QVERIFY(ui.streamControlTab);
    const int i = ui.twTopLevel->indexOf(ui.streamControlTab);
    QVERIFY(i >= 0);
    QCOMPARE(ui.twTopLevel->tabText(i), QString("Stream Control"));
}

void TestStreamDialog::editorUnknownFeatures_data()
{
    QTest::addColumn<QString>("text"); // of the stream
    QTest::addColumn<bool>("unknown");

    const QString payload = "protocol { protocol_id { id: 101 } ";
    QTest::newRow("plain") << QString("core { frame_len: 64 }") << false;
    QTest::newRow("seed only") << QString("core { random_seed: 1 }") << false;
    QTest::newRow("length list")
        << QString("core { len_mode: e_fl_list }") << true;
    QTest::newRow("list modifier")
        << payload + "variable_field { mode: kList list_values: 1 } }" << true;
    QTest::newRow("repeat 2")
        << payload + "variable_field { repeat: 2 } }" << true;
    QTest::newRow("repeat 1")
        << payload + "variable_field { repeat: 1 } }" << false;
}

void TestStreamDialog::editorUnknownFeatures()
{
    QFETCH(QString, text);
    QFETCH(bool, unknown);
    OstProto::Stream stream;
    stream.mutable_stream_id()->set_id(1);
    QVERIFY(google::protobuf::TextFormat::MergeFromString(text.toStdString(),
                                                          &stream));
    QCOMPARE(streamUsesEditorUnknownFeatures(stream), unknown);
}

void TestStreamDialog::editorRefusalNamesStream()
{
    OstProto::Stream stream;
    QVERIFY(editorRefusalText(stream, 3).contains("Stream 3 "));
    // A name of somebody else's file: one line, cut short, kept as text
    stream.mutable_core()->set_name("<b>a\nb%1" + std::string(200, 'x'));
    const QString text = editorRefusalText(stream, 3);
    QVERIFY2(text.contains("Stream \"<b>a b%1xxx"), qPrintable(text));
    QVERIFY(!text.contains(QString(50, 'x')));
    QVERIFY(text.contains("scenario"));
}

// The dialog has no control for the sequence numbers: it opens the stream, and
// storing the page of the signature keeps them
void TestStreamDialog::editorKeepsSequenceNumbers()
{
    if (!OstProtocolManager)
        OstProtocolManager = new ProtocolManager();
    OstProto::Stream proto;
    QVERIFY(google::protobuf::TextFormat::MergeFromString(
        "stream_id { id: 1 } protocol { protocol_id { id: 100 } } "
        "protocol { protocol_id { id: 105 } [OstProto.sign] { "
        "stream_guid: 5 sequence_numbers: true } }", &proto));
    QVERIFY(!streamUsesEditorUnknownFeatures(proto));
    StreamBase stream;
    stream.protoDataCopyFrom(proto);

    std::unique_ptr<ProtocolListIterator> iter(
        stream.createProtocolListIterator());
    iter->next();
    AbstractProtocol *sign = iter->next();
    SignConfigForm form;
    form.loadWidget(sign);
    form.storeWidget(sign);

    OstProto::Stream stored;
    stream.protoDataCopyInto(stored);
    QCOMPARE(stored.protocol_size(), 2);
    const OstProto::Sign &data =
        stored.protocol(1).GetExtension(OstProto::sign);
    QCOMPARE(data.stream_guid(), 5u);
    QVERIFY(data.sequence_numbers());
}

void TestStreamDialog::applyRefusalText()
{
    OstProto::StreamConfigList streams;
    for (int i = 0; i < 12; i++) {
        OstProto::Stream *stream = streams.add_stream();
        stream->mutable_stream_id()->set_id(i);
        stream->mutable_core()->set_random_seed(1);
        if (i != 1)
            stream->mutable_core()->set_name("s" + std::to_string(i));
    }
    const QString text = refusedApplyText(
        streams, refusedStreams(legacyCapabilities(), streams));
    QVERIFY2(text.contains("Stream \"s0\": the engine of the port does not "
                           "support a random seed"), qPrintable(text));
    QVERIFY(text.contains("Stream 2: "));
    QVERIFY(text.contains("Stream \"s9\""));
    QVERIFY(!text.contains("s10"));
    QVERIFY(text.endsWith("and 2 more"));
}

void TestStreamDialog::pythonExportRefusesNewFeatures()
{
    QTemporaryDir dir;
    const QString path = dir.filePath("streams.py");
    const auto read = [&] {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    };
    QFile old(path);
    QVERIFY(old.open(QIODevice::WriteOnly));
    old.write("old");
    old.close();

    OstProto::StreamConfigList streams;
    streams.mutable_port_id()->set_id(0);
    OstProto::Stream *stream = streams.add_stream();
    stream->mutable_stream_id()->set_id(1);
    stream->mutable_core()->set_random_seed(7);
    PythonFileFormat format;
    QString error;
    QVERIFY(!format.save(streams, path, error));
    QVERIFY2(error.contains("core.random_seed of stream 1"),
             qPrintable(error));
    QCOMPARE(read(), "old");

    stream->mutable_core()->clear_random_seed();
    QVERIFY(format.save(streams, path, error));
    QVERIFY(read().contains("stream_cfg"));
}

int main(int argc, char *argv[])
{
    // Widgets are created without showing them; no display needed
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    TestStreamDialog test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_streamdialog.moc"
