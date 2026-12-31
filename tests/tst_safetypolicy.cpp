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

// The limits of drone.ini (server/safetypolicy.*): settings, destinations and
// rates, without ports or pcap.
#include "safetypolicy.h"
#include "txpacket.h"

#include <QHostAddress>
#include <QRandomGenerator>
#include <QSettings>
#include <QTemporaryDir>
#include <QtEndian>
#include <QtTest>

#include <cstring>
#include <limits>
#include <memory>

namespace {

// A real ini file, read as drone reads it
std::optional<SafetyPolicy> read(const QByteArray &ini, QString *error)
{
    QTemporaryDir dir;
    QFile file(dir.filePath("drone.ini"));
    if (!file.open(QIODevice::WriteOnly))
        return std::nullopt;
    file.write(ini);
    file.close();

    const QSettings settings(file.fileName(), QSettings::IniFormat);
    return SafetyPolicy::fromSettings(settings, error);
}

QString describe(const SafetyPolicy &policy)
{
    QStringList targets;
    for (const auto &[address, prefix] : policy.targets)
        targets << QString("%1/%2").arg(address.toString(),
                                        QString::number(prefix));
    return QString("bits=%1 packets=%2 seconds=%3 targets=%4 nonip=%5")
        .arg(QString::number(policy.maxBitsPerSec, 'g', 12),
             QString::number(policy.maxPacketsPerSec, 'g', 12),
             QString::number(policy.maxTransmitSeconds), targets.join(","),
             QString::number(int(policy.allowNonIp)));
}

QByteArray be16(quint16 value)
{
    QByteArray bytes(2, 0);
    qToBigEndian(value, bytes.data());
    return bytes;
}

QByteArray eth(quint16 type, const QByteArray &payload,
               const QList<quint16> &tpids = {})
{
    QByteArray frame = QByteArray::fromHex("020000000001020000000002");
    for (quint16 tpid : tpids)
        frame += be16(tpid) + be16(1);
    return frame + be16(type) + payload;
}

QByteArray ip4(const char *dst, int ihl = 5, int version = 4)
{
    QByteArray header(qMax(ihl, 5) * 4, 0);
    header[0] = char(version << 4 | ihl);
    qToBigEndian(QHostAddress(dst).toIPv4Address(), header.data() + 16);
    return header;
}

QByteArray ip6(const char *dst, int version = 6)
{
    QByteArray header(40, 0);
    header[0] = char(version << 4);
    const Q_IPV6ADDR address = QHostAddress(dst).toIPv6Address();
    std::memcpy(header.data() + 24, address.c, 16);
    return header;
}

QByteArray arp(const char *target, quint16 protocolType = 0x0800)
{
    QByteArray packet = be16(1) + be16(protocolType)
                        + QByteArray::fromHex("06040001");
    packet += QByteArray(28 - packet.size(), 0);
    qToBigEndian(QHostAddress(target).toIPv4Address(), packet.data() + 24);
    return packet;
}

// 802.3: the length, then LLC
QByteArray llc(const QByteArray &data)
{
    return eth(quint16(data.size()), data);
}

QByteArray snap(const char *oui, quint16 type, const QByteArray &payload)
{
    return llc(QByteArray::fromHex("aaaa03") + QByteArray::fromHex(oui)
               + be16(type) + payload);
}

// UDP to 4789, VXLAN and the inner frame
QByteArray vxlan(const char *outer, const char *inner)
{
    return eth(0x0800, ip4(outer) + QByteArray::fromHex("000012b500000000")
                       + QByteArray::fromHex("0800000000000100")
                       + eth(0x0800, ip4(inner)));
}

SafetyPolicy targetPolicy(bool allowNonIp = false)
{
    SafetyPolicy policy;
    policy.targets = {QHostAddress::parseSubnet("10.0.0.0/8"),
                      QHostAddress::parseSubnet("2001:db8::/32")};
    policy.allowNonIp = allowNonIp;
    return policy;
}

// Every destination: only what drone cannot vouch for is refused
SafetyPolicy anyDestination(bool allowNonIp)
{
    SafetyPolicy policy;
    policy.targets = {QHostAddress::parseSubnet("0.0.0.0/0"),
                      QHostAddress::parseSubnet("::/0")};
    policy.allowNonIp = allowNonIp;
    return policy;
}

// 'header' padded to 'length' bytes, with the marks of a signature over its
// tail: what makes drone rewrite bytes of the frame as it sends it. The other
// bytes stay, so that the destination is still the allowed one
QByteArray marked(const QByteArray &header, int length, bool sequence)
{
    QByteArray frame = header.leftJustified(length, '\0');
    const auto put = [&frame](int fromEnd, quint8 value) {
        frame[frame.size() - fromEnd] = char(value);
    };
    put(11, sequence ? 0x24 /* Tx port */ : SignProtocol::kTypeLenEnd);
    if (sequence) {
        put(18, SignProtocol::kTypeLenEnd);
        put(13, SignProtocol::kTypeLenSequencePlaceholder);
    }
    put(7, SignProtocol::kTypeLenGuid);
    put(5, SignProtocol::kTypeLenTtagPlaceholder);
    qToBigEndian(SignProtocol::magic(), frame.data() + frame.size() - 4);
    return frame;
}

// In a buffer of the exact size, so that ASan sees a read past the end
TargetCheck check(const SafetyPolicy &policy, const QByteArray &frame,
                  QString *target)
{
    const std::unique_ptr<uchar[]> buffer(new uchar[frame.size()]);
    std::memcpy(buffer.get(), frame.constData(), size_t(frame.size()));
    return checkTarget(policy, buffer.get(), int(frame.size()),
        firstByteRewritten(buffer.get(), int(frame.size())), target);
}

// 'count' frames of 'wireBytes' at once, then 'seconds' with nothing
struct Burst { int count; double wireBytes; double seconds; };
// Bursts one after the other, 'repeats' times
struct Run { QList<Burst> bursts; int repeats; };

TrafficBacklog backlogOf(const SafetyPolicy &policy, const QList<Run> &runs)
{
    TrafficBacklog all;
    for (const Run &run : runs) {
        TrafficBacklog once;
        for (const Burst &burst : run.bursts) {
            for (int i = 0; i < burst.count; i++)
                once.append(TrafficBacklog::frame(burst.wireBytes));
            once.append(policy.wait(burst.seconds));
        }
        once.repeat(run.repeats);
        all.append(once);
    }
    return all;
}

} // namespace

