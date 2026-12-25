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

// Unit tests for the optional RPC token (rpc/rpctoken.h, server/versioncheck.h):
// comparison, reading the setting, redaction of the token in debug dumps, the
// version check of drone and its pause after a wrong token (rpc/authpause.h).

#include "authpause.h"
#include "rpctoken.h"
#include "versioncheck.h"
#include "fileformat.pb.h"
#include "pbrpccontroller.h"
#include "protocol.pb.h"

#include <QRegularExpression>
#include <QtTest>

Q_DECLARE_METATYPE(VersionCheck)
Q_DECLARE_METATYPE(OstProto::VersionCompatibility::Compatibility)

class TestRpcToken : public QObject
{
    Q_OBJECT

private slots:
    void tokenMatches_data()
    {
        QTest::addColumn<QByteArray>("expected");
        QTest::addColumn<QByteArray>("given");
        QTest::addColumn<bool>("match");

        QTest::newRow("equal") << QByteArray("0123456789abcdef")
                               << QByteArray("0123456789abcdef") << true;
        QTest::newRow("same length, different")
            << QByteArray("0123456789abcdef") << QByteArray("0123456789abcdeg")
            << false;
        QTest::newRow("different length")
            << QByteArray("0123456789abcdef") << QByteArray("0123456789abcde")
            << false;
        QTest::newRow("empty vs not empty")
            << QByteArray() << QByteArray("0123456789abcdef") << false;
        QTest::newRow("not empty vs empty")
            << QByteArray("0123456789abcdef") << QByteArray() << false;
        QTest::newRow("both empty") << QByteArray() << QByteArray() << true;
        QTest::newRow("equal non ASCII")
            << QString::fromUtf8("clave-\xc3\xb1\xc3\xa1-0123456789").toUtf8()
            << QString::fromUtf8("clave-\xc3\xb1\xc3\xa1-0123456789").toUtf8()
            << true;
    }

    void tokenMatches()
    {
        QFETCH(QByteArray, expected);
        QFETCH(QByteArray, given);
        QFETCH(bool, match);
        QCOMPARE(rpcTokenMatches(expected, given), match);
    }

    void tokenFromSetting_data()
    {
        QTest::addColumn<QVariant>("value");
        QTest::addColumn<bool>("ok");
        QTest::addColumn<QByteArray>("token");
        QTest::addColumn<QString>("problem");

        QTest::newRow("invalid variant") << QVariant() << true << QByteArray()
                                         << QString();
        QTest::newRow("empty string") << QVariant(QString()) << true
                                      << QByteArray() << QString();
        QTest::newRow("15 characters")
            << QVariant(QString("012345678901234")) << false << QByteArray()
            << QString("too short");
        QTest::newRow("16 characters")
            << QVariant(QString("0123456789abcdef")) << true
            << QByteArray("0123456789abcdef") << QString();
        QTest::newRow("16 characters non ASCII")
            << QVariant(QString::fromUtf8("\xc3\xb1" "123456789abcdef"))
            << true << QString::fromUtf8("\xc3\xb1" "123456789abcdef").toUtf8()
            << QString();
        QTest::newRow("string list (comma)")
            << QVariant(QStringList{"abcdefgh", "ijklmnop"}) << false
            << QByteArray() << QString("comma");
    }

    void tokenFromSetting()
    {
        QFETCH(QVariant, value);
        QFETCH(bool, ok);
        QFETCH(QByteArray, token);
        QFETCH(QString, problem);

        QByteArray got("untouched");
        QString why;
        QCOMPARE(rpcTokenFromSetting(value, &got, &why), ok);
        if (ok) {
            QCOMPARE(got, token);
        }
        else {
            QVERIFY2(why.contains(problem), qPrintable(why));
        }
    }

    void redactedDebugString()
    {
        OstProto::VersionInfo info;
        info.set_version("1.3");
        info.set_auth_token("s3cret-token-0123");

        const std::string text = rpcRedactedDebugString(info);
        QVERIFY(text.find("s3cret") == std::string::npos);
        QVERIFY(text.find("<redacted>") != std::string::npos);
        QVERIFY(text.find("1.3") != std::string::npos);

        // The original message is untouched
        QCOMPARE(QString::fromStdString(info.auth_token()),
                 QString("s3cret-token-0123"));
    }

