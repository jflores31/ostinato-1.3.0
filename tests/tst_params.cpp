// Unit tests for the client command line parser (client/params.cpp).
#include "params.h"

#include <QtTest>

#include <vector>

namespace {

int parse(Params &params, QList<QByteArray> args)
{
    std::vector<char*> argv;
    for (QByteArray &arg : args)
        argv.push_back(arg.data());
    return params.parseCommandLine(int(argv.size()), argv.data());
}

} // namespace

class TestParams : public QObject
{
    Q_OBJECT

private slots:
    void clientDefaults();
    void clientFlags();
    void clientCompactedFlags();
    void clientArgumentsKeepUnicode();
};

void TestParams::clientDefaults()
{
    Params params;
    QCOMPARE(parse(params, {"ostinato"}), 0);
    QCOMPARE(params.optLocalDrone(), true);
    QCOMPARE(params.optLogsDisabled(), true);
    QCOMPARE(params.argumentCount(), 0);
    QCOMPARE(params.argument(0), QString());
}

void TestParams::clientFlags()
{
    Params params;
    // 2 options + 1 positional argument, same count getopt() produced
    QCOMPARE(parse(params, {"ostinato", "-c", "-d", "a.ossn"}), 3);
    QCOMPARE(params.optLocalDrone(), false);
    QCOMPARE(params.optLogsDisabled(), false);
    QCOMPARE(params.argumentCount(), 1);
    QCOMPARE(params.argument(0), QString("a.ossn"));
}

void TestParams::clientCompactedFlags()
{
    Params params;
    QCOMPARE(parse(params, {"ostinato", "-cd"}), 2);
    QCOMPARE(params.optLocalDrone(), false);
    QCOMPARE(params.optLogsDisabled(), false);
    QCOMPARE(params.argumentCount(), 0);
}

// main() passes QCoreApplication::arguments(), which on Windows comes from
// the UTF-16 command line; argv is in the ANSI code page, where a session
// path with other characters arrives as '?'
void TestParams::clientArgumentsKeepUnicode()
{
    Params params;
    const QString session = QStringLiteral("C:/tmp/\u6d4b\u8bd5-\u00f1.ossn");
    QCOMPARE(params.parseCommandLine(QStringList{"ostinato", "-c", session}), 2);
    QCOMPARE(params.optLocalDrone(), false);
    QCOMPARE(params.argumentCount(), 1);
    QCOMPARE(params.argument(0), session);
}

QTEST_APPLESS_MAIN(TestParams)
#include "tst_params.moc"
