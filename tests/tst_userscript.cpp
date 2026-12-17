// Unit tests for the user script protocol (common/userscript.cpp).
// Scripts written for the old QtScript engine must keep working unchanged.
#include "eth2.pb.h"
#include "ip4.pb.h"
#include "mac.pb.h"
#include "payload.pb.h"
#include "protocollistiterator.h"
#include "protocolmanager.h"
#include "streambase.h"
#include "udp.pb.h"
#include "userscript.h"
#include "userscript.pb.h"

#include <QElapsedTimer>
#include <QLoggingCategory>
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

// Names the surface tests list, in the order of the brief
const QStringList kProtocolNames = {
    "name", "protocolFrameSizeVariable", "protocolFrameVariableCount",
    "reset", "isProtocolFrameSizeVariable", "setProtocolFrameSizeVariable",
    "setProtocolFrameVariableCount", "payloadProtocolId",
    "protocolFrameOffset", "protocolFramePayloadSize",
    "isProtocolFramePayloadValueVariable",
    "isProtocolFramePayloadSizeVariable", "protocolFramePayloadVariableCount",
    "protocolFrameHeaderCksum", "protocolFramePayloadCksum", "setName"};
const QStringList kConstantNames = {
    "ProtocolIdLlc", "ProtocolIdEth", "ProtocolIdIp", "ProtocolIdTcpUdp",
    "CksumIp", "CksumIpPseudo", "CksumTcpUdp", "IncludeCksumField"};

// kValidScript, then protocol.name = "<n>=<typeof object[n]>,..."
QString surfaceProgram(const QString &object, const QStringList &names)
{
    return QString(kValidScript) + "protocol.name = ['"
        + names.join("','") + "'].map(function (n) { return n + '=' + typeof "
        + object + "[n]; }).join(',');\n";
}

// The UserScriptProtocol of the stream (owned by the stream)
UserScriptProtocol *userScriptOf(const StreamBase &stream)
{
    ProtocolListIterator *iter = stream.createProtocolListIterator();
    UserScriptProtocol *found = nullptr;

    while (iter->hasNext()) {
        AbstractProtocol *p = iter->next();
        if (p->protocolNumber() == OstProto::Protocol::kUserScriptFieldNumber)
            found = static_cast<UserScriptProtocol*>(p);
    }
    delete iter;
    return found;
}