    void redactedDebugStringWithoutToken()
    {
        OstProto::VersionInfo info;
        info.set_version("1.3");
        QCOMPARE(rpcRedactedDebugString(info), info.DebugString());

        OstProto::PortId portId;
        portId.set_id(3);
        QCOMPARE(rpcRedactedDebugString(portId), portId.DebugString());
    }

    // 'lease_id' is a secret too, in requests and in replies
    void redactedDebugStringLeaseId()
    {
        OstProto::LeaseRequest request;
        request.set_owner("kept");
        OstProto::LeaseReply reply;
        reply.set_notes("kept");
        QCOMPARE(rpcRedactedDebugString(request), request.DebugString());
        QCOMPARE(rpcRedactedDebugString(reply), reply.DebugString());

        request.set_lease_id("s3cret-lease-0123");
        reply.set_lease_id("s3cret-lease-0123");
        for (const std::string &text : {rpcRedactedDebugString(request),
                                        rpcRedactedDebugString(reply)}) {
            QVERIFY(text.find("s3cret") == std::string::npos);
            QVERIFY(text.find("<redacted>") != std::string::npos);
            QVERIFY(text.find("kept") != std::string::npos);
        }
        // The original messages are untouched
        QCOMPARE(request.lease_id(), std::string("s3cret-lease-0123"));
        QCOMPARE(reply.lease_id(), std::string("s3cret-lease-0123"));
    }

    void versionCheck_data()
    {
        using C = OstProto::VersionCompatibility;
        const QByteArray T("0123456789abcdef");
        const QByteArray other("fedcba9876543210");

        QTest::addColumn<QByteArray>("droneToken");
        QTest::addColumn<QByteArray>("sentToken");
        QTest::addColumn<QString>("clientVersion");
        QTest::addColumn<VersionCheck>("outcome");
        QTest::addColumn<C::Compatibility>("result");
        QTest::addColumn<bool>("authFailed");
        QTest::addColumn<QString>("notes");

        const QString authNote(kRpcAuthFailedNote);

        QTest::newRow("no token, none sent")
            << QByteArray() << QByteArray() << "1.3.0" << VersionCheck::Accepted
            << C::kCompatible << false << QString();
        QTest::newRow("no token, any sent")
            << QByteArray() << QByteArray("cualquier-cosa-123") << "1.3.0"
            << VersionCheck::Accepted << C::kCompatible << false << QString();
        QTest::newRow("token, none sent")
            << T << QByteArray() << "1.3.0" << VersionCheck::Refused
            << C::kIncompatible << true << authNote;
        QTest::newRow("token, other sent")
            << T << other << "1.3.0" << VersionCheck::Refused
            << C::kIncompatible << true << authNote;
        QTest::newRow("token, right sent")
            << T << T << "1.3.0" << VersionCheck::Accepted << C::kCompatible
            << false << QString();
        QTest::newRow("token, right sent, old version")
            << T << T << "0.9" << VersionCheck::Refused << C::kIncompatible
            << false << QString("Drone needs controller version 1.3.x");
        QTest::newRow("no token, invalid version")
            << QByteArray() << QByteArray() << "1" << VersionCheck::Invalid
            << C::kIncompatible << false << QString();
        QTest::newRow("token, none sent, invalid version")
            << T << QByteArray() << "1" << VersionCheck::Refused
            << C::kIncompatible << true << authNote;
    }

