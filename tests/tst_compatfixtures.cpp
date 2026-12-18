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

// The compatibility contract of 1.3.0 (F-17): the session, the streams file and
// the RPC frames of tests/compat, written by the code of the base, are read
// today and written again byte for byte. The protobuf upgrade (OST-304) and the
// RPC v2 (OST-303a) must pass this test without regenerating the fixtures.
// OST_COMPAT_WRITE_FIXTURES=1 writes them (OST_COMPAT_WRITE_DIR: elsewhere);
// see tests/compat/README.md.
#include "compatfixtures.h"

#include "emulproto.pb.h"
#include "ossnfileformat.h"
#include "ostmfileformat.h"
#include "pbrpccommon.h"
#include "protocolmanager.h"

#include <google/protobuf/descriptor.h>
#include <google/protobuf/message.h>
#include <google/protobuf/util/message_differencer.h>

#include <QTemporaryDir>
#include <QtTest>

#include <memory>

extern ProtocolManager *OstProtocolManager;

using google::protobuf::Message;
using google::protobuf::util::MessageDifferencer;

namespace {

const google::protobuf::ServiceDescriptor *service()
{
    return OstProto::OstService::descriptor();
}

// An empty message of the given type
std::unique_ptr<Message> newMessage(const google::protobuf::Descriptor *d)
{
    return std::unique_ptr<Message>(
        google::protobuf::MessageFactory::generated_factory()
            ->GetPrototype(d)->New());
}

// The message every .req/.resp holds: its type filled by fillMessage(), without
// the fields that came after the fixtures (compatFieldsAfterFixtures())
std::unique_ptr<Message> expectedBody(const google::protobuf::MethodDescriptor *m,
                                      bool request)
{
    auto msg = newMessage(request ? m->input_type() : m->output_type());
    fillMessage(msg.get());
    const auto *pool = google::protobuf::DescriptorPool::generated_pool();
    for (const std::string &name : compatFieldsAfterFixtures()) {
        const auto *f = pool->FindFieldByName(name);
        if (f && f->containing_type() == msg->GetDescriptor())
            msg->GetReflection()->ClearField(msg.get(), f);
    }
    return msg;
}

QByteArray notifyFrame()
{
    OstProto::Notification n;
    fillMessage(&n);
    return rpcFrame(PB_MSG_TYPE_NOTIFY, OstProto::portConfigChanged,
                    QByteArray::fromStdString(n.SerializeAsString()));
}

QByteArray errorFrame()
{
    return rpcFrame(PB_MSG_TYPE_ERROR, 0, "compat error");
}

bool writeFile(const QString &path, const QByteArray &bytes)
{
    QFile f(path);
    return QDir().mkpath(QFileInfo(path).path())
           && f.open(QIODevice::WriteOnly | QIODevice::Truncate)
           && f.write(bytes) == bytes.size();
}

// The fixtures a test checks: file name relative to tests/compat -> frame
QMap<QString, QByteArray> rpcFixtures()
{
    QMap<QString, QByteArray> frames;
    for (int i = 0; i < service()->method_count(); i++) {
        const auto *m = service()->method(i);
        for (bool request : {true, false}) {
            frames.insert(
                QStringLiteral("rpc/%1.%2").arg(
                    QString::fromUtf8(m->name()), request ? "req" : "resp"),
                rpcFrame(request ? PB_MSG_TYPE_REQUEST : PB_MSG_TYPE_RESPONSE,
                         quint16(m->index()),
                         QByteArray::fromStdString(
                             expectedBody(m, request)->SerializeAsString())));
        }
    }
    frames.insert("rpc/notify.frame", notifyFrame());
    frames.insert("rpc/error.frame", errorFrame());
    return frames;
}

} // namespace

class TestCompatFixtures : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();

    void sessionFixtureOpens();
    void sessionSaveIsByteIdentical();
    void streamsFixtureOpens();
    void streamsSaveIsByteIdentical();
    void everyProtocolIdHasExtension();
    void emulationExtensionsAreLinked();
    void everyServiceMethodHasFixture();
    void rpcFramesDecode_data();
    void rpcFramesDecode();
    void rpcFramesReencodeIdentical_data();
    void rpcFramesReencodeIdentical();
    void notifyAndErrorFrames();
    void fieldsAfterFixturesAreOptional();
};

