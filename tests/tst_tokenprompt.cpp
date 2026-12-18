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

// Unit tests for the token prompts of the GUI: the queue that asks for one
// token at a time (client/tokenpromptqueue.h), the dialog (client/tokendialog.h)
// and the token store in the settings (client/rpctokenstore.h); and the
// certificate of a drone the user is asked to trust (client/certtrustdialog.h)
// and the TLS store in the settings (client/rpctlsstore.h).

#include "certtrustdialog.h"
#include "rpctlsstore.h"
#include "rpctokenstore.h"
#include "tokendialog.h"
#include "tokenpromptqueue.h"

#include <QApplication>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QFontDatabase>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

class TestTokenPrompt : public QObject
{
    Q_OBJECT

private slots:
    void firstRequestPromptsAtOnce()
    {
        TokenPromptQueue q;
        QSignalSpy prompt(&q, &TokenPromptQueue::promptNeeded);
        QVERIFY(!q.isBusy());

        q.request(7);
        QCOMPARE(prompt.count(), 1);
        QCOMPARE(prompt.at(0).at(0).toUInt(), 7u);
        QVERIFY(q.isBusy());
        QCOMPARE(q.queued(), 0);
    }

    void secondRequestWaits()
    {
        TokenPromptQueue q;
        QSignalSpy prompt(&q, &TokenPromptQueue::promptNeeded);

        q.request(1);
        q.request(2);
        QCOMPARE(prompt.count(), 1);
        QCOMPARE(q.queued(), 1);
        QVERIFY(q.isBusy());
    }

    void duplicateRequestIgnored()
    {
        TokenPromptQueue q;
        QSignalSpy prompt(&q, &TokenPromptQueue::promptNeeded);

        q.request(1);
        q.request(1);               // the one being asked
        q.request(2);
        q.request(2);               // one in the queue
        QCOMPARE(prompt.count(), 1);
        QCOMPARE(q.queued(), 1);
    }

    void finishedPromptsNextInOrder()
    {
        TokenPromptQueue q;
        QSignalSpy prompt(&q, &TokenPromptQueue::promptNeeded);

        q.request(1);
        q.request(2);
        q.request(3);
        QCOMPARE(prompt.count(), 1);

        q.finished();
        QCOMPARE(prompt.count(), 2);
        QCOMPARE(prompt.at(1).at(0).toUInt(), 2u);
        QCOMPARE(q.queued(), 1);

        q.finished();
        QCOMPARE(prompt.count(), 3);
        QCOMPARE(prompt.at(2).at(0).toUInt(), 3u);
        QCOMPARE(q.queued(), 0);
        QVERIFY(q.isBusy());
    }

    void finishedWhenEmptyGoesIdle()
    {
        TokenPromptQueue q;
        QSignalSpy prompt(&q, &TokenPromptQueue::promptNeeded);

        q.request(1);
        q.finished();
        QVERIFY(!q.isBusy());
        QCOMPARE(prompt.count(), 1);

        // A new request asks at once, and the same id can be asked again
        q.request(1);
        QCOMPARE(prompt.count(), 2);
        QCOMPARE(prompt.at(1).at(0).toUInt(), 1u);
        QVERIFY(q.isBusy());
    }

    void tokenStoreRoundTrip()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString ini = dir.filePath("tokens.ini");
        const QByteArray token("0123456789abcdef");

        {
            QSettings s(ini, QSettings::IniFormat);
            QCOMPARE(storedRpcToken(s, "127.0.0.1", 7878), QByteArray());

            storeRpcToken(s, "127.0.0.1", 7878, token);
            QCOMPARE(storedRpcToken(s, "127.0.0.1", 7878), token);
            QCOMPARE(storedRpcToken(s, "127.0.0.1", 7879), QByteArray());
            QCOMPARE(storedRpcToken(s, "localhost", 7878), QByteArray());
            QCOMPARE(rpcTokenSettingsKey("127.0.0.1", 7878),
                     QString("RpcTokens/127.0.0.1:7878"));
            // A zone id holds "%3": the port must not replace it
            QCOMPARE(rpcTokenSettingsKey("fe80::1%3", 7878),
                     QString("RpcTokens/fe80::1%3:7878"));
            s.sync();
        }

        // What QSettings writes, for the README
        QFile f(ini);
        QVERIFY(f.open(QIODevice::ReadOnly | QIODevice::Text));
        const QString text = QString::fromUtf8(f.readAll());
        f.close();
        qInfo().noquote() << "INI written by QSettings:\n" << text;
        QVERIFY(text.contains("[RpcTokens]"));