Q_DECLARE_METATYPE(QList<Run>)

class TestSafetyPolicy : public QObject
{
    Q_OBJECT

private slots:
    void settings_data();
    void settings();
    void unknownKeyIsRefused_data();
    void unknownKeyIsRefused();
    void noKeysNoLimits();
    void target_data();
    void target();
    void noTargetsAllowAnything();
    void cutHeaderIsNeverAllowed_data();
    void cutHeaderIsNeverAllowed();
    void rateOverLimitRefused_data();
    void rateOverLimitRefused();
    void togetherOverLimitRefused_data();
    void togetherOverLimitRefused();
    void backlogIsAsFrameByFrame();
    void signatureOverTheHeaderIsRefused_data();
    void signatureOverTheHeaderIsRefused();
    void sentFrameKeepsItsDestination_data();
    void sentFrameKeepsItsDestination();
};

void TestSafetyPolicy::settings_data()
{
    QTest::addColumn<QByteArray>("line");
    QTest::addColumn<bool>("ok");
    // The policy read, or the key the error must name
    QTest::addColumn<QString>("expected");

    const auto good = [](const char *name, const char *line, const char *bits,
                         const char *packets, const char *seconds,
                         const char *targets, const char *nonip) {
        QTest::newRow(name) << QByteArray(line) << true
            << QString("bits=%1 packets=%2 seconds=%3 targets=%4 nonip=%5")
                   .arg(bits, packets, seconds, targets, nonip);
    };
    const auto bad = [](const char *name, const char *line, const char *key) {
        QTest::newRow(name) << QByteArray(line) << false << QString(key);
    };

    good("rate", "MaxRate=100", "100000000", "0", "0", "", "0");
    good("rateDecimal", "MaxRate=0.5", "500000", "0", "0", "", "0");
    good("rateZero", "MaxRate=0", "0", "0", "0", "", "0");
    bad("rateText", "MaxRate=fast", "Safety/MaxRate");
    bad("rateNegative", "MaxRate=-1", "Safety/MaxRate");
    bad("rateInf", "MaxRate=inf", "Safety/MaxRate");
    bad("rateNan", "MaxRate=nan", "Safety/MaxRate");
    bad("rateComma", "MaxRate=100,5", "Safety/MaxRate");
    bad("rateEmpty", "MaxRate=", "Safety/MaxRate");

    good("packets", "MaxPacketRate=1200", "0", "1200", "0", "", "0");
    good("packetsZero", "MaxPacketRate=0", "0", "0", "0", "", "0");
    bad("packetsText", "MaxPacketRate=many", "Safety/MaxPacketRate");
    bad("packetsNegative", "MaxPacketRate=-5", "Safety/MaxPacketRate");
    bad("packetsInf", "MaxPacketRate=inf", "Safety/MaxPacketRate");
    bad("packetsComma", "MaxPacketRate=1,2", "Safety/MaxPacketRate");

    good("duration", "MaxDuration=60", "0", "0", "60", "", "0");
    good("durationZero", "MaxDuration=0", "0", "0", "0", "", "0");
    bad("durationDecimal", "MaxDuration=1.5", "Safety/MaxDuration");
    bad("durationNegative", "MaxDuration=-1", "Safety/MaxDuration");
    bad("durationNotAnInt", "MaxDuration=2147483648", "Safety/MaxDuration");
    bad("durationText", "MaxDuration=1m", "Safety/MaxDuration");

    good("targets", "AllowedTargets=10.0.0.0/8, 2001:db8::/32",
         "0", "0", "0", "10.0.0.0/8,2001:db8::/32", "0");
    good("targetsQuoted", "AllowedTargets=\"10.0.0.0/8, 2001:db8::/32\"",
         "0", "0", "0", "10.0.0.0/8,2001:db8::/32", "0");
    good("targetsOneHost", "AllowedTargets=192.0.2.7",
         "0", "0", "0", "192.0.2.7/32", "0");
    good("targetsNetmask", "AllowedTargets=10.0.0.0/255.0.0.0",
         "0", "0", "0", "10.0.0.0/8", "0");
    bad("targetsOneNumber", "AllowedTargets=10", "Safety/AllowedTargets");
    bad("targetsOneNumberWithPrefix", "AllowedTargets=10/8",
        "Safety/AllowedTargets");
    bad("targetsThreeNumbers", "AllowedTargets=10.1.2.",
        "Safety/AllowedTargets");
    bad("targetsOneBad", "AllowedTargets=10.0.0.0/8, lab",
        "Safety/AllowedTargets");
    bad("targetsPrefixTooLong", "AllowedTargets=10.0.0.0/33",
        "Safety/AllowedTargets");
    bad("targetsEmpty", "AllowedTargets=", "Safety/AllowedTargets");
    bad("targetsTrailingComma", "AllowedTargets=10.0.0.0/8,",
        "Safety/AllowedTargets");

    good("nonIpTrue", "AllowNonIp=true", "0", "0", "0", "", "1");
    good("nonIpOne", "AllowNonIp=1", "0", "0", "0", "", "1");
    good("nonIpFalse", "AllowNonIp=false", "0", "0", "0", "", "0");
    good("nonIpZero", "AllowNonIp=0", "0", "0", "0", "", "0");
    bad("nonIpNo", "AllowNonIp=no", "Safety/AllowNonIp");
    bad("nonIpYes", "AllowNonIp=yes", "Safety/AllowNonIp");
    bad("nonIpEmpty", "AllowNonIp=", "Safety/AllowNonIp");
}