    void versionCheck()
    {
        using C = OstProto::VersionCompatibility;
        QFETCH(QByteArray, droneToken);
        QFETCH(QByteArray, sentToken);
        QFETCH(QString, clientVersion);
        QFETCH(VersionCheck, outcome);
        QFETCH(C::Compatibility, result);
        QFETCH(bool, authFailed);
        QFETCH(QString, notes);

        OstProto::VersionInfo request;
        request.set_version(clientVersion.toStdString());
        if (!sentToken.isEmpty())
            request.set_auth_token(sentToken.toStdString());

        C reply;
        QCOMPARE(checkClientVersion(droneToken, "1.3.0", request, &reply),
                 outcome);
        if (outcome == VersionCheck::Invalid) {
            // The reply is not touched
            QVERIFY(!reply.has_result());
            QVERIFY(!reply.has_notes());
            return;
        }
        QCOMPARE(reply.result(), result);
        QCOMPARE(reply.auth_failed(), authFailed);
        QCOMPARE(QString::fromStdString(reply.notes()), notes);
    }

    void applyVersionCheck_data()
    {
        QTest::addColumn<VersionCheck>("outcome");
        QTest::addColumn<QString>("clientName");
        QTest::addColumn<bool>("notif");
        QTest::addColumn<bool>("disconnect");
        QTest::addColumn<bool>("failed");

        QTest::newRow("accepted, ostinato")
            << VersionCheck::Accepted << "ostinato" << true << false << false;
        QTest::newRow("accepted, python-ostinato")
            << VersionCheck::Accepted << "python-ostinato" << false << false
            << false;
        QTest::newRow("refused")
            << VersionCheck::Refused << "ostinato" << true << true << false;
        QTest::newRow("invalid")
            << VersionCheck::Invalid << "ostinato" << true << true << true;
    }

    void applyVersionCheck()
    {
        QFETCH(VersionCheck, outcome);
        QFETCH(QString, clientName);
        QFETCH(bool, notif);
        QFETCH(bool, disconnect);
        QFETCH(bool, failed);

        PbRpcController controller(new OstProto::VersionInfo,
                                   new OstProto::VersionCompatibility);
        OstProto::VersionInfo request;
        request.set_client_name(clientName.toStdString());

        ::applyVersionCheck(outcome, request, &controller);
        QCOMPARE(controller.NotifEnabled(), notif);
        QCOMPARE(controller.Disconnect(), disconnect);
        QCOMPARE(controller.Failed(), failed);
    }

    void newTokenIsRandomHex()
    {
        const QByteArray a = newRpcToken();
        const QByteArray b = newRpcToken();

        QCOMPARE(a.size(), 64);
        QVERIFY2(QRegularExpression("^[0-9a-f]{64}$")
                     .match(QString::fromLatin1(a)).hasMatch(),
                 "not 64 lowercase hex characters");
        QVERIFY(a != b);

        QByteArray got;
        QString why;
        QVERIFY(rpcTokenFromSetting(QVariant(QString::fromLatin1(a)), &got,
                                    &why));
        QCOMPARE(got, a);
    }

    void takeTokenEnvironment()
    {
        qunsetenv(kRpcTokenEnvVar);
        QCOMPARE(takeRpcTokenEnvironment(), QString());

        qputenv(kRpcTokenEnvVar, "0123456789abcdef0123");
        QCOMPARE(takeRpcTokenEnvironment(), QString("0123456789abcdef0123"));
        QVERIFY(!qEnvironmentVariableIsSet(kRpcTokenEnvVar));
    }

    void tokenMatchesAny()
    {
        const QByteArray a("0123456789abcdef");
        const QByteArray b("fedcba9876543210");

        QVERIFY(!rpcTokenMatchesAny({}, a));
        QVERIFY(!rpcTokenMatchesAny({QByteArray(), QByteArray()}, a));
        QVERIFY(!rpcTokenMatchesAny({QByteArray(), QByteArray()}, QByteArray()));
        QVERIFY(rpcTokenMatchesAny({a, b}, a));
        QVERIFY(rpcTokenMatchesAny({a, b}, b));
        QVERIFY(rpcTokenMatchesAny({QByteArray(), b}, b));
        QVERIFY(!rpcTokenMatchesAny({a, b}, QByteArray("otro-token-12345678")));
        QVERIFY(!rpcTokenMatchesAny({a, b}, QByteArray()));
    }