        {
            QSettings s(ini, QSettings::IniFormat);
            QCOMPARE(storedRpcToken(s, "127.0.0.1", 7878), token);

            // Storing an empty token removes the key
            storeRpcToken(s, "127.0.0.1", 7878, QByteArray());
            QVERIFY(!s.contains(rpcTokenSettingsKey("127.0.0.1", 7878)));
            QCOMPARE(storedRpcToken(s, "127.0.0.1", 7878), QByteArray());

            storeRpcToken(s, "192.0.2.10", 7878, token);
            removeRpcToken(s, "192.0.2.10", 7878);
            QVERIFY(!s.contains(rpcTokenSettingsKey("192.0.2.10", 7878)));
        }
    }

    void tokenMemoryOrder()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QSettings s(dir.filePath("tokens.ini"), QSettings::IniFormat);
        const QByteArray remembered("remembered-token-0123");
        const QByteArray automatic("automatic-token-01234");
        const QByteArray entered("entered-token-0123456");

        RpcTokenMemory m;
        QCOMPARE(m.token("127.0.0.1", 7878, &s), QByteArray());
        QCOMPARE(m.token("127.0.0.1", 7878, nullptr), QByteArray());

        storeRpcToken(s, "127.0.0.1", 7878, remembered);
        QCOMPARE(m.token("127.0.0.1", 7878, &s), remembered);
        QCOMPARE(m.token("127.0.0.1", 7878, nullptr), QByteArray());

        m.setAutomatic("127.0.0.1", 7878, automatic);
        QCOMPARE(m.token("127.0.0.1", 7878, &s), automatic);

        m.setEntered("127.0.0.1", 7878, entered);
        QVERIFY(m.hasEntered("127.0.0.1", 7878));
        QCOMPARE(m.token("127.0.0.1", 7878, &s), entered);

        // Other port or host are not affected ("localhost" is not 127.0.0.1)
        QCOMPARE(m.token("127.0.0.1", 7879, &s), QByteArray());
        QCOMPARE(m.token("localhost", 7878, &s), QByteArray());
        QVERIFY(!m.hasEntered("127.0.0.1", 7879));
        QVERIFY(!m.hasEntered("localhost", 7878));

        m.forgetEntered("127.0.0.1", 7878);
        QVERIFY(!m.hasEntered("127.0.0.1", 7878));
        QCOMPARE(m.token("127.0.0.1", 7878, &s), automatic);

        // An empty token removes the entered one
        m.setEntered("127.0.0.1", 7878, entered);
        QCOMPARE(m.token("127.0.0.1", 7878, &s), entered);
        m.setEntered("127.0.0.1", 7878, QByteArray());
        QVERIFY(!m.hasEntered("127.0.0.1", 7878));
        QCOMPARE(m.token("127.0.0.1", 7878, &s), automatic);
    }

    void tokenMemoryCanForget()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QSettings s(dir.filePath("tokens.ini"), QSettings::IniFormat);

        RpcTokenMemory m;
        QVERIFY(!m.canForget("127.0.0.1", 7878, &s));

        // The automatic token does not count
        m.setAutomatic("127.0.0.1", 7878, "automatic-token-01234");
        QVERIFY(!m.canForget("127.0.0.1", 7878, &s));

        storeRpcToken(s, "127.0.0.1", 7878, "remembered-token-0123");
        QVERIFY(m.canForget("127.0.0.1", 7878, &s));
        QVERIFY(!m.canForget("127.0.0.1", 7879, &s));
        removeRpcToken(s, "127.0.0.1", 7878);
        QVERIFY(!m.canForget("127.0.0.1", 7878, &s));

        m.setEntered("127.0.0.1", 7878, "entered-token-0123456");
        QVERIFY(m.canForget("127.0.0.1", 7878, &s));
        QVERIFY(m.canForget("127.0.0.1", 7878, nullptr));
        m.forgetEntered("127.0.0.1", 7878);
        QVERIFY(!m.canForget("127.0.0.1", 7878, &s));
    }

    void tokenDialogChangeMode()
    {
        TokenDialog dlg("127.0.0.1:7878", TokenDialog::Purpose::Change, true);
        auto *edit = dlg.findChild<QLineEdit*>("tokenEdit");
        auto *remember = dlg.findChild<QCheckBox*>("rememberCheck");
        auto *buttons = dlg.findChild<QDialogButtonBox*>();
        QVERIFY(edit != nullptr);
        QVERIFY(remember != nullptr);
        QVERIFY(buttons != nullptr);

        QCOMPARE(dlg.windowTitle(), QString("Drone Token"));
        QVERIFY(remember->isChecked());
        QVERIFY(dlg.remember());

        bool foundLabel = false;
        for (auto *label : dlg.findChildren<QLabel*>()) {
            if (label->text().contains("from the next connection"))
                foundLabel = true;
        }
        QVERIFY(foundLabel);

        QPushButton *ok = buttons->button(QDialogButtonBox::Ok);
        QVERIFY(ok != nullptr);
        QVERIFY(!ok->isEnabled());
        edit->setText("abc");
        QVERIFY(ok->isEnabled());
        edit->clear();
        QVERIFY(!ok->isEnabled());
    }

    void tokenDialogDefaults()
    {
        TokenDialog dlg("127.0.0.1:7878");
        auto *edit = dlg.findChild<QLineEdit*>("tokenEdit");
        auto *remember = dlg.findChild<QCheckBox*>("rememberCheck");
        auto *buttons = dlg.findChild<QDialogButtonBox*>();
        QVERIFY(edit != nullptr);
        QVERIFY(remember != nullptr);
        QVERIFY(buttons != nullptr);

        QCOMPARE(dlg.windowTitle(), QString("Drone Token"));
        QCOMPARE(edit->echoMode(), QLineEdit::Password);
        QVERIFY(!remember->isChecked());
        QVERIFY(!dlg.remember());
        QCOMPARE(dlg.token(), QByteArray());

        QPushButton *ok = buttons->button(QDialogButtonBox::Ok);
        QVERIFY(ok != nullptr);
        QVERIFY(!ok->isEnabled());

        edit->setText(QString::fromUtf8("clave-\xc3\xb1"));
        QVERIFY(ok->isEnabled());
        QCOMPARE(dlg.token(), QString::fromUtf8("clave-\xc3\xb1").toUtf8());

        remember->setChecked(true);
        QVERIFY(dlg.remember());

        edit->clear();
        QVERIFY(!ok->isEnabled());
    }

    // The user compares the fingerprint with the one drone prints: it can be
    // selected and copied, and Enter does not trust it
    void certTrustDialogShowsFingerprint()
    {
        const QByteArray fingerprint(
            "B0:78:45:ED:6C:B4:70:E9:EE:31:52:65:DE:B6:F1:3D:89:00:CF:C3:7E:3F:"
            "14:AA:93:84:6A:65:95:72:27:CD");
        CertTrustDialog dlg("192.0.2.10:7878", fingerprint);
        QCOMPARE(dlg.windowTitle(), QString("Trust Drone Certificate"));

        bool foundInfo = false;
        for (auto *label : dlg.findChildren<QLabel*>()) {
            if (label->text().contains("192.0.2.10:7878")
                    && label->text().contains("has not trusted yet"))
                foundInfo = true;
        }
        QVERIFY(foundInfo);

        auto *label = dlg.findChild<QLabel*>("fingerprintLabel");
        QVERIFY(label != nullptr);
        QCOMPARE(label->text(), QString::fromLatin1(fingerprint));
        QVERIFY(label->textInteractionFlags() & Qt::TextSelectableByMouse);
        QVERIFY(label->textInteractionFlags() & Qt::TextSelectableByKeyboard);
        QVERIFY(label->font().fixedPitch());

        auto *buttons = dlg.findChild<QDialogButtonBox*>();
        QVERIFY(buttons != nullptr);
        QPushButton *trust = nullptr;
        QPushButton *defaultButton = nullptr;
        for (auto *button : buttons->findChildren<QPushButton*>()) {
            if (button->text() == "Trust and Connect")
                trust = button;
            if (button->isDefault())
                defaultButton = button;
        }
        QVERIFY(trust != nullptr);
        QCOMPARE(buttons->buttonRole(trust), QDialogButtonBox::AcceptRole);
        QVERIFY(defaultButton != nullptr);
        QCOMPARE(buttons->buttonRole(defaultButton),
                 QDialogButtonBox::RejectRole);

        trust->click();
        QCOMPARE(dlg.result(), int(QDialog::Accepted));

        CertTrustDialog cancelled("192.0.2.10:7878", fingerprint);
        auto *cancel = cancelled.findChild<QDialogButtonBox*>()->button(
                           QDialogButtonBox::Cancel);
        QVERIFY(cancel != nullptr);
        cancel->click();
        QCOMPARE(cancelled.result(), int(QDialog::Rejected));
    }

    // No key trusts by accident: the focus starts on Cancel (Space presses the
    // button with the focus, Enter the default one). Otherwise the focus goes
    // to the first button of the tab chain ("Trust and Connect" on Windows),
    // which the offscreen platform does not show: the dialog chooses it itself
    // when shown, before the window is activated
    void certTrustDialogFocusStartsOnCancel()
    {
        CertTrustDialog dlg("192.0.2.10:7878", QByteArray("B0:78"));
        QWidget *cancel = dlg.findChild<QDialogButtonBox*>()->button(
                              QDialogButtonBox::Cancel);
        dlg.show();
        QCOMPARE(dlg.focusWidget(), cancel);
    }

    // A theme sets the family of every widget ("*"): the fingerprint stays in
    // the fixed font
    void certTrustDialogKeepsFixedFontUnderTheme()
    {
        const QString fixedFamily =
            QFontDatabase::systemFont(QFontDatabase::FixedFont).family();
        const QString other = fixedFamily == "Arial" ? "Verdana" : "Arial";
        qApp->setStyleSheet(QString("* { font-family: \"%1\"; }").arg(other));
        CertTrustDialog dlg("192.0.2.10:7878", QByteArray("B0:78"));
        auto *label = dlg.findChild<QLabel*>("fingerprintLabel");
        QVERIFY(label != nullptr);
        label->ensurePolished();
        const QString family = label->font().family();
        qApp->setStyleSheet(QString());
        QCOMPARE(family, fixedFamily);
    }

    void tlsStoreRoundTrip()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString ini = dir.filePath("tls.ini");
        const QByteArray fingerprint("B0:78:45:ED:6C:B4:70:E9:EE:31:52:65:DE:B6:"
                                     "F1:3D:89:00:CF:C3:7E:3F:14:AA:93:84:6A:"
                                     "65:95:72:27:CD");
        const QByteArray token("0123456789abcdef");

        QSettings s(ini, QSettings::IniFormat);
        QVERIFY(!storedUseRpcTls(s, "127.0.0.1", 7878));
        QCOMPARE(pinnedRpcCertificate(s, "127.0.0.1", 7878), QByteArray());
        QCOMPARE(rpcTlsSettingsKey("127.0.0.1", 7878),
                 QString("RpcTls/127.0.0.1:7878"));
        QCOMPARE(rpcCertificateSettingsKey("127.0.0.1", 7878),
                 QString("RpcCertificates/127.0.0.1:7878"));
        // A zone id holds "%3": the port must not replace it
        QCOMPARE(rpcTlsSettingsKey("fe80::1%3", 7878),
                 QString("RpcTls/fe80::1%3:7878"));

        storeUseRpcTls(s, "127.0.0.1", 7878, true);
        QVERIFY(s.contains("RpcTls/127.0.0.1:7878"));
        QVERIFY(storedUseRpcTls(s, "127.0.0.1", 7878));
        QVERIFY(!storedUseRpcTls(s, "127.0.0.1", 7879));
        QVERIFY(!storedUseRpcTls(s, "localhost", 7878));

        pinRpcCertificate(s, "127.0.0.1", 7878, fingerprint);
        QVERIFY(s.contains("RpcCertificates/127.0.0.1:7878"));
        QCOMPARE(pinnedRpcCertificate(s, "127.0.0.1", 7878), fingerprint);
        QCOMPARE(pinnedRpcCertificate(s, "127.0.0.1", 7879), QByteArray());

        // What QSettings writes, for the README
        s.sync();
        QFile f(ini);
        QVERIFY(f.open(QIODevice::ReadOnly | QIODevice::Text));
        const QString text = QString::fromUtf8(f.readAll());
        f.close();
        qInfo().noquote() << "INI written by QSettings:\n" << text;
        QVERIFY(text.contains("[RpcTls]"));
        QVERIFY(text.contains("[RpcCertificates]"));

        // Forgetting the certificate leaves the token and the TLS setting
        storeRpcToken(s, "127.0.0.1", 7878, token);
        forgetRpcCertificate(s, "127.0.0.1", 7878);
        QVERIFY(!s.contains("RpcCertificates/127.0.0.1:7878"));
        QCOMPARE(pinnedRpcCertificate(s, "127.0.0.1", 7878), QByteArray());
        QCOMPARE(storedRpcToken(s, "127.0.0.1", 7878), token);
        QVERIFY(storedUseRpcTls(s, "127.0.0.1", 7878));

        // Turning TLS off removes the key
        storeUseRpcTls(s, "127.0.0.1", 7878, false);
        QVERIFY(!s.contains("RpcTls/127.0.0.1:7878"));
        QVERIFY(!storedUseRpcTls(s, "127.0.0.1", 7878));
    }
};

int main(int argc, char *argv[])
{
    // Widgets are created without showing them; no display needed
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    TestTokenPrompt test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_tokenprompt.moc"