void TestSafetyPolicy::settings()
{
    QFETCH(QByteArray, line);
    QFETCH(bool, ok);
    QFETCH(QString, expected);

    QString error;
    const auto policy = read("[Safety]\n" + line + "\n", &error);

    QCOMPARE(policy.has_value(), ok);
    if (ok)
        QCOMPARE(describe(*policy), expected);
    else
        QVERIFY2(error.startsWith(expected), qPrintable(error));
}

void TestSafetyPolicy::unknownKeyIsRefused_data()
{
    QTest::addColumn<QByteArray>("ini");
    QTest::addColumn<QString>("key");

    QTest::newRow("typo") << QByteArray("[Safety]\nMaxRtae=1\n")
                          << QString("Safety/MaxRtae");
    QTest::newRow("caseOfTheKey") << QByteArray("[Safety]\nmaxrate=1\n")
                                  << QString("Safety/maxrate");
    QTest::newRow("caseOfTheGroup") << QByteArray("[safety]\nMaxRate=1\n")
                                    << QString("safety/MaxRate");
    QTest::newRow("upperCaseGroup") << QByteArray("[SAFETY]\nAllowNonIp=1\n")
                                    << QString("SAFETY/AllowNonIp");
    QTest::newRow("subKey") << QByteArray("[Safety]\nMaxRate\\x=1\n")
                            << QString("Safety/MaxRate/x");
    QTest::newRow("oneGoodOneBad")
        << QByteArray("[Safety]\nMaxRate=1\nMaxDurations=1\n")
        << QString("Safety/MaxDurations");
}