    void versionCheckTwoTokens_data()
    {
        using C = OstProto::VersionCompatibility;
        const QByteArray ini("0123456789abcdef");
        const QByteArray env("fedcba9876543210");

        QTest::addColumn<QList<QByteArray>>("tokens");
        QTest::addColumn<QByteArray>("sentToken");
        QTest::addColumn<VersionCheck>("outcome");
        QTest::addColumn<C::Compatibility>("result");
        QTest::addColumn<bool>("authFailed");

        const QList<QByteArray> both{ini, env};
        QTest::newRow("ini token") << both << ini << VersionCheck::Accepted
                                   << C::kCompatible << false;
        QTest::newRow("env token") << both << env << VersionCheck::Accepted
                                   << C::kCompatible << false;
        QTest::newRow("wrong token")
            << both << QByteArray("otro-token-12345678") << VersionCheck::Refused
            << C::kIncompatible << true;
        QTest::newRow("no token") << both << QByteArray() << VersionCheck::Refused
                                  << C::kIncompatible << true;
        QTest::newRow("only env configured, env sent")
            << QList<QByteArray>{QByteArray(), env} << env
            << VersionCheck::Accepted << C::kCompatible << false;
        QTest::newRow("empty list") << QList<QByteArray>() << QByteArray()
                                    << VersionCheck::Accepted << C::kCompatible
                                    << false;
        QTest::newRow("two empty tokens")
            << QList<QByteArray>{QByteArray(), QByteArray()} << QByteArray()
            << VersionCheck::Accepted << C::kCompatible << false;
    }

    void versionCheckTwoTokens()
    {
        using C = OstProto::VersionCompatibility;
        QFETCH(QList<QByteArray>, tokens);
        QFETCH(QByteArray, sentToken);
        QFETCH(VersionCheck, outcome);
        QFETCH(C::Compatibility, result);
        QFETCH(bool, authFailed);

        OstProto::VersionInfo request;
        request.set_version("1.3.0");
        if (!sentToken.isEmpty())
            request.set_auth_token(sentToken.toStdString());

        C reply;
        QCOMPARE(checkClientVersion(tokens, "1.3.0", request, &reply), outcome);
        QCOMPARE(reply.result(), result);
        QCOMPARE(reply.auth_failed(), authFailed);
    }

    // rpc_features (RPC v2): drone answers the bits the client offered that it
    // supports, only to a client that sends the field and is accepted
    void rpcFeatures_data()
    {
        QTest::addColumn<QByteArray>("droneToken");
        QTest::addColumn<QByteArray>("sentToken");
        QTest::addColumn<QString>("clientVersion");
        QTest::addColumn<bool>("offers");
        QTest::addColumn<quint32>("offered");
        QTest::addColumn<VersionCheck>("outcome");
        QTest::addColumn<bool>("answers");
        QTest::addColumn<quint32>("answered");

        const QByteArray T("0123456789abcdef");
        const QByteArray other("fedcba9876543210");

        QTest::newRow("all the bits: the supported ones")
            << QByteArray() << QByteArray() << "1.3.0" << true
            << quint32(0xFFFF) << VersionCheck::Accepted << true << quint32(7);
        QTest::newRow("bit 0")
            << QByteArray() << QByteArray() << "1.3.0" << true << quint32(1)
            << VersionCheck::Accepted << true << quint32(1);
        QTest::newRow("bit 1: capabilities")
            << QByteArray() << QByteArray() << "1.3.0" << true << quint32(2)
            << VersionCheck::Accepted << true << quint32(2);
        QTest::newRow("bits 0 and 1")
            << QByteArray() << QByteArray() << "1.3.0" << true << quint32(3)
            << VersionCheck::Accepted << true << quint32(3);
        QTest::newRow("bit 2: leases")
            << QByteArray() << QByteArray() << "1.3.0" << true << quint32(4)
            << VersionCheck::Accepted << true << quint32(4);
        QTest::newRow("only reserved bits")
            << QByteArray() << QByteArray() << "1.3.0" << true << quint32(0xF8)
            << VersionCheck::Accepted << true << quint32(0);
        QTest::newRow("offers 0")
            << QByteArray() << QByteArray() << "1.3.0" << true << quint32(0)
            << VersionCheck::Accepted << true << quint32(0);
        QTest::newRow("no field in the request, no field in the reply")
            << QByteArray() << QByteArray() << "1.3.0" << false << quint32(0)
            << VersionCheck::Accepted << false << quint32(0);
        QTest::newRow("right token")
            << T << T << "1.3.0" << true << quint32(1)
            << VersionCheck::Accepted << true << quint32(1);
        QTest::newRow("refused: wrong token")
            << T << other << "1.3.0" << true << quint32(1)
            << VersionCheck::Refused << false << quint32(0);
        QTest::newRow("refused: old version")
            << QByteArray() << QByteArray() << "0.9" << true << quint32(1)
            << VersionCheck::Refused << false << quint32(0);
        QTest::newRow("invalid version")
            << QByteArray() << QByteArray() << "1" << true << quint32(1)
            << VersionCheck::Invalid << false << quint32(0);
    }