// Mac/Eth2/IPv4/UDP/UserScript/Payload stream. UDP length and checksum are
// overridden: otherwise UDP asks the script for its value, and the script asks
// UDP for its checksum.
void makeScriptStream(StreamBase &stream, const QString &program)
{
    OstProto::Stream proto;
    stream.protoDataCopyInto(proto);
    proto.clear_protocol();

    const int ids[] = {OstProto::Protocol::kMacFieldNumber,
                       OstProto::Protocol::kEth2FieldNumber,
                       OstProto::Protocol::kIp4FieldNumber,
                       OstProto::Protocol::kUdpFieldNumber,
                       OstProto::Protocol::kUserScriptFieldNumber,
                       OstProto::Protocol::kPayloadFieldNumber};
    for (int id : ids) {
        OstProto::Protocol *p = proto.add_protocol();
        p->mutable_protocol_id()->set_id(id);
        if (id == OstProto::Protocol::kUdpFieldNumber) {
            OstProto::Udp *udp = p->MutableExtension(OstProto::udp);
            udp->set_is_override_totlen(true);
            udp->set_is_override_cksum(true);
        } else if (id == OstProto::Protocol::kUserScriptFieldNumber) {
            p->MutableExtension(OstProto::userScript)->set_program(
                program.toStdString());
        } else if (id == OstProto::Protocol::kPayloadFieldNumber) {
            p->MutableExtension(OstProto::payload)->set_pattern_mode(
                OstProto::Payload::e_dp_fixed_word);
        }
    }
    stream.protoDataCopyFrom(proto);
    stream.setFrameLen(128);    // room left for the payload after the 32 bytes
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

    // Contract of the scripts, fixed before the engine changes (OST-201)
    void scriptSurface_data();
    void scriptSurface();
    void protocolConstantsMatchCpp();
    void parentQueriesMatchCpp();
    void propertiesReachCpp();
    void byteConversion_data();
    void byteConversion();
    void unicodeName();
    void es5AndLaterSyntax_data();
    void es5AndLaterSyntax();
    void checksumAndIdOverrides();
    void frameValueTiming();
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

void TestUserScript::scriptSurface_data()
{
    QTest::addColumn<QString>("program");
    QTest::addColumn<QString>("expected");

    QStringList protocolTypes = {"string", "boolean", "number"};
    protocolTypes += QStringList(13, "function");
    QStringList protocolEntries;
    for (int i = 0; i < kProtocolNames.size(); i++)
        protocolEntries << kProtocolNames.at(i) + "=" + protocolTypes.at(i);

    QStringList constantEntries;
    for (const QString &n : kConstantNames)
        constantEntries << n + "=number";

    QTest::newRow("protocol") << surfaceProgram("protocol", kProtocolNames)
                              << protocolEntries.join(",");
    QTest::newRow("Protocol") << surfaceProgram("Protocol", kConstantNames)
                              << constantEntries.join(",");
}

void TestUserScript::scriptSurface()
{
    QFETCH(QString, program);
    QFETCH(QString, expected);

    StreamBase stream;
    UserScriptProtocol proto(&stream);
    setProgram(proto, program);

    QVERIFY2(proto.isScriptValid(), qPrintable(proto.userScriptErrorText()));
    qInfo("scriptSurface: %s", qPrintable(proto.name()));
    QVERIFY2(proto.name().startsWith(expected + ":"), qPrintable(proto.name()));
}

void TestUserScript::protocolConstantsMatchCpp()
{
    QStringList names;
    for (const QString &n : kConstantNames)
        names << "Protocol." + n;

    const int values[] = {
        AbstractProtocol::ProtocolIdLlc, AbstractProtocol::ProtocolIdEth,
        AbstractProtocol::ProtocolIdIp, AbstractProtocol::ProtocolIdTcpUdp,
        AbstractProtocol::CksumIp, AbstractProtocol::CksumIpPseudo,
        AbstractProtocol::CksumTcpUdp, AbstractProtocol::IncludeCksumField};
    QStringList expected;
    for (int v : values)
        expected << QString::number(v);

    StreamBase stream;
    UserScriptProtocol proto(&stream);
    setProgram(proto, QString(kValidScript) + "protocol.name = ["
               + names.join(",") + "].join(',');\n");

    QVERIFY2(proto.isScriptValid(), qPrintable(proto.userScriptErrorText()));
    QVERIFY2(proto.name().startsWith(expected.join(",") + ":"),
             qPrintable(proto.name()));
}

void TestUserScript::parentQueriesMatchCpp()
{
    const QString program = R"JS(
        function be(v) {
            v = v >>> 0;
            return [v >>> 24, (v >>> 16) & 0xff, (v >>> 8) & 0xff, v & 0xff];
        }
        protocol.protocolFrameSize = function (i) { return 32; };
        protocol.protocolFrameValue = function (i) {
            return [].concat(
                be(protocol.protocolFrameOffset(i)),
                be(protocol.protocolFramePayloadSize(i)),
                be(protocol.payloadProtocolId(Protocol.ProtocolIdIp)),
                be(protocol.protocolFrameHeaderCksum(i, Protocol.CksumIp)),
                be(protocol.protocolFramePayloadCksum(i, Protocol.CksumIp)),
                be(protocol.isProtocolFramePayloadValueVariable() ? 1 : 0),
                be(protocol.isProtocolFramePayloadSizeVariable() ? 1 : 0),
                be(protocol.protocolFramePayloadVariableCount()));
        };
    )JS";

    StreamBase stream;
    makeScriptStream(stream, program);
    UserScriptProtocol *proto = userScriptOf(stream);
    QVERIFY(proto);
    QVERIFY2(proto->isScriptValid(), qPrintable(proto->userScriptErrorText()));
    QVERIFY(proto->protocolFrameOffset(0) != 0);    // linked in the stack
    QVERIFY(proto->protocolFramePayloadSize(0) != 0);

    auto be32 = [](QByteArray &bytes, quint32 v) {
        for (int shift = 24; shift >= 0; shift -= 8)
            bytes.append(char((v >> shift) & 0xff));
    };
    for (int i : {0, 3}) {
        QByteArray expected;
        be32(expected, quint32(proto->protocolFrameOffset(i)));
        be32(expected, quint32(proto->protocolFramePayloadSize(i)));
        be32(expected, proto->payloadProtocolId(AbstractProtocol::ProtocolIdIp));
        be32(expected, proto->protocolFrameHeaderCksum(i,
                    AbstractProtocol::CksumIp));
        be32(expected, proto->protocolFramePayloadCksum(i,
                    AbstractProtocol::CksumIp));
        be32(expected, proto->isProtocolFramePayloadValueVariable() ? 1 : 0);
        be32(expected, proto->isProtocolFramePayloadSizeVariable() ? 1 : 0);
        be32(expected, quint32(proto->protocolFramePayloadVariableCount()));

        QCOMPARE(expected.size(), 32);
        QCOMPARE(proto->protocolFrameValue(i), expected);
    }
}