void TestSafetyPolicy::unknownKeyIsRefused()
{
    QFETCH(QByteArray, ini);
    QFETCH(QString, key);

    QString error;
    QVERIFY(!read(ini, &error));
    QVERIFY2(error.startsWith(key), qPrintable(error));
}

void TestSafetyPolicy::noKeysNoLimits()
{
    QString error;
    const auto policy = read("RateAccuracy=Low\n"
                             "[RpcServer]\nAddress=127.0.0.1\n", &error);

    QVERIFY2(policy, qPrintable(error));
    QCOMPARE(describe(*policy), describe(SafetyPolicy()));
}

void TestSafetyPolicy::target_data()
{
    QTest::addColumn<QByteArray>("frame");
    QTest::addColumn<bool>("allowNonIp");
    QTest::addColumn<TargetCheck>("expected");
    QTest::addColumn<QString>("target");

    const auto row = [](const char *name, const QByteArray &frame,
                        TargetCheck expected, const char *target = "",
                        bool allowNonIp = false) {
        QTest::newRow(name) << frame << allowNonIp << expected
                            << QString(target);
    };
    const auto Allowed = TargetCheck::Allowed;
    const auto Refused = TargetCheck::Refused;
    const auto NotIp = TargetCheck::NotIp;
    const auto Truncated = TargetCheck::Truncated;

    row("ip4", eth(0x0800, ip4("10.1.2.3")), Allowed);
    row("ip4Outside", eth(0x0800, ip4("192.168.1.1")), Refused, "192.168.1.1");
    row("ip4WithOptions", eth(0x0800, ip4("192.168.1.1", 15)), Refused,
        "192.168.1.1");
    row("ip6", eth(0x86dd, ip6("2001:db8::1")), Allowed);
    row("ip6Outside", eth(0x86dd, ip6("2001:db9::1")), Refused, "2001:db9::1");
    row("oneVlan", eth(0x0800, ip4("192.168.1.1"), {0x8100}), Refused,
        "192.168.1.1");
    row("fourVlans",
        eth(0x0800, ip4("10.1.2.3"), {0x88a8, 0x9100, 0x9200, 0x8100}),
        Allowed);
    row("fiveVlans",
        eth(0x0800, ip4("10.1.2.3"), {0x8100, 0x8100, 0x8100, 0x8100, 0x8100}),
        Truncated);
    row("vlan9100", eth(0x0800, ip4("192.168.1.1"), {0x9100}), Refused,
        "192.168.1.1");
    row("arp", eth(0x0806, arp("10.1.2.3")), Allowed);
    row("arpOutside", eth(0x0806, arp("192.168.1.1")), Refused,
        "192.168.1.1");
    row("arpNotIp4", eth(0x0806, arp("10.1.2.3", 0x86dd)), Truncated);
    row("vxlanInnerOutside", vxlan("10.1.2.3", "192.168.1.1"), Allowed);
    row("vxlanOuterOutside", vxlan("192.168.1.1", "10.1.2.3"), Refused,
        "192.168.1.1");
    row("multicast", eth(0x0800, ip4("224.0.0.1")), Refused, "224.0.0.1");
    row("multicast6", eth(0x86dd, ip6("ff02::1")), Refused, "ff02::1");
    row("broadcast", eth(0x0800, ip4("255.255.255.255")), Refused,
        "255.255.255.255");
    // An IPv6 destination is not in an IPv4 network
    row("mappedIp4", eth(0x86dd, ip6("::ffff:10.1.2.3")), Refused,
        "::ffff:10.1.2.3");
    row("llc", llc(QByteArray::fromHex("424203000000")), NotIp, "LLC");
    row("llcAllowed", llc(QByteArray::fromHex("424203000000")), Allowed, "",
        true);
    row("snapIp4", snap("000000", 0x0800, ip4("10.1.2.3")), Allowed);
    row("snapIp4Outside", snap("000000", 0x0800, ip4("192.168.1.1")), Refused,
        "192.168.1.1");
    row("snapOtherOui", snap("00000c", 0x2000, QByteArray(8, 0)), NotIp,
        "LLC");
    row("mpls", eth(0x8847, ip4("10.1.2.3")), NotIp, "EtherType 0x8847");
    row("lldp", eth(0x88cc, QByteArray(8, 0)), NotIp, "EtherType 0x88cc");
    row("mplsAllowed", eth(0x8847, ip4("192.168.1.1")), Allowed, "", true);
    row("ip4Version6", eth(0x0800, ip4("10.1.2.3", 5, 6)), Truncated, "",
        true);
    row("ip6Version4", eth(0x86dd, ip6("2001:db8::1", 4)), Truncated, "",
        true);
    row("ip4HeaderTooShort", eth(0x0800, ip4("10.1.2.3", 4)), Truncated, "",
        true);
    row("empty", QByteArray(), Truncated, "", true);
}