    void rpcFeatures()
    {
        QFETCH(QByteArray, droneToken);
        QFETCH(QByteArray, sentToken);
        QFETCH(QString, clientVersion);
        QFETCH(bool, offers);
        QFETCH(quint32, offered);
        QFETCH(VersionCheck, outcome);
        QFETCH(bool, answers);
        QFETCH(quint32, answered);

        OstProto::VersionInfo request;
        request.set_version(clientVersion.toStdString());
        if (!sentToken.isEmpty())
            request.set_auth_token(sentToken.toStdString());
        if (offers)
            request.set_rpc_features(offered);

        OstProto::VersionCompatibility reply;
        QCOMPARE(checkClientVersion(droneToken, "1.3.0", request, &reply),
                 outcome);
        QCOMPARE(reply.has_rpc_features(), answers);
        QCOMPARE(reply.rpc_features(), answered);
    }

    void pauseDoubles()
    {
        AuthPause pause;
        const QHostAddress peer("192.0.2.1");
        QCOMPARE(pause.remainingSec(peer, 0), 0);

        qint64 now = 0;
        for (int sec : {1, 2, 4, 8, 16, 32, 60, 60}) {
            pause.failed(peer, now);
            QCOMPARE(pause.remainingSec(peer, now), sec);
            QCOMPARE(pause.remainingSec(peer, now + 500), sec); // rounded up
            now += sec * 1000;
            QCOMPARE(pause.remainingSec(peer, now - 1), 1);
            QCOMPARE(pause.remainingSec(peer, now), 0);
        }
    }

    void pauseIsPerPeer_data()
    {
        QTest::addColumn<QString>("first");
        QTest::addColumn<QString>("second");
        QTest::addColumn<bool>("same");

        QTest::newRow("same IPv4") << "192.0.2.1" << "192.0.2.1" << true;
        QTest::newRow("other IPv4") << "192.0.2.1" << "192.0.2.2" << false;
        QTest::newRow("mapped in IPv6")
            << "192.0.2.1" << "::ffff:192.0.2.1" << true;
        QTest::newRow("other one mapped")
            << "::ffff:192.0.2.1" << "::ffff:192.0.2.2" << false;
        QTest::newRow("same /64")
            << "2001:db8:1:2::1" << "2001:db8:1:2:ffff::2" << true;
        QTest::newRow("other /64")
            << "2001:db8:1:2::1" << "2001:db8:1:3::1" << false;
        QTest::newRow("no scope") << "fe80::1%2" << "fe80::2%3" << true;
        QTest::newRow("no address") << "" << "" << true;
        QTest::newRow("IPv4 and no address") << "192.0.2.1" << "" << false;
    }

    void pauseIsPerPeer()
    {
        QFETCH(QString, first);
        QFETCH(QString, second);
        QFETCH(bool, same);
        const QHostAddress a(first), b(second);

        QCOMPARE(peerKey(a) == peerKey(b), same);
        QCOMPARE(peerKey(a).isNull(), first.isEmpty());

        AuthPause pause;
        pause.failed(a, 0);
        QCOMPARE(pause.remainingSec(b, 0), same ? 1 : 0);
    }