void TestCompatFixtures::initTestCase()
{
    QCoreApplication::setApplicationName("Ostinato");
    // Not qApp: with QtWidgets included it casts to QApplication (UBSan)
    QCoreApplication::instance()->setProperty("version", "1.3.0");
    QCoreApplication::instance()->setProperty("revision", "custom@");

    // The extensions are in static libraries, where only the *.pb.o that are
    // referenced get linked: ProtocolManager names those of most protocols,
    // compatLinkedMessages() the rest. Clang folds .empty() and drops the
    // references, so each pointer is read through.
    OstProtocolManager = new ProtocolManager();
    for (const auto *m : compatLinkedMessages())
        QVERIFY(m->GetDescriptor());

    if (qEnvironmentVariable("OST_COMPAT_WRITE_FIXTURES") == "1") {
        QString dir = qEnvironmentVariable("OST_COMPAT_WRITE_DIR");
        if (dir.isEmpty())
            dir = QStringLiteral(OST_COMPAT_DIR);
        QString err;
        QVERIFY2(QDir().mkpath(dir), qPrintable(dir));
        QVERIFY2(OssnFileFormat().save(compatSession(),
                                       dir + "/session.ossn", err),
                 qPrintable(err));
        QVERIFY2(OstmFileFormat().save(compatStreams(),
                                       dir + "/streams.ostm", err),
                 qPrintable(err));
        const auto frames = rpcFixtures();
        for (auto it = frames.begin(); it != frames.end(); ++it)
            QVERIFY2(writeFile(dir + "/" + it.key(), it.value()),
                     qPrintable(it.key()));
        qInfo("wrote the fixtures in %s", qPrintable(dir));
    }
}

void TestCompatFixtures::sessionFixtureOpens()
{
    OstProto::SessionContent s;
    QString err;

    QVERIFY2(OssnFileFormat().open(QStringLiteral(OST_COMPAT_DIR "/session.ossn"),
                                   s, err),
             qPrintable(err));
    QVERIFY(err.isEmpty());
    QVERIFY(MessageDifferencer::Equals(s, compatSession()));
}

void TestCompatFixtures::sessionSaveIsByteIdentical()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString path = tmp.filePath("session.ossn");
    QString err;

    QVERIFY2(OssnFileFormat().save(compatSession(), path, err), qPrintable(err));
    const QByteArray expected = readCompatFile("session.ossn");
    QVERIFY(!expected.isEmpty());
    QFile f(path);
    QVERIFY(f.open(QIODevice::ReadOnly));
    QVERIFY2(f.readAll() == expected, "session.ossn: different bytes");
}

void TestCompatFixtures::streamsFixtureOpens()
{
    OstProto::StreamConfigList s;
    QString err;

    QVERIFY2(OstmFileFormat().open(QStringLiteral(OST_COMPAT_DIR "/streams.ostm"),
                                   s, err),
             qPrintable(err));
    QVERIFY(err.isEmpty());
    QVERIFY(MessageDifferencer::Equals(s, compatStreams()));
}

void TestCompatFixtures::streamsSaveIsByteIdentical()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString path = tmp.filePath("streams.ostm");
    QString err;

    QVERIFY2(OstmFileFormat().save(compatStreams(), path, err), qPrintable(err));
    const QByteArray expected = readCompatFile("streams.ostm");
    QVERIFY(!expected.isEmpty());
    QFile f(path);
    QVERIFY(f.open(QIODevice::ReadOnly));
    QVERIFY2(f.readAll() == expected, "streams.ostm: different bytes");
}

