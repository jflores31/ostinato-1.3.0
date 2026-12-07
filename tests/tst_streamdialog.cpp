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
// shown next to the length group, the Delete Streams confirmation box and the
// rate arithmetic that keeps what the user typed in Bits/Sec.
#include "deletestreamsbox.h"
#include "framelenfeedback.h"
#include "ratecalc.h"
#include "ratefeedback.h"
#include "statuscolor.h"
#include "ui_streamconfigdialog.h"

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

    void streamControlTabName();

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
    RateFeedback *rateFb_ = nullptr;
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
    rateFb_ = new RateFeedback(ui.lblRateError, dlg_);
    rateFb_->addField(ui.lePacketsPerSec, &packetShown_);
    rateFb_->addField(ui.leBurstsPerSec, &burstShown_);
    rateFb_->addField(ui.leBitsPerSec, &bitShown_);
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
        DeleteStreamsButtons b = setupDeleteStreamsBox(box, 1);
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
        DeleteStreamsButtons b = setupDeleteStreamsBox(box, 3);
        QCOMPARE(box.text(), QString("Delete the 3 selected streams?"));
        QCOMPARE(box.defaultButton(), b.cancel);
        QCOMPARE(box.escapeButton(), b.cancel);
    }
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

void TestStreamDialog::streamControlTabName()
{
    QVERIFY(ui.streamControlTab);
    const int i = ui.twTopLevel->indexOf(ui.streamControlTab);
    QVERIFY(i >= 0);
    QCOMPARE(ui.twTopLevel->tabText(i), QString("Stream Control"));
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
