// Unit tests for the drone command line parser (server/params.cpp).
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

class TestDroneParams : public QObject
{
    Q_OBJECT

private slots:
    void defaults();
    void logsAndPort();
    void attachedPortValue();
    void positionalArguments();
};

void TestDroneParams::defaults()
{
    Params params;
    QCOMPARE(parse(params, {"drone"}), 0);
    QCOMPARE(params.optLogsDisabled(), true);
    QCOMPARE(params.servicePortNumber(), 7878);
    QCOMPARE(params.argumentCount(), 0);
}

void TestDroneParams::logsAndPort()
{
    Params params;
    QCOMPARE(parse(params, {"drone", "-d", "-p", "7879"}), 2);
    QCOMPARE(params.optLogsDisabled(), false);
    QCOMPARE(params.servicePortNumber(), 7879);
}

void TestDroneParams::attachedPortValue()
{
    // getopt() accepted the value glued to the option
    Params params;
    QCOMPARE(parse(params, {"drone", "-p7881"}), 1);
    QCOMPARE(params.servicePortNumber(), 7881);
}

void TestDroneParams::positionalArguments()
{
    Params params;
    QCOMPARE(parse(params, {"drone", "-d", "extra"}), 2);
    QCOMPARE(params.argumentCount(), 1);
    QCOMPARE(params.argument(0), QString("extra"));
    QCOMPARE(params.argument(1), QString());
}

QTEST_APPLESS_MAIN(TestDroneParams)
#include "tst_droneparams.moc"