void TestCompatFixtures::everyProtocolIdHasExtension()
{
    // Protocol ids without an extension in the generated pool: none
    const QSet<int> excluded;
    const auto *ids = OstProto::Protocol_k_descriptor();
    const auto *pool = google::protobuf::DescriptorPool::generated_pool();
    const OstProto::StreamConfigList streams = compatStreams();

    QCOMPARE(streams.stream_size(), ids->value_count());
    for (int i = 0; i < ids->value_count(); i++) {
        const int id = ids->value(i)->number();
        if (excluded.contains(id))
            continue;
        const auto *ext = pool->FindExtensionByNumber(
            OstProto::Protocol::descriptor(), id);
        QVERIFY2(ext, qPrintable(QString("no extension of Protocol number %1 (%2)")
                                     .arg(id).arg(QString::fromUtf8(ids->value(i)->name()))));

        const OstProto::Protocol &p = streams.stream(i).protocol(0);
        QCOMPARE(int(p.protocol_id().id()), id);
        QCOMPARE(int(streams.stream(i).stream_id().id()), i + 1);
        const auto *refl = p.GetReflection();
        QVERIFY2(refl->HasField(p, ext), qPrintable(QString::number(id)));
        // at least one field set, unless the message has none (the messages of
        // the combo protocols: "Empty since this is a 'combo' protocol")
        const Message &body = refl->GetMessage(p, ext);
        const auto *bd = body.GetDescriptor();
        if (bd->field_count() > 0 || bd->extension_range_count() > 0) {
            std::vector<const google::protobuf::FieldDescriptor *> set;
            body.GetReflection()->ListFields(body, &set);
            QVERIFY2(!set.empty(), qPrintable(QString::number(id)));
        }
    }
}

void TestCompatFixtures::emulationExtensionsAreLinked()
{
    const auto *pool = google::protobuf::DescriptorPool::generated_pool();
    QVERIFY(pool->FindExtensionByNumber(
        OstProto::EncapEmulation::descriptor(),
        OstEmul::vlan.number()));
    QVERIFY(pool->FindExtensionByNumber(OstProto::DeviceGroup::descriptor(),
                                        OstEmul::ip4.number()));
    QVERIFY(pool->FindExtensionByNumber(OstProto::PortDeviceList::descriptor(),
                                        OstEmul::device.number()));
    QVERIFY(pool->FindExtensionByNumber(
        OstProto::PortNeighborList::descriptor(),
        OstEmul::device_neighbor.number()));

    // and the device group of the session carries them
    const OstProto::SessionContent session = compatSession();
    const OstProto::DeviceGroup &dg =
        session.port_groups(0).ports(0).device_groups(0);
    QVERIFY(dg.encap().HasExtension(OstEmul::vlan));
    QVERIFY(dg.HasExtension(OstEmul::mac));
    QVERIFY(dg.HasExtension(OstEmul::ip4));
    QVERIFY(dg.HasExtension(OstEmul::ip6));
}

void TestCompatFixtures::everyServiceMethodHasFixture()
{
    QCOMPARE(service()->method_count(), 28);

    QStringList expected = rpcFixtures().keys();
    QStringList found;
    const QDir rpc(QStringLiteral(OST_COMPAT_DIR "/rpc"));
    for (const QString &name : rpc.entryList(QDir::Files, QDir::Name))
        found << "rpc/" + name;
    expected.sort();
    QCOMPARE(found, expected);
}

void TestCompatFixtures::rpcFramesDecode_data()
{
    QTest::addColumn<int>("method");
    QTest::addColumn<bool>("request");

    for (int i = 0; i < service()->method_count(); i++)
        for (bool request : {true, false})
            QTest::newRow(qPrintable(QString::fromUtf8(service()->method(i)->name())
                                     + (request ? ".req" : ".resp")))
                << i << request;
}

