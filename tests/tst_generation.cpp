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

// Streams with a seed, a weighted length list and modifiers with a list of
// values or a repetition (common/streambase.*, abstractprotocol.*,
// streamrandom.h)

#include "abstractprotocol.h"
#include "enginecapabilities.h"
#include "iputils.h"
#include "protocollistiterator.h"
#include "protocolmanager.h"
#include "streambase.h"
#include "streamrandom.h"

#include <google/protobuf/text_format.h>

#include <QCryptographicHash>
#include <QSet>
#include <QTest>
#include <QtEndian>

#include <cstring>
#include <limits>
#include <memory>

extern ProtocolManager *OstProtocolManager;

namespace {

// A stream written in the text format of protobuf
OstProto::Stream parse(const QString &text)
{
    OstProto::Stream proto;
    proto.mutable_stream_id()->set_id(1);
    if (!google::protobuf::TextFormat::MergeFromString(text.toStdString(),
                                                       &proto))
        qFatal("bad stream: %s", qPrintable(text));
    return proto;
}

std::unique_ptr<StreamBase> make(const QString &text)
{
    auto stream = std::make_unique<StreamBase>();
    stream->protoDataCopyFrom(parse(text));
    return stream;
}

QByteArray frame(const StreamBase &stream, int index)
{
    QByteArray buf(16384, '\0');
    buf.truncate(stream.frameValue(reinterpret_cast<uchar *>(buf.data()),
                                   int(buf.size()), index));
    return buf;
}

QByteArray frames(const StreamBase &stream, int count)
{
    QByteArray all;
    for (int i = 0; i < count; i++)
        all += frame(stream, i);
    return all;
}

quint32 be32(const QByteArray &buf, int offset)
{
    return qFromBigEndian<quint32>(buf.constData() + offset);
}

quint16 be16(const QByteArray &buf, int offset)
{
    return qFromBigEndian<quint16>(buf.constData() + offset);
}

// RFC 1071: the sum over data with a right checksum is 0xFFFF
quint16 onesSum(const QByteArray &data, quint32 sum = 0)
{
    for (int i = 0; i < data.size(); i += 2) {
        quint32 word = quint32(uchar(data.at(i))) << 8;
        if (i + 1 < data.size())
            word |= uchar(data.at(i + 1));
        sum += word;
    }
    while (sum >> 16)
        sum = (sum & 0xFFFF) + (sum >> 16);
    return quint16(sum);
}

const char *const kMacEth =
    "protocol { protocol_id { id: 100 } [OstProto.mac] { "
    "dst_mac: 1 dst_mac_mode: e_mm_fixed "
    "src_mac: 2 src_mac_mode: e_mm_fixed } } "
    "protocol { protocol_id { id: 200 } } ";

// Random length, IPv4 addresses, UDP source port and payload: mac (0), eth2
// (12), ip4 (14), udp (34), payload (42)
QString randomStream(const QString &seed, const QString &ip4 = QString())
{
    return "core { is_enabled: true len_mode: e_fl_random "
           "frame_len_min: 64 frame_len_max: 300 " + seed + " } "
           "control { num_packets: 1000 } " + kMacEth
           + "protocol { protocol_id { id: 301 } [OstProto.ip4] { "
             "src_ip: 0x0a000001 src_ip_mode: e_im_random_host "
             "dst_ip: 0x0a000001 dst_ip_mode: e_im_random_host " + ip4
           + " } } "
             "protocol { protocol_id { id: 401 } "
             "variable_field { type: kCounter16 offset: 0 mode: kRandom } } "
             "protocol { protocol_id { id: 101 } [OstProto.payload] { "
             "pattern_mode: e_dp_random } }";
}

// A payload of zeros with one modifier: 60 bytes without the FCS
QString modifierStream(const QString &field, const QString &core = QString())
{
    return "core { is_enabled: true frame_len: 64 " + core + " } "
           "control { num_packets: 1000 } "
           "protocol { protocol_id { id: 101 } variable_field { " + field
           + " } }";
}

QString listStream(const QString &entries)
{
    return "core { is_enabled: true len_mode: e_fl_list " + entries + " } "
           "control { num_packets: 1000 }";
}

QString entries(int count, int weight)
{
    return QString("length_list { length: 64 weight: %1 } ")
        .arg(weight).repeated(count);
}

} // namespace