void TestSafetyPolicy::target()
{
    QFETCH(QByteArray, frame);
    QFETCH(bool, allowNonIp);
    QFETCH(TargetCheck, expected);
    QFETCH(QString, target);

    QString got;
    QCOMPARE(int(check(targetPolicy(allowNonIp), frame, &got)), int(expected));
    QCOMPARE(got, target);
}

void TestSafetyPolicy::noTargetsAllowAnything()
{
    QString target;
    QCOMPARE(int(check(SafetyPolicy(), eth(0x88cc, QByteArray(8, 0)),
                       &target)),
             int(TargetCheck::Allowed));
}

void TestSafetyPolicy::cutHeaderIsNeverAllowed_data()
{
    QTest::addColumn<QByteArray>("frame"); // headers up to IP or ARP only

    QTest::newRow("ip4") << eth(0x0800, ip4("10.1.2.3"));
    QTest::newRow("ip4WithOptions") << eth(0x0800, ip4("10.1.2.3", 8));
    QTest::newRow("ip6") << eth(0x86dd, ip6("2001:db8::1"));
    QTest::newRow("fourVlans")
        << eth(0x0800, ip4("10.1.2.3"), {0x8100, 0x8100, 0x8100, 0x8100});
    QTest::newRow("arp") << eth(0x0806, arp("10.1.2.3"));
    QTest::newRow("vlanArp") << eth(0x0806, arp("10.1.2.3"), {0x8100});
    QTest::newRow("snapIp4") << snap("000000", 0x0800, ip4("10.1.2.3"));
}

void TestSafetyPolicy::cutHeaderIsNeverAllowed()
{
    QFETCH(QByteArray, frame);

    QString target;
    for (bool allowNonIp : {false, true}) {
        const SafetyPolicy policy = targetPolicy(allowNonIp);
        for (int length = 0; length < frame.size(); ++length) {
            const TargetCheck got = check(policy, frame.left(length), &target);
            QVERIFY2(got == TargetCheck::Truncated,
                     qPrintable(QString("cut at %1: %2")
                                    .arg(length).arg(int(got))));
        }
        QCOMPARE(int(check(policy, frame, &target)), int(TargetCheck::Allowed));
        QCOMPARE(int(check(policy, frame + QByteArray(18, 0), &target)),
                 int(TargetCheck::Allowed));
    }
}