void TestUserScript::propertiesReachCpp()
{
    const QString props = "protocol.protocolFrameSizeVariable = true;\n"
                          "protocol.protocolFrameVariableCount = 7;\n";
    {
        StreamBase stream;
        UserScriptProtocol proto(&stream);
        setProgram(proto, QString(kValidScript) + props);

        QVERIFY2(proto.isScriptValid(), qPrintable(proto.userScriptErrorText()));
        QCOMPARE(proto.isProtocolFrameSizeVariable(), true);
        QCOMPARE(proto.protocolFrameVariableCount(), 7);    // lcm(1, 7)
    }
    {
        StreamBase stream;
        UserScriptProtocol proto(&stream);
        setProgram(proto, QString(kValidScript) + props + "protocol.reset();\n");

        QVERIFY2(proto.isScriptValid(), qPrintable(proto.userScriptErrorText()));
        QCOMPARE(proto.isProtocolFrameSizeVariable(), false);
        QCOMPARE(proto.protocolFrameVariableCount(), 1);
    }
}

void TestUserScript::byteConversion_data()
{
    QTest::addColumn<QString>("expr");
    QTest::addColumn<int>("byte");

    QTest::newRow("above-255") << "0x1ff" << 0xff;
    QTest::newRow("minus-one") << "-1" << 0xff;
    QTest::newRow("fraction") << "1.9" << 0x01;
    QTest::newRow("numeric-string") << "'7'" << 0x07;
    QTest::newRow("true") << "true" << 0x01;
    QTest::newRow("null") << "null" << 0x00;
    QTest::newRow("undefined") << "undefined" << 0x00;
    QTest::newRow("nan") << "NaN" << 0x00;
    QTest::newRow("above-2^32") << "4294967296 + 5" << 0x05;
}

void TestUserScript::byteConversion()
{
    QFETCH(QString, expr);
    QFETCH(int, byte);

    StreamBase stream;
    UserScriptProtocol proto(&stream);
    setProgram(proto,
        "protocol.protocolFrameSize = function (i) { return 1; }\n"
        "protocol.protocolFrameValue = function (i) { return [" + expr + "]; }\n");

    QVERIFY2(proto.isScriptValid(), qPrintable(proto.userScriptErrorText()));
    QCOMPARE(proto.protocolFrameValue(0), QByteArray(1, char(byte)));
}

void TestUserScript::unicodeName()
{
    // UTF-8 escapes: this file stays ASCII
    const QString name = QString::fromUtf8("\xc3\xb1\xe6\x97\xa5\xe6\x9c\xac");

    StreamBase stream;
    UserScriptProtocol proto(&stream);
    setProgram(proto, QString(kValidScript) + "protocol.name = '" + name + "';\n");

    QVERIFY2(proto.isScriptValid(), qPrintable(proto.userScriptErrorText()));
    QVERIFY2(proto.name().startsWith(name + ":"), qPrintable(proto.name()));
}