    // Through the version check: during the pause nothing is compared
    void refusalDoesNotExtendIt()
    {
        const QList<QByteArray> tokens{"0123456789abcdef"};
        const QHostAddress peer("192.0.2.1");
        AuthPause pause;
        const auto check = [&](const char *token, qint64 now) {
            OstProto::VersionInfo request;
            request.set_version("1.3.0");
            request.set_auth_token(token);
            OstProto::VersionCompatibility reply;
            checkClientVersion(tokens, "1.3.0", request, &reply, pause, peer,
                               now);
            return reply;
        };

        QVERIFY(!check("fedcba9876543210", 0).has_retry_after_sec());
        QCOMPARE(check("fedcba9876543210", 500).retry_after_sec(), 1u);
        const auto refused = check("0123456789abcdef", 999);
        QVERIFY(refused.auth_failed());
        QCOMPARE(refused.retry_after_sec(), 1u);
        QCOMPARE(refused.result(),
                 OstProto::VersionCompatibility::kIncompatible);
        QCOMPARE(check("0123456789abcdef", 1000).result(),
                 OstProto::VersionCompatibility::kCompatible);
    }

    void rightTokenForgetsIt()
    {
        AuthPause pause;
        const QHostAddress peer("192.0.2.1");
        pause.failed(peer, 0);
        pause.failed(peer, 1000);
        QCOMPARE(pause.remainingSec(peer, 1000), 2);

        pause.succeeded(peer);
        QCOMPARE(pause.remainingSec(peer, 1000), 0);
        pause.failed(peer, 1000);
        QCOMPARE(pause.remainingSec(peer, 1000), 1);
    }

    void tenQuietMinutesForgetIt()
    {
        constexpr qint64 kTenMinutes = 10 * 60 * 1000;
        AuthPause pause;
        const QHostAddress kept("192.0.2.1"), forgotten("192.0.2.2");
        pause.failed(kept, 0);
        pause.failed(forgotten, 0);

        pause.failed(kept, kTenMinutes - 1);
        QCOMPARE(pause.remainingSec(kept, kTenMinutes - 1), 2);
        pause.failed(forgotten, kTenMinutes);
        QCOMPARE(pause.remainingSec(forgotten, kTenMinutes), 1);
    }

    // 1024 addresses at most: the one whose pause ends first goes, and those
    // forgotten before it
    void tableIsBounded()
    {
        const auto peer = [](int i) { return QHostAddress(0x0a000000u + i); };
        const int first = 0, extra = 2000;

        AuthPause pause;
        pause.failed(peer(first), 0);       // ends at 1 s, the rest at 2 s
        for (int i = 1; i < 1024; i++) {
            pause.failed(peer(i), 0);
            pause.failed(peer(i), 0);
        }
        QCOMPARE(pause.remainingSec(peer(first), 0), 1);
        pause.failed(peer(extra), 0);
        QCOMPARE(pause.remainingSec(peer(extra), 0), 1);
        QCOMPARE(pause.remainingSec(peer(first), 0), 0);
        for (int i = 1; i < 1024; i++)
            QCOMPARE(pause.remainingSec(peer(i), 0), 2);

        // Its pause ends after that of 'recent', but it is forgotten
        constexpr qint64 kTenMinutes = 10 * 60 * 1000;
        AuthPause other;
        for (int i = 0; i < 7; i++)
            other.failed(peer(first), 0);   // ends at 60 s
        other.failed(peer(1), 1);           // ends at 1.001 s
        for (int i = 2; i < 1024; i++)
            other.failed(peer(i), kTenMinutes);
        other.failed(peer(extra), kTenMinutes);
        other.failed(peer(1), kTenMinutes);
        QCOMPARE(other.remainingSec(peer(1), kTenMinutes), 2);
    }

    void sessionHasNoTokenField()
    {
        QVERIFY(OstProto::PortGroupContent::descriptor()->FindFieldByName(
                    "auth_token") == nullptr);
    }
};

QTEST_GUILESS_MAIN(TestRpcToken)
#include "tst_rpctoken.moc"