void TestSafetyPolicy::rateOverLimitRefused_data()
{
    QTest::addColumn<double>("maxMbit");
    QTest::addColumn<double>("maxPackets");
    QTest::addColumn<double>("packets");
    QTest::addColumn<double>("wireBytes");
    QTest::addColumn<double>("seconds");
    QTest::addColumn<QString>("problem");

    const double inf = std::numeric_limits<double>::infinity();
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const QString topSpeedBits("is at top speed, and Safety/MaxRate in "
                               "drone.ini sets a limit: give it a rate");
    const QString topSpeedPackets("is at top speed, and Safety/MaxPacketRate "
                                  "in drone.ini sets a limit: give it a rate");
    const QString packetsOver("would send 1290 packets/s, over the 1200 of "
                              "Safety/MaxPacketRate in drone.ini");

    // 100 Mbit/s are 12 500 000 bytes on the line each second
    QTest::newRow("atTheLimit")
        << 100. << 0. << 1000. << 12500000. << 1. << QString();
    QTest::newRow("onePercentOver")
        << 100. << 0. << 1000. << 12625000. << 1. << QString();
    QTest::newRow("justOverOnePercent")
        << 100. << 0. << 1000. << 12626250. << 1.
        << QString("would send 101.01 Mbit/s, over the 100 Mbit/s of "
                   "Safety/MaxRate in drone.ini");
    QTest::newRow("over")
        << 100. << 0. << 1000. << 37500000. << 2.
        << QString("would send 150 Mbit/s, over the 100 Mbit/s of "
                   "Safety/MaxRate in drone.ini");
    QTest::newRow("packetsAtTheLimit")
        << 0. << 1200. << 1200. << 100800. << 1. << QString();
    QTest::newRow("packetsOnePercentOver")
        << 0. << 1200. << 1212. << 101808. << 1. << QString();
    QTest::newRow("packetsOver")
        << 0. << 1200. << 1290. << 108360. << 1. << packetsOver;
    QTest::newRow("bitsUnderPacketsOver")
        << 100. << 1200. << 1290. << 108360. << 1. << packetsOver;
    QTest::newRow("noDuration")
        << 100. << 0. << 1. << 84. << 0. << topSpeedBits;
    QTest::newRow("negativeDuration")
        << 100. << 0. << 1. << 84. << -1. << topSpeedBits;
    QTest::newRow("infiniteDuration")
        << 100. << 0. << 1. << 84. << inf << topSpeedBits;
    QTest::newRow("nanDuration")
        << 100. << 0. << 1. << 84. << nan << topSpeedBits;
    QTest::newRow("topSpeedWithPacketLimit")
        << 0. << 1200. << 1. << 84. << 0. << topSpeedPackets;
    QTest::newRow("noLimit")
        << 0. << 0. << 1. << 84. << 0. << QString();
}

void TestSafetyPolicy::rateOverLimitRefused()
{
    QFETCH(double, maxMbit);
    QFETCH(double, maxPackets);
    QFETCH(double, packets);
    QFETCH(double, wireBytes);
    QFETCH(double, seconds);
    QFETCH(QString, problem);

    SafetyPolicy policy;
    policy.maxBitsPerSec = maxMbit * 1e6;
    policy.maxPacketsPerSec = maxPackets;

    QCOMPARE(policy.rateProblem(packets, wireBytes, seconds), problem);
}

void TestSafetyPolicy::togetherOverLimitRefused_data()
{
    QTest::addColumn<double>("maxMbit");
    QTest::addColumn<double>("maxPackets");
    QTest::addColumn<QList<Run>>("runs");
    QTest::addColumn<QString>("problem");

    const auto row = [](const char *name, double mbit, double packets,
                        const QList<Run> &runs, const QString &problem) {
        QTest::newRow(name) << mbit << packets << runs << problem;
    };
    const QString packetsOver("would send too much together: %1 packets, over "
                              "the %2 packets that Safety/MaxPacketRate in "
                              "drone.ini lets out in a second");
    const QString bitsOver("would send too much together: %1 Mbit, over the "
                           "%2 Mbit that Safety/MaxRate in drone.ini lets out "
                           "in a second");

    // 0.008 Mbit/s are 1000 bytes on the line each second
    row("one frame over a second", 0.008, 0, {{{{1, 1500, 2}}, 10}}, {});
    row("that frame twice at once", 0.008, 0, {{{{2, 1500, 0}}, 1}},
        bitsOver.arg("0.024", "0.008"));
    row("one frame under a packet a second", 0, 0.5, {{{{1, 84, 4}}, 10}}, {});
    row("two frames under a packet a second", 0, 0.5, {{{{2, 84, 4}}, 1}},
        packetsOver.arg("2", "0.5"));
    row("a second at the limit", 0, 100, {{{{100, 84, 0}}, 1}}, {});
    row("2% over a second", 0, 100, {{{{102, 84, 0}}, 1}},
        packetsOver.arg("102", "100"));
    row("two halves together", 0, 100,
        {{{{51, 84, 0}}, 1}, {{{51, 84, 1}}, 1}},
        packetsOver.arg("102", "100"));
    row("two halves apart", 0, 100,
        {{{{51, 84, 0.5}}, 1}, {{{51, 84, 0.5}}, 1}}, {});
    row("repeated, at 101% of the limit", 0, 100,
        {{{{101, 84, 1}}, 1000000}}, {});
    // 9.5 more each time
    row("repeated, growing", 0, 100, {{{{60, 84, 0.5}}, 100}},
        packetsOver.arg("1000.5", "100"));
    row("bits before packets", 0.008, 1, {{{{3, 1000, 0}}, 1}},
        bitsOver.arg("0.024", "0.008"));
    row("packets, bits within", 8, 1, {{{{3, 1000, 0}}, 1}},
        packetsOver.arg("3", "1"));
    row("no limits", 0, 0, {{{{1000, 1500, 0}}, 1000}}, {});
}

