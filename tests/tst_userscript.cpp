// Unit tests for the user script protocol (common/userscript.cpp).
// Scripts written for the old QtScript engine must keep working unchanged.
#include "protocolmanager.h"
#include "streambase.h"
#include "userscript.h"

#include <QRegularExpression>
#include <QThread>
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

    // Found by qt-cpp-review (QJSEngine port)
    void nonErrorThrowInFunctionIsDetected();
    void nonErrorThrowAtTopLevelReportsLine();
    void unthrownErrorValueIsNotAnException();
    void sendTimeFailureFallsBackWithWarning();
    void hostileArrayLengthIsCapped();
    void usableFromAnotherThread();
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

void TestUserScript::nonErrorThrowInFunctionIsDetected()
{
    // QtScript flagged any throw; QJSValue::call() only flags Error objects
    StreamBase stream;
    UserScriptProtocol proto(&stream);
    setProgram(proto,
        "protocol.protocolFrameValue = function(index) { return [1]; }\n"
        "protocol.protocolFrameSize = function(index) { throw 42; }\n");

    QVERIFY(!proto.isScriptValid());
    QVERIFY2(proto.userScriptErrorText().contains("42"),
             qPrintable(proto.userScriptErrorText()));
    QCOMPARE(proto.userScriptErrorLineNumber(), 2);
}

void TestUserScript::nonErrorThrowAtTopLevelReportsLine()
{
    StreamBase stream;
    UserScriptProtocol proto(&stream);
    setProgram(proto, "var a = 1;\nthrow 'texto';\n");

    QVERIFY(!proto.isScriptValid());
    QVERIFY(proto.userScriptErrorText().contains("texto"));
    QCOMPARE(proto.userScriptErrorLineNumber(), 2);
}

void TestUserScript::unthrownErrorValueIsNotAnException()
{
    // The completion value of the program is an Error, but nothing threw
    StreamBase stream;
    UserScriptProtocol proto(&stream);
    setProgram(proto, QString(kValidScript)
               + "protocol.lastError = new Error('not thrown');\n");

    QVERIFY2(proto.isScriptValid(), qPrintable(proto.userScriptErrorText()));
}

void TestUserScript::sendTimeFailureFallsBackWithWarning()
{
    // Valid when checked, but fails for one stream index while sending
    StreamBase stream;
    UserScriptProtocol proto(&stream);
    setProgram(proto,
        "protocol.protocolFrameSize = function(index) { return 4; }\n"
        "protocol.protocolFrameValue = function(index) {\n"
        "    if (index == 5) throw new Error('bad index');\n"
        "    return [1, 2, 3, 4];\n"
        "}\n");
    QVERIFY(proto.isScriptValid());

    QTest::ignoreMessage(QtWarningMsg, QRegularExpression("bad index"));
    QCOMPARE(proto.fieldData(UserScriptProtocol::userScript_program,
                AbstractProtocol::FieldFrameValue, 5).toByteArray(),
             QByteArray());
    QCOMPARE(proto.fieldData(UserScriptProtocol::userScript_program,
                AbstractProtocol::FieldFrameValue, 0).toByteArray(),
             QByteArray("\x01\x02\x03\x04", 4));
}

void TestUserScript::hostileArrayLengthIsCapped()
{
    StreamBase stream;
    UserScriptProtocol proto(&stream);
    setProgram(proto,
        "protocol.protocolFrameSize = function(index) { return 4; }\n"
        "protocol.protocolFrameValue = function(index) {\n"
        "    var a = [1, 2, 3, 4];\n"
        "    if (index == 1) a.length = 1000000;\n"
        "    return a;\n"
        "}\n");
    QVERIFY(proto.isScriptValid());

    QTest::ignoreMessage(QtWarningMsg, QRegularExpression("truncated"));
    QCOMPARE(proto.fieldData(UserScriptProtocol::userScript_program,
                AbstractProtocol::FieldFrameValue, 1).toByteArray().size(),
             qsizetype(65535));
}

void TestUserScript::usableFromAnotherThread()
{
    // Drone serves each RPC client in its own thread: a stream created by
    // one client may be built by another while the first thread is alive
    QThread worker;
    worker.start();
    QObject *context = new QObject;
    context->moveToThread(&worker);

    StreamBase *stream = nullptr;
    UserScriptProtocol *proto = nullptr;
    QMetaObject::invokeMethod(context, [&] {
        stream = new StreamBase;
        proto = new UserScriptProtocol(stream);
        setProgram(*proto, kValidScript);
    }, Qt::BlockingQueuedConnection);
    QVERIFY(proto && proto->isScriptValid());

    // Fresh arrays on every call keep the JS garbage collector busy
    for (int i = 0; i < 2000; i++)
        QCOMPARE(proto->protocolFrameValue(i),
                 QByteArray("\xde\xad\xbe\xef", 4));

    QMetaObject::invokeMethod(context, [&] {
        delete proto;
        delete stream;
        context->deleteLater();
    }, Qt::BlockingQueuedConnection);
    worker.quit();
    QVERIFY(worker.wait(10000));
}

QTEST_GUILESS_MAIN(TestUserScript)
#include "tst_userscript.moc"