class TestGeneration : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase() { OstProtocolManager = new ProtocolManager(); }

    void streamRandomVectors()
    {
        QCOMPARE(splitMix64(kGolden), 0xE220A8397B1DCDAFull);
        QCOMPARE(splitMix64(2 * kGolden), 0x6E789E6AA1B965F4ull);
        QCOMPARE(splitMix64(3 * kGolden), 0x06C45D188009454Full);
        QCOMPARE(streamRandom(0, 0, 0), 0xA706DD2F4D197E6Full);
        QCOMPARE(streamRandom(1, 0, 0), 0x5E41AB087439611Eull);
        QCOMPARE(streamRandom(0, 1, 0), 0x46B73E79F0C37C00ull);
        QCOMPARE(streamRandom(0, 0, 1), 0xB382A305F4414F5Eull);
        QCOMPARE(streamRandom(0x0123456789ABCDEFull, 0x203, 1000),
                 0x26480722D0E86FCDull);
        QCOMPARE(streamSeed(42, 7), 0xCCF635EE9E9E2FA4ull);
        QCOMPARE(streamSeed(streamSeed(42, 0), 1), 0xF4ABD143FEB24055ull);
        QCOMPARE(streamSeed(streamSeed(42, 1), 1), 0x4F0482A72B57EE7Dull);
    }

    void sameSeedSameFrames_data()
    {
        QTest::addColumn<QString>("seed");
        QTest::newRow("0") << "random_seed: 0";
        QTest::newRow("42") << "random_seed: 42";
    }

    void sameSeedSameFrames()
    {
        QFETCH(QString, seed);
        const auto a = make(randomStream(seed));
        const auto b = make(randomStream(seed));
        for (int i = 0; i < 1000; i++)
            QCOMPARE(frame(*a, i), frame(*b, i));
        QVERIFY(frame(*a, 0) != frame(*a, 1));
    }

    // The salts of the brief, field by field
    void seededValuesFollowTheSalts()
    {
        const auto stream = make(randomStream("random_seed: 42"));
        for (int i = 0; i < 100; i++) {
            const QByteArray f = frame(*stream, i);
            const int len = 64 + int(streamRandom(42, 0, i) % 237);
            QCOMPARE(f.size(), len - 4);
            // ip4 has 2 protocols before it; fields 10 and 11 are the
            // addresses
            QCOMPARE(be32(f, 26), 0x0a000000u
                     | (quint32(streamRandom(42, 3 << 16 | 10, i)) & 0xFF));
            QCOMPARE(be32(f, 30), 0x0a000000u
                     | (quint32(streamRandom(42, 3 << 16 | 11, i)) & 0xFF));
            // modifier 0 of udp
            QCOMPARE(be16(f, 34),
                     quint16(streamRandom(42, 4 << 16 | 0x8000, i)));
            // payload: little endian words
            for (int word = 0; 42 + word * 8 < f.size(); word++) {
                char bytes[8];
                qToLittleEndian(
                    streamRandom(42, 5 << 16, quint64(i) << 16 | word), bytes);
                QCOMPARE(f.mid(42 + word * 8, 8),
                         QByteArray(bytes, qMin(8, int(f.size()) - 42
                                                       - word * 8)));
            }
        }
    }

    // The same constant on Windows and Linux
    void seededFramesGolden()
    {
        const auto stream = make(randomStream("random_seed: 42"));
        QCOMPARE(QCryptographicHash::hash(frames(*stream, 1000),
                                          QCryptographicHash::Sha256).toHex(),
                 QByteArray("891a5ad6c970e3e72a11f5c36d1ad0a6"
                            "f61bb2dc8fdac55a041204227941192a"));
    }

    void differentSeedDifferentFrames()
    {
        const auto a = make(randomStream("random_seed: 0"));
        const auto b = make(randomStream("random_seed: 1"));
        QVERIFY(frames(*a, 20) != frames(*b, 20));
    }

    // Full 32 bit hosts: two equal values would be the same salt
    void fieldsAreIndependent()
    {
        const QString random = "src_ip_mode: e_im_random_host src_ip_mask: 0 "
                               "dst_ip_mode: e_im_random_host dst_ip_mask: 0";
        const QString ip4 = "protocol { protocol_id { id: 301 } "
                            "[OstProto.ip4] { " + random + " } } ";
        const QString core = "core { is_enabled: true frame_len: 128 "
                             "random_seed: 7 } ";
        const auto two = make(core + kMacEth + ip4 + ip4);
        const auto combo = make(
            core + kMacEth + "protocol { protocol_id { id: 305 } "
            "[OstProto.ip4over4] { [OstProto.ip4_outer] { " + random
            + " } [OstProto.ip4_inner] { " + random + " } } }");
        for (const StreamBase *stream : {two.get(), combo.get()}) {
            for (int i = 0; i < 100; i++) {
                const QByteArray f = frame(*stream, i);
                QVERIFY(be32(f, 26) != be32(f, 30)); // source, destination
                QVERIFY(be32(f, 26) != be32(f, 46)); // outer, inner source
                QVERIFY(be32(f, 30) != be32(f, 50));
            }
        }
    }

    // Without a seed: the sources of 1.3.0
    void noSeedKeepsTodaysBehaviour()
    {
        const auto stream = make(randomStream(QString()));
        for (int i = 0; i < 100; i++) {
            quint64 x = quint64(reinterpret_cast<quintptr>(stream.get()))
                    + (quint64(i) + 1) * 0x9E3779B97F4A7C15ull;
            x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
            x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
            x ^= x >> 31;
            QCOMPARE(stream->frameLen(i), quint16(64 + x % 237));
        }
        // The global generator: not the same twice
        const QByteArray first = frame(*stream, 0);
        const QByteArray again = frame(*stream, 0);
        QCOMPARE(first.size(), again.size());
        QVERIFY(first.mid(42) != again.mid(42));
    }

    void seededChecksumsAreRight_data()
    {
        QTest::addColumn<int>("id");       // of protocol.proto
        QTest::addColumn<int>("protocol"); // of the pseudo header; 0: none
        QTest::newRow("udp") << 401 << 17;
        QTest::newRow("tcp") << 400 << 6;
        QTest::newRow("icmp") << 402 << 0;
    }

    void seededChecksumsAreRight()
    {
        QFETCH(int, id);
        QFETCH(int, protocol);
        const auto stream = make(randomStream("random_seed: 3")
            .replace("id: 401", QString("id: %1").arg(id)));
        for (int i = 0; i < 200; i++) {
            const QByteArray f = frame(*stream, i);
            QCOMPARE(onesSum(f.mid(14, 20)), quint16(0xFFFF));
            const int length = int(f.size()) - 34;
            if (id == 401)
                QCOMPARE(int(be16(f, 38)), length);
            // Pseudo header: addresses, protocol and length
            QCOMPARE(protocol ? onesSum(f.mid(26, 8) + f.mid(34),
                                        quint32(protocol + length))
                              : onesSum(f.mid(34)),
                     quint16(0xFFFF));
        }
    }

    void seededProtocolsRepeat_data()
    {
        QTest::addColumn<QString>("protocols");
        QTest::newRow("arp")
            << "protocol { protocol_id { id: 300 } [OstProto.arp] { "
               "sender_proto_addr_mode: kRandomHost "
               "target_proto_addr_mode: kRandomHost } }";
        QTest::newRow("ip6")
            << "protocol { protocol_id { id: 302 } [OstProto.ip6] { "
               "src_addr_mode: kRandomHost dst_addr_mode: kRandomHost } }";
        QTest::newRow("igmp")
            << "protocol { protocol_id { id: 301 } } "
               "protocol { protocol_id { id: 403 } [OstProto.igmp] { "
               "group_address { v4: 0xe0000001 } group_mode: kRandomGroup } }";
        QTest::newRow("mld")
            << "protocol { protocol_id { id: 302 } } "
               "protocol { protocol_id { id: 404 } [OstProto.mld] { "
               "group_address { v6_hi: 0xff02000000000000 v6_lo: 1 } "
               "group_mode: kRandomGroup } }";
    }

    void seededProtocolsRepeat()
    {
        QFETCH(QString, protocols);
        const QString text = "core { is_enabled: true frame_len: 128 "
                             "random_seed: 9 } " + QString(kMacEth)
                             + protocols;
        const auto a = make(text);
        const auto b = make(text);
        for (int i = 0; i < 100; i++)
            QCOMPARE(frame(*a, i), frame(*b, i));
        QVERIFY(frame(*a, 0) != frame(*a, 1));
        if (qstrcmp(QTest::currentDataTag(), "igmp") == 0)
            QCOMPARE(onesSum(frame(*a, 5).mid(34, 8)), quint16(0xFFFF));
    }

    void lengthListWeights()
    {
        const auto stream = make(listStream(
            "length_list { length: 64 weight: 7 } "
            "length_list { length: 570 weight: 4 } "
            "length_list { length: 1518 }"));
        const QList<int> expected = {64, 570, 64,  64, 570, 64,
                                     1518, 64, 570, 64, 570, 64};
        for (int i = 0; i < 24; i++) {
            QCOMPARE(int(stream->frameLen(i)), expected.at(i % 12));
            QCOMPARE(int(frame(*stream, i).size()), expected.at(i % 12) - 4);
        }
        QCOMPARE(int(stream->frameLenAvg()), (7 * 64 + 4 * 570 + 1518) / 12);
        QCOMPARE(int(stream->largestFrameLen()), 1518);
        QCOMPARE(stream->frameSizeVariableCount(), 12);
        QCOMPARE(stream->frameVariableCount(), 12);
    }

    void lengthListLimits_data()
    {
        QTest::addColumn<QString>("list");
        QTest::addColumn<bool>("good");
        QTest::newRow("empty") << "" << false;
        QTest::newRow("weight 0") << entries(1, 0) << false;
        QTest::newRow("257 entries") << entries(257, 1) << false;
        QTest::newRow("sum 4097") << entries(1, 4096) + entries(1, 1) << false;
        QTest::newRow("sum over 2^32")
            << entries(2, 2147483647) + entries(1, 3) << false;
        QTest::newRow("256 entries, sum 4096") << entries(256, 16) << true;
    }

    void lengthListLimits()
    {
        QFETCH(QString, list);
        QFETCH(bool, good);
        const OstProto::Stream proto = parse(listStream(list));
        QCOMPARE(lengthListProblem(proto.core()).isEmpty(), good);

        // A bad list is not worked out: 64, as an unknown mode
        const auto stream = make(listStream(list));
        QCOMPARE(int(stream->frameLen(3)), 64);
        QCOMPARE(int(stream->frameLenAvg()), 64);
        QCOMPARE(int(stream->largestFrameLen()), 64);
        QCOMPARE(stream->frameSizeVariableCount(), good ? 4096 : 1);
    }

    void listModifierCycles()
    {
        // value, count and step do not count
        const auto stream = make(modifierStream(
            "mode: kList list_values: [7, 9, 200] value: 5 count: 2 step: 3"));
        for (int i = 0; i < 9; i++)
            QCOMPARE(int(uchar(frame(*stream, i).at(0))),
                     (QList<int>{7, 9, 200}).at(i % 3));

        const auto masked = make(modifierStream(
            "mode: kList mask: 0x0f list_values: 0x35"));
        QCOMPARE(int(uchar(frame(*masked, 0).at(0))), 0x05);
    }

    void repeatHoldsValue_data()
    {
        QTest::addColumn<QString>("field");
        QTest::addColumn<QString>("seed");
        QTest::newRow("increment") << "mode: kIncrement" << "";
        QTest::newRow("decrement") << "mode: kDecrement value: 100" << "";
        QTest::newRow("list") << "mode: kList list_values: [1, 2, 3, 4]" << "";
        QTest::newRow("random") << "mode: kRandom" << "";
        QTest::newRow("random with a seed")
            << "mode: kRandom" << "random_seed: 5";
    }

    void repeatHoldsValue()
    {
        QFETCH(QString, field);
        QFETCH(QString, seed);
        const auto stream = make(modifierStream(
            "type: kCounter32 repeat: 3 " + field, seed));
        QList<quint32> values;
        for (int i = 0; i < 12; i++)
            values.append(be32(frame(*stream, i), 0));
        for (int i = 0; i < 12; i++)
            QCOMPARE(values.at(i), values.at(i - i % 3));
        for (int i = 3; i < 12; i += 3)
            QVERIFY(values.at(i) != values.at(i - 3));
    }

    void repeatAndCountWrap()
    {
        const auto stream = make(modifierStream(
            "value: 10 count: 4 step: 2 repeat: 3"));
        for (int i = 0; i < 30; i++)
            QCOMPARE(int(uchar(frame(*stream, i).at(0))), 10 + 2 * (i / 3 % 4));
    }

    void zeroCountDoesNotDivide_data()
    {
        QTest::addColumn<QString>("field");
        QTest::addColumn<int>("byte"); // of every frame; -1: any
        QTest::newRow("increment") << "value: 9 count: 0 repeat: 0" << 9;
        QTest::newRow("decrement")
            << "mode: kDecrement value: 9 count: 0 repeat: 0" << 9;
        QTest::newRow("random") << "mode: kRandom count: 0 repeat: 0" << -1;
        QTest::newRow("empty list") << "mode: kList value: 9 repeat: 0" << 0;
    }

    void zeroCountDoesNotDivide()
    {
        QFETCH(QString, field);
        QFETCH(int, byte);
        const auto stream = make(modifierStream(field));
        for (int i = 0; i < 5; i++) {
            const QByteArray f = frame(*stream, i);
            QCOMPARE(f.size(), 60);
            if (byte >= 0)
                QCOMPARE(int(uchar(f.at(0))), byte);
        }
        QCOMPARE(stream->frameVariableCount(), 1);
    }

    void variableCount_data()
    {
        QTest::addColumn<QString>("field");
        QTest::addColumn<int>("count");
        QTest::newRow("count x repeat") << "count: 16 repeat: 3" << 48;
        QTest::newRow("list x repeat")
            << "mode: kList list_values: [1, 2, 3, 4, 5] repeat: 4" << 20;
        QTest::newRow("count 0") << "count: 0 repeat: 5" << 5;
        QTest::newRow("saturated") << "count: 4294967295 repeat: 4294967295"
                                   << std::numeric_limits<int>::max();
    }

    void variableCount()
    {
        QFETCH(QString, field);
        QFETCH(int, count);
        QCOMPARE(make(modifierStream(field))->frameVariableCount(), count);
    }

    // The cached count follows the modifiers that are added and removed
    void variableCountCacheFollowsChanges()
    {
        const auto stream = make(modifierStream("count: 3 repeat: 2"));
        QCOMPARE(stream->frameVariableCount(), 6);

        const std::unique_ptr<ProtocolListIterator> it(
            stream->createProtocolListIterator());
        AbstractProtocol *payload = it->next();
        OstProto::VariableField field;
        field.set_count(5);
        field.set_repeat(3);
        payload->appendVariableField(field);
        QCOMPARE(stream->frameVariableCount(), 30);
        payload->removeVariableField(0);
        QCOMPARE(stream->frameVariableCount(), 15);
    }

    void zeroCountIsOne_data()
    {
        QTest::addColumn<QString>("protocol"); // %1: the count

        struct { const char *name, *text, *inc, *dec; } const fields[] = {
            {"mac dst", "protocol { protocol_id { id: 100 } [OstProto.mac] { "
                        "dst_mac: 0x10 dst_mac_mode: %2 dst_mac_count: %1 "
                        "src_mac_mode: e_mm_fixed } }",
             "e_mm_inc", "e_mm_dec"},
            {"mac src", "protocol { protocol_id { id: 100 } [OstProto.mac] { "
                        "src_mac: 0x10 src_mac_mode: %2 src_mac_count: %1 "
                        "dst_mac_mode: e_mm_fixed } }",
             "e_mm_inc", "e_mm_dec"},
            {"arp sender hw",
             "protocol { protocol_id { id: 300 } [OstProto.arp] { "
             "sender_hw_addr: 0x10 sender_hw_addr_mode: %2 "
             "sender_hw_addr_count: %1 } }",
             "kIncrement", "kDecrement"},
            {"arp sender ip",
             "protocol { protocol_id { id: 300 } [OstProto.arp] { "
             "sender_proto_addr: 0x0a000010 sender_proto_addr_mode: %2 "
             "sender_proto_addr_count: %1 } }",
             "kIncrementHost", "kDecrementHost"},
            {"arp target hw",
             "protocol { protocol_id { id: 300 } [OstProto.arp] { "
             "target_hw_addr: 0x10 target_hw_addr_mode: %2 "
             "target_hw_addr_count: %1 } }",
             "kIncrement", "kDecrement"},
            {"arp target ip",
             "protocol { protocol_id { id: 300 } [OstProto.arp] { "
             "target_proto_addr: 0x0a000010 target_proto_addr_mode: %2 "
             "target_proto_addr_count: %1 } }",
             "kIncrementHost", "kDecrementHost"},
            {"ip4 src", "protocol { protocol_id { id: 301 } [OstProto.ip4] { "
                        "src_ip: 0x0a000010 src_ip_mode: %2 "
                        "src_ip_count: %1 } }",
             "e_im_inc_host", "e_im_dec_host"},
            {"ip4 dst", "protocol { protocol_id { id: 301 } [OstProto.ip4] { "
                        "dst_ip: 0x0a000010 dst_ip_mode: %2 "
                        "dst_ip_count: %1 } }",
             "e_im_inc_host", "e_im_dec_host"},
            {"ip6 src", "protocol { protocol_id { id: 302 } [OstProto.ip6] { "
                        "src_addr_lo: 0x10 src_addr_mode: %2 "
                        "src_addr_count: %1 } }",
             "kIncHost", "kDecHost"},
            {"ip6 dst", "protocol { protocol_id { id: 302 } [OstProto.ip6] { "
                        "dst_addr_lo: 0x10 dst_addr_mode: %2 "
                        "dst_addr_count: %1 } }",
             "kIncHost", "kDecHost"},
            {"igmp", "protocol { protocol_id { id: 403 } [OstProto.igmp] { "
                     "group_address { v4: 0xe0000110 } group_mode: %2 "
                     "group_count: %1 } }",
             "kIncrementGroup", "kDecrementGroup"},
            {"mld", "protocol { protocol_id { id: 404 } [OstProto.mld] { "
                    "group_address { v6_hi: 0xff0e000000000000 v6_lo: 0x110 } "
                    "group_mode: %2 group_count: %1 group_prefix: 64 } }",
             "kIncrementGroup", "kDecrementGroup"},
        };
        for (const auto &f : fields) {
            const QString text(f.text);
            QTest::addRow("%s, increment", f.name)
                << text.arg("%1", f.inc);
            QTest::addRow("%s, decrement", f.name)
                << text.arg("%1", f.dec);
        }
        // the random modes of IPv6 divided by the count too
        QTest::newRow("ip6 src, random")
            << "protocol { protocol_id { id: 302 } [OstProto.ip6] { "
               "src_addr_mode: kRandomHost src_addr_count: %1 } }";
        QTest::newRow("ip6 dst, random")
            << "protocol { protocol_id { id: 302 } [OstProto.ip6] { "
               "dst_addr_mode: kRandomHost dst_addr_count: %1 } }";
    }

    void zeroCountIsOne()
    {
        QFETCH(QString, protocol);
        const QString text = "core { is_enabled: true frame_len: 128 "
                             "random_seed: 7 } control { num_packets: 10 } ";
        const auto zero = make(text + protocol.arg(0));
        const auto one = make(text + protocol.arg(1));
        for (int i : {0, 1, 5})
            QCOMPARE(frame(*zero, i).toHex(' '), frame(*one, i).toHex(' '));
    }

    void prefixMasks()
    {
        for (quint32 prefix = 0; prefix <= 32; prefix++) {
            quint32 mask = 0;
            for (quint32 bit = 0; bit < prefix; bit++)
                mask |= quint32(1) << (31 - bit);
            QCOMPARE(ipUtils::ip4PrefixMask(prefix), mask);
        }
        QCOMPARE(ipUtils::ip4PrefixMask(33), ~quint32(0));
        QCOMPARE(ipUtils::ip4PrefixMask(UINT_MAX), ~quint32(0));

        quint64 hi = 0, lo = 0;
        for (quint32 prefix = 0; prefix <= 128; prefix++) {
            const UInt128 mask = ipUtils::ip6PrefixMask(prefix);
            QCOMPARE(mask.hi64(), hi);
            QCOMPARE(mask.lo64(), lo);
            if (prefix < 64)
                hi |= quint64(1) << (63 - prefix);
            else if (prefix < 128)
                lo |= quint64(1) << (127 - prefix);
        }
        for (quint32 prefix : {129u, UINT_MAX})
            QVERIFY(ipUtils::ip6PrefixMask(prefix) == UInt128(hi, lo));

        const UInt128 value(0x0123456789abcdefULL, 0xfedcba9876543210ULL);
        for (int shift : {-1, 0, 1, 63, 64, 65, 127, 128, 200}) {
            const int by = qMax(shift, 0);
            quint64 words[2] = {0, 0}; // low, high
            for (int bit = by; bit < 128; bit++) {
                const int from = bit - by;
                const quint64 word = from < 64 ? value.lo64() : value.hi64();
                words[bit / 64] |= ((word >> (from % 64)) & 1) << (bit % 64);
            }
            const UInt128 shifted = value << shift;
            QCOMPARE(shifted.hi64(), words[1]);
            QCOMPARE(shifted.lo64(), words[0]);
        }
    }

    void groupStaysInPrefix_data()
    {
        QTest::addColumn<QString>("protocol");
        QTest::addColumn<int>("offset"); // of the group address in the frame
        QTest::addColumn<QByteArray>("address");
        QTest::addColumn<int>("prefix");
        QTest::addColumn<int>("distinct"); // addresses in 300 frames; 0: any

        const char *const modes[][2] = {{"increment", "kIncrementGroup"},
                                        {"decrement", "kDecrementGroup"},
                                        {"random", "kRandomGroup"}};
        for (const auto &mode : modes) {
            for (int prefix : {0, 24, 48, 64, 65, 120, 128}) {
                QTest::addRow("mld /%d, %s", prefix, mode[0])
                    << QString("protocol { protocol_id { id: 404 } "
                               "[OstProto.mld] { group_address { "
                               "v6_hi: 0xff3e123456789abc "
                               "v6_lo: 0xdef0fedcba9876a5 } group_mode: %1 "
                               "group_count: 1000 group_prefix: %2 } }")
                           .arg(mode[1]).arg(prefix)
                    << 8
                    << QByteArray::fromHex("ff3e123456789abcdef0fedcba9876a5")
                    << prefix
                    << (prefix == 120 && &mode == modes ? 256 : 0);
            }
            for (int prefix : {0, 24, 31, 32}) {
                QTest::addRow("igmp /%d, %s", prefix, mode[0])
                    << QString("protocol { protocol_id { id: 403 } "
                               "[OstProto.igmp] { group_address { "
                               "v4: 0xe5a5c3a5 } group_mode: %1 "
                               "group_count: 1000 group_prefix: %2 } }")
                           .arg(mode[1]).arg(prefix)
                    << 4 << QByteArray::fromHex("e5a5c3a5") << prefix << 0;
            }
        }
    }

    void groupStaysInPrefix()
    {
        QFETCH(QString, protocol);
        QFETCH(int, offset);
        QFETCH(QByteArray, address);
        QFETCH(int, prefix);
        QFETCH(int, distinct);

        const auto stream = make("core { is_enabled: true frame_len: 64 "
                                 "random_seed: 7 } "
                                 "control { num_packets: 1000 } " + protocol);
        QSet<QByteArray> seen;
        for (int i = 0; i < 300; i++) {
            const QByteArray group = frame(*stream, i).mid(offset,
                                                           address.size());
            QCOMPARE(group.size(), address.size());
            for (int bit = 0; bit < prefix; bit++) {
                const int mask = 0x80 >> (bit % 8);
                if ((group.at(bit / 8) ^ address.at(bit / 8)) & mask)
                    QFAIL(qPrintable(QString("frame %1: %2 is outside the "
                                             "prefix").arg(i)
                                         .arg(QString(group.toHex()))));
            }
            seen.insert(group);
        }
        if (distinct)
            QCOMPARE(int(seen.size()), distinct);
    }

    void payloadWithNoRoomAddsNothing_data()
    {
        QTest::addColumn<QString>("pattern");
        QTest::addColumn<QString>("signature");
        QTest::addColumn<int>("frameLen"); // the longest with no room

        struct { const char *name, *text; } const patterns[] = {
            {"fixed word", "pattern_mode: e_dp_fixed_word pattern: 0x5a010203"},
            {"increment", "pattern_mode: e_dp_inc_byte"},
            {"decrement", "pattern_mode: e_dp_dec_byte"},
            {"random", "pattern_mode: e_dp_random"},
        };
        const QString sign = "protocol { protocol_id { id: 105 } "
                             "[OstProto.sign] { stream_guid: 7 %1 } }";
        for (const auto &p : patterns) {
            // 42 bytes of headers and 4 of FCS
            QTest::addRow("%s", p.name) << p.text << "" << 46;
            QTest::addRow("%s, signature", p.name)
                << p.text << sign.arg("") << 59;
            QTest::addRow("%s, signature with sequence", p.name)
                << p.text << sign.arg("sequence_numbers: true") << 64;
        }
    }

    // The frame is the one of the same stream without the payload protocol:
    // the signature is whole, and the UDP checksum covers what is sent
    void payloadWithNoRoomAddsNothing()
    {
        QFETCH(QString, pattern);
        QFETCH(QString, signature);
        QFETCH(int, frameLen);

        const QString text = "core { is_enabled: true frame_len: %1 } "
            + QString(kMacEth)
            + "protocol { protocol_id { id: 301 } } "
              "protocol { protocol_id { id: 401 } [OstProto.udp] { "
              "is_override_src_port: true is_override_dst_port: true "
              "src_port: 1000 dst_port: 2000 } } %2" + signature;
        const QString payload = "protocol { protocol_id { id: 101 } "
                                "[OstProto.payload] { " + pattern + " } } ";
        for (int len = frameLen; len > frameLen - 5; len--) {
            const auto with = make(text.arg(len).arg(payload));
            const auto without = make(text.arg(len).arg(QString()));
            QCOMPARE(frame(*with, 0).toHex(' '), frame(*without, 0).toHex(' '));
        }
    }
};

QTEST_GUILESS_MAIN(TestGeneration)
#include "tst_generation.moc"