void TestSafetyPolicy::togetherOverLimitRefused()
{
    QFETCH(double, maxMbit);
    QFETCH(double, maxPackets);
    QFETCH(QList<Run>, runs);
    QFETCH(QString, problem);

    SafetyPolicy policy;
    policy.maxBitsPerSec = maxMbit * 1e6;
    policy.maxPacketsPerSec = maxPackets;

    QCOMPARE(policy.togetherProblem(backlogOf(policy, runs)), problem);
}

// The four numbers of a list are those of walking it frame by frame
void TestSafetyPolicy::backlogIsAsFrameByFrame()
{
    SafetyPolicy policy;
    policy.maxBitsPerSec = 8 * 1000;    // 1000 bytes/s
    policy.maxPacketsPerSec = 10;
    const double bytesPerSec = 1010, framesPerSec = 10.1;

    QRandomGenerator random(1);
    for (int list = 0; list < 3000; list++) {
        QList<Run> runs(random.bounded(1, 4));
        for (Run &run : runs) {
            run.bursts.resize(random.bounded(1, 4));
            for (Burst &burst : run.bursts)
                burst = {random.bounded(0, 5),
                         double(random.bounded(84, 1500)),
                         random.bounded(4) ? random.generateDouble() * 3 : 0};
            run.repeats = random.bounded(1, 7);
        }

        double bytes = 0, frames = 0, mostBytes = 0, mostFrames = 0;
        for (const Run &run : std::as_const(runs)) {
            for (int repeat = 0; repeat < run.repeats; repeat++) {
                for (const Burst &burst : run.bursts) {
                    for (int i = 0; i < burst.count; i++) {
                        mostBytes = qMax(mostBytes, bytes += burst.wireBytes);
                        mostFrames = qMax(mostFrames, frames += 1);
                    }
                    bytes = qMax(0.0, bytes - bytesPerSec * burst.seconds);
                    frames = qMax(0.0, frames - framesPerSec * burst.seconds);
                }
            }
        }

        const TrafficBacklog backlog = backlogOf(policy, runs);
        const auto same = [](double value, double expected) {
            return qAbs(value - expected) <= 1e-9 * (1 + qAbs(expected));
        };
        QVERIFY2(same(backlog.bytes.peak, mostBytes)
                     && same(backlog.bytes.end, bytes)
                     && same(backlog.frames.peak, mostFrames)
                     && same(backlog.frames.end, frames),
                 qPrintable(QString("list %1: %2 %3 %4 %5, not %6 %7 %8 %9")
                     .arg(list).arg(backlog.bytes.peak)
                     .arg(backlog.bytes.end).arg(backlog.frames.peak)
                     .arg(backlog.frames.end).arg(mostBytes).arg(bytes)
                     .arg(mostFrames).arg(frames)));
    }
}

void TestSafetyPolicy::signatureOverTheHeaderIsRefused_data()
{
    QTest::addColumn<QByteArray>("frame");
    QTest::addColumn<bool>("nonIp");
    QTest::addColumn<bool>("refused");

    const auto row = [](const char *name, const QByteArray &header, int length,
                        bool sequence, bool refused, bool nonIp = false) {
        QTest::addRow("%s %s %d", name, sequence ? "sequence" : "ttag", length)
            << marked(header, length, sequence) << nonIp << refused;
    };
    const QByteArray v4 = eth(0x0800, ip4("10.1.2.3"));                 // 34
    const QByteArray vlan = eth(0x0800, ip4("10.1.2.3"), {0x8100});     // 38
    const QByteArray options = eth(0x0800, ip4("10.1.2.3", 8));         // 46
    const QByteArray v6 = eth(0x86dd, ip6("2001:db8::1"));              // 54
    const QByteArray who = eth(0x0806, arp("10.1.2.3"));                // 42
    const QByteArray other = eth(0x88cc, QByteArray());                 // 14
    const QByteArray bridge = llc(QByteArray::fromHex("424203"));       // 17

    // The first byte rewritten is 17 (sequence) or 6 (T-Tag) from the end
    for (int length : {44, 45, 46, 47, 50})
        row("ip4", v4, length, true, true);
    row("ip4", v4, 51, true, false);
    row("ip4", v4, 52, true, false);
    for (int length : {36, 37, 38, 39})
        row("ip4", v4, length, false, true);
    row("ip4", v4, 40, false, false);
    row("ip4", v4, 47, false, false);
    row("vlan", vlan, 54, true, true);
    row("vlan", vlan, 55, true, false);
    row("vlan", vlan, 43, false, true);
    row("vlan", vlan, 44, false, false);
    row("options", options, 62, true, true);
    row("options", options, 63, true, false);
    row("options", options, 51, false, true);
    row("options", options, 52, false, false);
    row("ip6", v6, 70, true, true);
    row("ip6", v6, 71, true, false);
    row("ip6", v6, 59, false, true);
    row("ip6", v6, 60, false, false);
    row("arp", who, 58, true, true);
    row("arp", who, 59, true, false);
    row("arp", who, 47, false, true);
    row("arp", who, 48, false, false);
    row("notIp", other, 29, true, true, true);
    row("notIp", other, 49, true, false, true);
    row("notIp", other, 19, false, true, true);
    row("notIp", other, 40, false, false, true);
    row("llc", bridge, 33, true, true, true);
    row("llc", bridge, 34, true, false, true);

    QTest::newRow("arp with no signature") << who << false << false;
}

