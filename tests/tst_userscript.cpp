// Unit tests for the user script protocol (common/userscript.cpp).
// Scripts written for the old QtScript engine must keep working unchanged.
#include "protocolmanager.h"
#include "streambase.h"
#include "userscript.h"

#include <QtTest>

extern ProtocolManager *OstProtocolManager;

namespace {

const char *kValidScript =
    "protocol.name = 'deadbeef';\n"
    "protocol.protocolFrameSize = function(index) { return 4; }\n"
    "protocol.protocolFrameValue = function(index) {\n"
    "    return [0xde, 0xad, 0xbe, 0xef];\n"
    "}\n";

void setProgram(UserScriptProtocol &proto, const QString &program)
{
    proto.setFieldData(UserScriptProtocol::userScript_program, program);
}

} // namespace

class TestUserScript : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void validScript();
    void syntaxErrorReportsLine();
    void missingFrameValue();
    void runtimeException();
    void enumsFromMetaObject();
};

void TestUserScript::initTestCase()
{
    OstProtocolManager = new ProtocolManager();
}

void TestUserScript::validScript()
{
    StreamBase stream;
    UserScriptProtocol proto(&stream);
    setProgram(proto, kValidScript);

    QVERIFY2(proto.isScriptValid(), qPrintable(proto.userScriptErrorText()));
    QCOMPARE(proto.protocolFrameSize(0), 4);
    QCOMPARE(proto.protocolFrameValue(0), QByteArray("\xde\xad\xbe\xef", 4));
    QVERIFY(proto.name().startsWith("deadbeef:"));
}

void TestUserScript::syntaxErrorReportsLine()
{
    StreamBase stream;
    UserScriptProtocol proto(&stream);
    setProgram(proto, "var a = 1;\nvar = ;\n");

    QVERIFY(!proto.isScriptValid());
    QCOMPARE(proto.userScriptErrorLineNumber(), 2);
    QVERIFY(!proto.userScriptErrorText().isEmpty());
}

void TestUserScript::missingFrameValue()
{
    StreamBase stream;
    UserScriptProtocol proto(&stream);
    setProgram(proto, "protocol.protocolFrameSize = function(index) { return 4; }\n");

    QVERIFY(!proto.isScriptValid());
    QCOMPARE(proto.userScriptErrorText(), QString("protocolFrameValue not set"));
    QCOMPARE(proto.protocolFrameSize(0), 0);
}

void TestUserScript::runtimeException()
{
    StreamBase stream;
    UserScriptProtocol proto(&stream);
    setProgram(proto,
        "protocol.protocolFrameSize = function(index) { return 4; }\n"
        "protocol.protocolFrameValue = function(index) {\n"
        "    throw new Error('boom');\n"
        "}\n");

    QVERIFY(!proto.isScriptValid());
    QVERIFY2(proto.userScriptErrorText().contains("boom"),
             qPrintable(proto.userScriptErrorText()));
    QCOMPARE(proto.userScriptErrorLineNumber(), 3);
}

void TestUserScript::enumsFromMetaObject()
{
    StreamBase stream;
    UserScriptProtocol proto(&stream);
    setProgram(proto, QString(kValidScript) +
        "protocol.protocolId = function(type) {\n"
        "    return (type == Protocol.ProtocolIdIp) ? 0x1234 : 0;\n"
        "}\n");

    QVERIFY2(proto.isScriptValid(), qPrintable(proto.userScriptErrorText()));
    QCOMPARE(proto.protocolId(AbstractProtocol::ProtocolIdIp), quint32(0x1234));
    QCOMPARE(proto.protocolId(AbstractProtocol::ProtocolIdEth), quint32(0));
}

QTEST_GUILESS_MAIN(TestUserScript)
#include "tst_userscript.moc"
