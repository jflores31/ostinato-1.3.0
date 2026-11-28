// MacEdit (common/macedit.h) accepts any common MAC address format. Short
// groups must be padded on the left ("1" is 00:00:00:00:00:01, not
// 10:00:00:00:00:00) and more than 12 hex digits must not be accepted.
#include "macedit.h"
#include "macstring.h"

#include <QApplication>
#include <QFocusEvent>
#include <QRegularExpression>
#include <QtTest>

Q_DECLARE_METATYPE(QValidator::State)

class TestMacEdit : public QObject
{
    Q_OBJECT

private slots:
    void value_data();
    void value();
    void validator_data();
    void validator();
    void setValueFormats();
    void normalizesOnFocusOut();
    void macToString_data();
    void macToString();
};

void TestMacEdit::value_data()
{
    QTest::addColumn<QString>("text");
    QTest::addColumn<quint64>("mac");

    QTest::newRow("single digit") << "1" << Q_UINT64_C(0x000000000001);
    QTest::newRow("short groups") << "0:1:2:3:4:5" << Q_UINT64_C(0x000102030405);
    QTest::newRow("two groups") << "1:2" << Q_UINT64_C(0x000000000102);
    QTest::newRow("dashes") << "aa-bb-cc-dd-ee-ff" << Q_UINT64_C(0xAABBCCDDEEFF);
    QTest::newRow("cisco") << "AABB.CCDD.EEFF" << Q_UINT64_C(0xAABBCCDDEEFF);
    QTest::newRow("cisco short groups") << "1.2.3" << Q_UINT64_C(0x000100020003);
    // 3 groups are the Cisco format only with dots; otherwise bytes
    QTest::newRow("three colon groups") << "aa:bb:cc" << Q_UINT64_C(0x000000AABBCC);
    QTest::newRow("three dash groups") << "aa-bb-cc" << Q_UINT64_C(0x000000AABBCC);
    QTest::newRow("three space groups") << "aa bb cc" << Q_UINT64_C(0x000000AABBCC);
    QTest::newRow("three long colon groups") << "aabb:ccdd:eeff"
                                             << Q_UINT64_C(0xAABBCCDDEEFF);
    QTest::newRow("no separators") << "aabbccddeeff" << Q_UINT64_C(0xAABBCCDDEEFF);
    QTest::newRow("spaces") << "aa bb cc dd ee ff" << Q_UINT64_C(0xAABBCCDDEEFF);
    QTest::newRow("colons") << "AA:BB:CC:DD:EE:FF" << Q_UINT64_C(0xAABBCCDDEEFF);
    QTest::newRow("empty") << "" << Q_UINT64_C(0);
}

void TestMacEdit::value()
{
    QFETCH(QString, text);
    QFETCH(quint64, mac);

    MacEdit edit;
    edit.setText(text);
    const MacEdit &constEdit = edit;
    QCOMPARE(constEdit.value(), mac);
}

void TestMacEdit::validator_data()
{
    QTest::addColumn<QString>("text");
    QTest::addColumn<QValidator::State>("state");

    QTest::newRow("colons") << "aa:bb:cc:dd:ee:ff" << QValidator::Acceptable;
    QTest::newRow("cisco") << "AABB.CCDD.EEFF" << QValidator::Acceptable;
    QTest::newRow("no separators") << "aabbccddeeff" << QValidator::Acceptable;
    QTest::newRow("partial") << "aa:bb" << QValidator::Acceptable;
    QTest::newRow("empty") << "" << QValidator::Acceptable;
    QTest::newRow("13 hex digits") << "aabbccddeeff0" << QValidator::Invalid;
    QTest::newRow("7 groups") << "aa:bb:cc:dd:ee:ff:00" << QValidator::Invalid;
    QTest::newRow("cisco being typed") << "AABB.CCDD.E" << QValidator::Acceptable;
    // Fewer than 13 digits typed, but more than 12 once groups are padded:
    // value() would have to drop digits, so they cannot be typed
    QTest::newRow("7 short groups") << "1:2:3:4:5:6:7" << QValidator::Invalid;
    QTest::newRow("misplaced cisco dot") << "AABBC.CDD.EEFF" << QValidator::Invalid;
    QTest::newRow("short last group") << "aabbccddeef:f" << QValidator::Invalid;
    QTest::newRow("not hex") << "aa:zz" << QValidator::Invalid;
    QTest::newRow("comma") << "aa,bb" << QValidator::Invalid;
}

void TestMacEdit::validator()
{
    QFETCH(QString, text);
    QFETCH(QValidator::State, state);

    MacEdit edit;
    QVERIFY(edit.validator());
    int pos = 0;
    QCOMPARE(edit.validator()->validate(text, pos), state);
}

void TestMacEdit::setValueFormats()
{
    MacEdit edit;
    edit.setValue(Q_UINT64_C(0x0001020304AB));
    QCOMPARE(edit.text(), QString("00:01:02:03:04:AB"));
    edit.setValue(0);
    QCOMPARE(edit.text(), QString("00:00:00:00:00:00"));
}

void TestMacEdit::normalizesOnFocusOut()
{
    MacEdit edit;
    edit.setText("1");
    QFocusEvent focusOut(QEvent::FocusOut);
    QApplication::sendEvent(&edit, &focusOut);
    QCOMPARE(edit.text(), QString("00:00:00:00:00:01"));
}

// macToString() (common/macstring.h) replaces a QRegularExpression replace
// that compiled its pattern on every call; the text must not change
void TestMacEdit::macToString_data()
{
    QTest::addColumn<quint64>("mac");
    QTest::addColumn<QString>("text");

    QTest::newRow("zero") << Q_UINT64_C(0) << "00:00:00:00:00:00";
    QTest::newRow("leading zeros") << Q_UINT64_C(0x0001020304ab)
                                   << "00:01:02:03:04:AB";
    QTest::newRow("all ones") << Q_UINT64_C(0xffffffffffff)
                              << "FF:FF:FF:FF:FF:FF";
    QTest::newRow("13 digits") << Q_UINT64_C(0x1234567890abc)
                               << "12:34:56:78:90:AB:C";
}

void TestMacEdit::macToString()
{
    QFETCH(quint64, mac);
    QFETCH(QString, text);

    QCOMPARE(::macToString(mac), text);
    const QString previous = QString("%1").arg(mac, 6*2, 16, QChar('0'))
            .replace(QRegularExpression("([0-9a-fA-F]{2}\\B)"), "\\1:")
            .toUpper();
    QCOMPARE(::macToString(mac), previous);
}

int main(int argc, char *argv[])
{
    // Widgets are created without showing them; no display needed
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    TestMacEdit test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_macedit.moc"