void TestSafetyPolicy::signatureOverTheHeaderIsRefused()
{
    QFETCH(QByteArray, frame);
    QFETCH(bool, nonIp);
    QFETCH(bool, refused);

    for (bool allowNonIp : {false, true}) {
        const TargetCheck expected = refused ? TargetCheck::Truncated
            : nonIp && !allowNonIp ? TargetCheck::NotIp : TargetCheck::Allowed;
        QString target;
        QCOMPARE(int(check(anyDestination(allowNonIp), frame, &target)),
                 int(expected));
    }
}

void TestSafetyPolicy::sentFrameKeepsItsDestination_data()
{
    QTest::addColumn<QByteArray>("header"); // all that checkTarget() reads

    QByteArray udp = ip4("10.1.2.3");
    udp[9] = 17;    // its checksum is corrected on send too
    QTest::newRow("ip4") << eth(0x0800, udp);
    QTest::newRow("ip4WithOptions") << eth(0x0800, ip4("10.1.2.3", 8));
    QTest::newRow("vlanIp4") << eth(0x0800, udp, {0x8100});
    QTest::newRow("ip6") << eth(0x86dd, ip6("2001:db8::1"));
    QTest::newRow("arp") << eth(0x0806, arp("10.1.2.3"));
    QTest::newRow("snapIp4") << snap("000000", 0x0800, udp);
    QTest::newRow("llc") << llc(QByteArray::fromHex("424203"));
    QTest::newRow("notIp") << eth(0x88cc, QByteArray());
}

// The property, with the code that sends: what drone lets through goes out with
// the headers it looked at
void TestSafetyPolicy::sentFrameKeepsItsDestination()
{
    QFETCH(QByteArray, header);

    const SafetyPolicy policy = anyDestination(true);
    int allowed = 0;
    for (bool sequence : {false, true}) {
        for (int length = qMax(int(header.size()), sequence ? 18 : 11);
             length <= 80; length++) {
            const QByteArray checked = marked(header, length, sequence);
            QString target;
            if (check(policy, checked, &target) != TargetCheck::Allowed)
                continue;
            allowed++;

            QByteArray frame = checked;
            uchar *pkt = reinterpret_cast<uchar*>(frame.data());
            SequenceCounters counters;
            counters.add(pkt, length);
            counters.startJob();
            uint guid;
            const bool ttag = SignProtocol::packetGuid(pkt, length, &guid);
            QByteArray sent;
            QVERIFY(sendTxPacket(
                [&sent](const uchar *data, int size) {
                    sent = QByteArray(reinterpret_cast<const char*>(data),
                                      size);
                    return 0;
                },
                pkt, length, ttag, 0xab, &counters));

            QVERIFY2(sent.left(header.size()) == checked.left(header.size()),
                     qPrintable(QString("%1 bytes, sequence %2: sent %3")
                         .arg(length).arg(int(sequence))
                         .arg(QString::fromLatin1(sent.toHex()))));
        }
    }
    QVERIFY(allowed > 0);
}

QTEST_APPLESS_MAIN(TestSafetyPolicy)
#include "tst_safetypolicy.moc"
