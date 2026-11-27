// IPv4/IPv6 address validators after the QRegExp -> QRegularExpression port:
// full addresses, addresses being typed and garbage must be classified as
// before (Acceptable / Intermediate / Invalid).
#include "ipv4addressvalidator.h"
#include "ipv6addressvalidator.h"
#include "macaddressvalidator.h"

#include <QtTest>

Q_DECLARE_METATYPE(QValidator::State)

class TestValidators : public QObject
{
    Q_OBJECT

private slots:
    void ipv4_data();
    void ipv4();
    void ipv6_data();
    void ipv6();
    void ipv6Fixup_data();
    void ipv6Fixup();
    void mac_data();
    void mac();
};

void TestValidators::ipv4_data()
{
    QTest::addColumn<QString>("input");
    QTest::addColumn<QValidator::State>("state");

    QTest::newRow("full") << "192.168.1.1" << QValidator::Acceptable;
    QTest::newRow("zeros") << "0.0.0.0" << QValidator::Acceptable;
    QTest::newRow("broadcast") << "255.255.255.255" << QValidator::Acceptable;
    QTest::newRow("typing") << "192.168." << QValidator::Intermediate;
    QTest::newRow("empty") << "" << QValidator::Intermediate;
    QTest::newRow("trailing garbage") << "192.168.1.1x" << QValidator::Invalid;
    QTest::newRow("octet too big") << "256.1.1.1" << QValidator::Invalid;
    QTest::newRow("letters") << "abc" << QValidator::Invalid;
}

void TestValidators::ipv4()
{
    QFETCH(QString, input);
    QFETCH(QValidator::State, state);

    IPv4AddressValidator validator;
    int pos = 0;
    QCOMPARE(validator.validate(input, pos), state);
}

void TestValidators::ipv6_data()
{
    QTest::addColumn<QString>("input");
    QTest::addColumn<QValidator::State>("state");

    QTest::newRow("link local") << "fe80::1" << QValidator::Acceptable;
    QTest::newRow("full") << "2001:db8:0:0:0:0:0:1" << QValidator::Acceptable;
    QTest::newRow("loopback") << "::1" << QValidator::Acceptable;
    QTest::newRow("typing") << "fe80:" << QValidator::Intermediate;
    QTest::newRow("bad hex digit") << "fe80::g" << QValidator::Invalid;
    QTest::newRow("too many groups")
        << "1:2:3:4:5:6:7:8:9" << QValidator::Invalid;
}

void TestValidators::ipv6()
{
    QFETCH(QString, input);
    QFETCH(QValidator::State, state);

    IPv6AddressValidator validator;
    int pos = 0;
    QCOMPARE(validator.validate(input, pos), state);
}

// QLineEdit calls fixup() on focus out / Enter for Intermediate input; it
// used to loop forever when no prefix was a valid address (":1")
void TestValidators::ipv6Fixup_data()
{
    QTest::addColumn<QString>("input");
    QTest::addColumn<QString>("fixed");

    QTest::newRow("prefix") << "fe80:" << "fe80::";
    QTest::newRow("no valid prefix") << ":1" << "::";
    QTest::newRow("empty") << "" << "::";
}

void TestValidators::ipv6Fixup()
{
    QFETCH(QString, input);
    QFETCH(QString, fixed);

    IPv6AddressValidator validator;
    validator.fixup(input);
    QCOMPARE(input, fixed);
}

void TestValidators::mac_data()
{
    QTest::addColumn<QString>("input");
    QTest::addColumn<QValidator::State>("state");

    QTest::newRow("colons") << "aa:bb:cc:dd:ee:ff" << QValidator::Acceptable;
    QTest::newRow("dashes") << "AA-BB-CC-DD-EE-FF" << QValidator::Acceptable;
    QTest::newRow("typing") << "aa:bb:cc" << QValidator::Intermediate;
    // ',' used to be part of the hex digit class [0-9,a-f,A-F]
    QTest::newRow("commas") << ",,:,,:,,:,,:,,:,," << QValidator::Invalid;
}

void TestValidators::mac()
{
    QFETCH(QString, input);
    QFETCH(QValidator::State, state);

    MacAddressValidator validator;
    int pos = 0;
    QCOMPARE(validator.validate(input, pos), state);
}

QTEST_GUILESS_MAIN(TestValidators)
#include "tst_validators.moc"
