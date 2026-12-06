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
// and the token store in the settings (client/rpctokenstore.h).

#include "rpctokenstore.h"
#include "tokendialog.h"
#include "tokenpromptqueue.h"

#include <QCheckBox>
#include <QDialogButtonBox>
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
};

QTEST_MAIN(TestTokenPrompt)
#include "tst_tokenprompt.moc"