void TestCompatFixtures::rpcFramesDecode()
{
    QFETCH(int, method);
    QFETCH(bool, request);
    const auto *m = service()->method(method);
    const QByteArray frame = readCompatFile(
        QStringLiteral("rpc/%1.%2").arg(QString::fromUtf8(m->name()),
                                        request ? "req" : "resp"));

    QVERIFY2(frame.size() >= PB_HDR_SIZE, "missing or short frame");
    const auto *p = reinterpret_cast<const uchar *>(frame.constData());
    QCOMPARE(int(qFromBigEndian<quint16>(p)),
             request ? PB_MSG_TYPE_REQUEST : PB_MSG_TYPE_RESPONSE);
    QCOMPARE(int(qFromBigEndian<quint16>(p + 2)), m->index());
    QCOMPARE(qFromBigEndian<quint32>(p + 4), quint32(frame.size() - PB_HDR_SIZE));

    auto parsed = newMessage(request ? m->input_type() : m->output_type());
    QVERIFY(parsed->ParseFromArray(frame.constData() + PB_HDR_SIZE,
                                   frame.size() - PB_HDR_SIZE));
    QVERIFY(parsed->IsInitialized());
    QVERIFY(MessageDifferencer::Equals(*parsed, *expectedBody(m, request)));
}

void TestCompatFixtures::rpcFramesReencodeIdentical_data()
{
    rpcFramesDecode_data();
}

void TestCompatFixtures::rpcFramesReencodeIdentical()
{
    QFETCH(int, method);
    QFETCH(bool, request);
    const auto *m = service()->method(method);
    const QByteArray expected = readCompatFile(
        QStringLiteral("rpc/%1.%2").arg(QString::fromUtf8(m->name()),
                                        request ? "req" : "resp"));

    QVERIFY(!expected.isEmpty());
    const QByteArray actual =
        rpcFrame(request ? PB_MSG_TYPE_REQUEST : PB_MSG_TYPE_RESPONSE,
                 quint16(m->index()),
                 QByteArray::fromStdString(
                     expectedBody(m, request)->SerializeAsString()));
    QVERIFY2(actual == expected, "different bytes");
}

void TestCompatFixtures::notifyAndErrorFrames()
{
    const QByteArray notify = readCompatFile("rpc/notify.frame");
    QVERIFY(notify.size() >= PB_HDR_SIZE);
    const auto *p = reinterpret_cast<const uchar *>(notify.constData());
    QCOMPARE(int(qFromBigEndian<quint16>(p)), PB_MSG_TYPE_NOTIFY);
    QCOMPARE(int(qFromBigEndian<quint16>(p + 2)), int(OstProto::portConfigChanged));
    QCOMPARE(qFromBigEndian<quint32>(p + 4), quint32(notify.size() - PB_HDR_SIZE));

    OstProto::Notification parsed, expected;
    QVERIFY(parsed.ParseFromArray(notify.constData() + PB_HDR_SIZE,
                                  notify.size() - PB_HDR_SIZE));
    fillMessage(&expected);
    QVERIFY(expected.has_port_id_list());
    QVERIFY(MessageDifferencer::Equals(parsed, expected));
    QVERIFY2(notify == notifyFrame(), "notify.frame: different bytes");

    const QByteArray error = readCompatFile("rpc/error.frame");
    QVERIFY(error.size() >= PB_HDR_SIZE);
    p = reinterpret_cast<const uchar *>(error.constData());
    QCOMPARE(int(qFromBigEndian<quint16>(p)), PB_MSG_TYPE_ERROR);
    QCOMPARE(int(qFromBigEndian<quint16>(p + 2)), 0);
    QCOMPARE(qFromBigEndian<quint32>(p + 4), quint32(error.size() - PB_HDR_SIZE));
    QCOMPARE(QString::fromUtf8(error.mid(PB_HDR_SIZE)), QString("compat error"));
}

// A field the fixtures do not have must not be required: a 1.3.0 peer does not
// send it, and the old fixtures must still parse
void TestCompatFixtures::fieldsAfterFixturesAreOptional()
{
    const auto fields = compatFieldsAfterFixtures();
    QVERIFY(!fields.empty());
    const auto *pool = google::protobuf::DescriptorPool::generated_pool();
    for (const std::string &name : fields) {
        const auto *f = pool->FindFieldByName(name);
        QVERIFY2(f, name.c_str());
        QVERIFY2(!f->is_required() && !f->is_repeated() && f->has_presence(),
                 name.c_str());
    }
}

QTEST_GUILESS_MAIN(TestCompatFixtures)
#include "tst_compatfixtures.moc"