void TestUserScript::es5AndLaterSyntax_data()
{
    QTest::addColumn<QString>("program");

    QTest::newRow("es5") << QString(R"JS(
        var mk = function (n) { return function (x) { return x + n; }; };
        var add = mk(1);
        protocol.protocolFrameSize = function (i) { return 6; };
        protocol.protocolFrameValue = function (i) {
            return [0, 1, 2, 3].map(add).concat(
                [String.fromCharCode(65).charCodeAt(0), parseInt('10', 16)]);
        };
    )JS");
    QTest::newRow("es2015") << QString(R"JS(
        const n = 1;
        let add = (x) => x + n;
        protocol.protocolFrameSize = (i) => 6;
        protocol.protocolFrameValue =
            (i) => [...[0, 1, 2, 3].map(add), `${'A'}`.charCodeAt(0), 0x10];
    )JS");
}

void TestUserScript::es5AndLaterSyntax()
{
    QFETCH(QString, program);

    StreamBase stream;
    UserScriptProtocol proto(&stream);
    setProgram(proto, program);

    QVERIFY2(proto.isScriptValid(), qPrintable(proto.userScriptErrorText()));
    QCOMPARE(proto.protocolFrameSize(0), 6);
    QCOMPARE(proto.protocolFrameValue(0), QByteArray("\x01\x02\x03\x04\x41\x10", 6));
}

void TestUserScript::checksumAndIdOverrides()
{
    StreamBase stream;
    UserScriptProtocol proto(&stream);
    setProgram(proto, QString(kValidScript) + R"JS(
        protocol.protocolFrameCksum = function (i, type, flags) {
            return (flags & Protocol.IncludeCksumField) ? 0xbeef : 0x1230 + type;
        };
        protocol.protocolId = function (type) {
            return type == Protocol.ProtocolIdEth ? 0x88b5 : 0;
        };
    )JS");

    QVERIFY2(proto.isScriptValid(), qPrintable(proto.userScriptErrorText()));
    QCOMPARE(proto.protocolFrameCksum(0, AbstractProtocol::CksumIpPseudo,
                                      AbstractProtocol::CksumFlags()),
             quint32(0x1230 + AbstractProtocol::CksumIpPseudo));
    QCOMPARE(proto.protocolFrameCksum(0, AbstractProtocol::CksumIp,
                                      AbstractProtocol::IncludeCksumField),
             quint32(0xbeef));
    QCOMPARE(proto.protocolId(AbstractProtocol::ProtocolIdEth), quint32(0x88b5));
    QCOMPARE(proto.protocolId(AbstractProtocol::ProtocolIdIp), quint32(0));
}

void TestUserScript::frameValueTiming()
{
    // A measurement, not a check: OST_USERSCRIPT_TIMING=1 turns it on
    if (!qEnvironmentVariableIsSet("OST_USERSCRIPT_TIMING"))
        QSKIP("set OST_USERSCRIPT_TIMING to measure");

    const int calls = 100000;
    StreamBase stream;
    UserScriptProtocol proto(&stream);
    setProgram(proto, kValidScript);
    QVERIFY2(proto.isScriptValid(), qPrintable(proto.userScriptErrorText()));

    const QByteArray expected("\xde\xad\xbe\xef", 4);
    bool allEqual = true;
    // AbstractProtocol qDebug()s on every call: it would be measured, and
    // would use up the messages QTest lets through before the result line
    QLoggingCategory::setFilterRules("default.debug=false");
    QElapsedTimer timer;
    timer.start();
    for (int i = 0; i < calls; i++)
        allEqual = allEqual && (proto.protocolFrameValue(i) == expected);
    const qint64 ms = timer.elapsed();
    QLoggingCategory::setFilterRules("default.debug=true");

    QVERIFY(allEqual);
    qInfo("frameValueTiming: %lld ms for %d calls", ms, calls);
}

QTEST_GUILESS_MAIN(TestUserScript)
#include "tst_userscript.moc"
