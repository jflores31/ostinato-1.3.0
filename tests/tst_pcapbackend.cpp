/*
Copyright (C) 2010-2016 Srivats P.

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

// drone's pcap engine (server/pcapbackend.cpp) on a BenchPort, with no adapter,
// and the counters of its TX threads. The real PcapTxThread is tested on Linux
// only, on a pcap_open_dead() handle: every send fails, with no network and no
// permissions

#include "benchport.h"
#include "framevalueattrib.h"
#include "mac.pb.h"
#include "pcapbackend.h"
#include "pcaptxstats.h"
#include "protocolmanager.h"
#include "statstuple.h"
#include "streambase.h"
#include "version.h"

#ifdef Q_OS_LINUX
#include "pcaptransmitter.h"
#include "pcaptxthread.h"
#endif

#include <QElapsedTimer>
#include <QTest>
#include <QThread>

#include <chrono>
#include <memory>
#include <optional>

extern ProtocolManager *OstProtocolManager;

namespace {

// 'packets' packets, each of its own length from 64 bytes, so that each one is
// appended to the packet list
void addStream(BenchPort &port, int packets = 100, int minLength = 64)
{
    OstProto::Stream proto;
    proto.mutable_core()->set_is_enabled(true);
    if (packets > 1) {
        proto.mutable_core()->set_len_mode(OstProto::StreamCore::e_fl_inc);
        proto.mutable_core()->set_frame_len_min(quint32(minLength));
        proto.mutable_core()->set_frame_len_max(
            quint32(minLength + packets - 1));
    } else {
        proto.mutable_core()->set_frame_len(quint32(minLength));
    }
    proto.mutable_control()->set_num_packets(quint32(packets));
    auto *stream = new StreamBase(port.id());
    stream->protoDataCopyFrom(proto);
    stream->setId(quint32(port.streamCount() + 1));
    port.addStream(stream);
    port.setDirty();
}

// A stream whose destination MAC has to be resolved, with no device to do it
void addUnresolvedStream(BenchPort &port)
{
    OstProto::Stream proto;
    proto.mutable_core()->set_is_enabled(true);
    auto *protocol = proto.add_protocol();
    protocol->mutable_protocol_id()->set_id(
        OstProto::Protocol::kMacFieldNumber);
    // Its source MAC is fixed; the destination one is resolved by default
    protocol->MutableExtension(OstProto::mac)->set_src_mac_mode(
        OstProto::Mac::e_mm_fixed);
    protocol->MutableExtension(OstProto::mac)->set_src_mac(1);
    auto *stream = new StreamBase(port.id());
    stream->protoDataCopyFrom(proto);
    stream->setId(1);
    port.addStream(stream);
    port.setDirty();
}

void setInterleaved(BenchPort &port)
{
    OstProto::Port config;
    config.set_transmit_mode(OstProto::kInterleavedTransmit);
    port.modify(config);
}

// A stream of fixed length sent at 'rate' packets per second, or, with
// 'burstSize', in 'numBursts' bursts of it, 'rate' of them per second
void addRateStream(BenchPort &port, double rate, int frameLen = 64,
                   std::optional<quint32> burstSize = {},
                   quint32 numBursts = 1)
{
    OstProto::Stream proto;
    proto.mutable_core()->set_is_enabled(true);
    proto.mutable_core()->set_frame_len(quint32(frameLen));
    OstProto::StreamControl *control = proto.mutable_control();
    control->set_num_packets(1);
    if (burstSize) {
        control->set_unit(OstProto::StreamControl::e_su_bursts);
        control->set_bursts_per_sec(rate);
        control->set_packets_per_burst(*burstSize);
        control->set_num_bursts(numBursts);
    } else {
        control->set_packets_per_sec(rate);
    }
    auto *stream = new StreamBase(port.id());
    stream->protoDataCopyFrom(proto);
    stream->setId(quint32(port.streamCount() + 1));
    port.addStream(stream);
    port.setDirty();
}

// A stream whose frames take, in turn, the lengths of a list of 4 byte ones:
// none has data to send. The payload makes it of variable size, as drone sees
// it in both transmit modes
void addEmptyVariableStream(BenchPort &port)
{
    OstProto::Stream proto;
    proto.mutable_core()->set_is_enabled(true);
    proto.mutable_core()->set_len_mode(OstProto::StreamCore::e_fl_list);
    auto *entry = proto.mutable_core()->add_length_list();
    entry->set_length(4);
    entry->set_weight(2);
    proto.add_protocol()->mutable_protocol_id()->set_id(
        OstProto::Protocol::kPayloadFieldNumber);
    proto.mutable_control()->set_unit(OstProto::StreamControl::e_su_bursts);
    proto.mutable_control()->set_packets_per_burst(20'000'000);
    proto.mutable_control()->set_num_bursts(1);
    proto.mutable_control()->set_bursts_per_sec(0);
    auto *stream = new StreamBase(port.id());
    stream->protoDataCopyFrom(proto);
    stream->setId(quint32(port.streamCount() + 1));
    port.addStream(stream);
    port.setDirty();
}

// A stream with that core is not sent: prepare() fails naming 'reason', with
// a list already built too, and nothing is started
void expectRefused(const OstProto::StreamCore &core, const QString &reason)
{
    OstProto::Stream proto;
    *proto.mutable_core() = core;
    BenchPort port;
    auto *stream = new StreamBase(port.id());
    stream->protoDataCopyFrom(proto);
    stream->setId(7);
    port.addStream(stream);
    port.setDirty();
    PcapBackend backend(&port);

    for (int i = 0; i < 2; i++) {
        const BackendResult result = backend.prepare();
        QVERIFY(!result.ok);
        QVERIFY2(result.error.startsWith("stream 7: "),
                 qPrintable(result.error));
        QVERIFY2(result.error.contains(reason), qPrintable(result.error));
        QCOMPARE(backend.state(), JobState::Failed);
        QCOMPARE(port.appendedPackets(), quint64(0));
        QVERIFY(port.isDirty());
        QVERIFY(!backend.start().ok);
    }

    // What the build RPC does, without asking the backend
    port.updatePacketList();
    QVERIFY(!backend.prepare().ok);
    QVERIFY(!backend.start().ok);
    QCOMPARE(port.startCalls(), 0);

    // A disabled stream is not sent: it does not count
    stream->setEnabled(false);
    port.setDirty();
    QVERIFY(backend.prepare().ok);
}

} // namespace

class TestPcapBackend : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase() { OstProtocolManager = new ProtocolManager(); }

    void errorTexts()
    {
        using E = FrameValueAttrib;
        QVERIFY(packetListErrorText(0, 0).isEmpty());
        QCOMPARE(packetListErrorText(E::TooManyStepsError, 0),
                 "Error building packet buffers - the streams of the port "
                 "take too many steps to build (very different rates on many "
                 "streams, or frames of 4 bytes or less, which are not sent)");
        QCOMPARE(packetListErrorText(E::MemoryLimitError, 5 << 20),
                 "Error building packet buffers - more than 5 MiB needed, the "
                 "packet list memory limit (PacketList/MaxMemory in drone.ini)");
        QCOMPARE(packetListErrorText(E::OutOfMemoryError, 0),
                 "Error building packet buffers - out of buffer memory");
        QCOMPARE(packetListErrorText(E::UnresolvedSrcMacError
                                         | E::UnresolvedDstMacError, 0),
                 "Source mac resolve failed for one or more streams - Device "
                 "matching stream's source IP not found");
        QCOMPARE(packetListErrorText(E::UnresolvedDstMacError, 0),
                 "Destination mac resolve failed for one or more streams - "
                 "possible ARP/ND failure");
    }

    void prepareStartStopReachesCompleted()
    {
        QList<JobState> seen; // first: the hook runs while backend is destroyed
        BenchPort port;
        port.keepTransmitting(true);
        addStream(port);
        PcapBackend backend(&port);
        port.hook = [&]() { seen << backend.state(); };

        QCOMPARE(backend.state(), JobState::Draft);
        QVERIFY(backend.prepare().ok);
        QCOMPARE(backend.state(), JobState::Preparing);
        QVERIFY(backend.start().ok);
        QCOMPARE(backend.state(), JobState::Running);
        QVERIFY(backend.stop().ok);
        QCOMPARE(backend.state(), JobState::Completed);
        QCOMPARE(seen,
                 (QList<JobState>{JobState::Preparing, JobState::Stopping}));

        // A second job starts from the beginning
        QVERIFY(backend.prepare().ok);
        QCOMPARE(backend.state(), JobState::Preparing);
        QVERIFY(backend.start().ok);
        QCOMPARE(backend.state(), JobState::Running);
        QVERIFY(!backend.prepare().ok); // not while it runs
        QCOMPARE(backend.state(), JobState::Running);
        QCOMPARE(port.startCalls(), 2);
    }

    void stopIsIdempotentAndCountersFinal()
    {
        BenchPort port;
        port.keepTransmitting(true);
        addStream(port);
        PcapBackend backend(&port);

        QVERIFY(backend.stop().ok); // nothing to stop
        QCOMPARE(backend.state(), JobState::Draft);
        QCOMPARE(port.stopCalls(), 0);

        QVERIFY(backend.prepare().ok);
        QVERIFY(backend.start().ok);
        QVERIFY(backend.stop().ok);
        QVERIFY(backend.stop().ok);
        QCOMPARE(backend.state(), JobState::Completed);
        QCOMPARE(port.stopCalls(), 1);

        const BackendStats stats = backend.snapshot();
        QCOMPARE(stats.txAttempts, quint64(100));
        QCOMPARE(stats.txAttempts, stats.txPkts + stats.txFailures);
        QCOMPARE(stats.source, "software");
        QCOMPARE(stats.timestampSource, "software");
    }

    void sendFailuresAreCounted()
    {
        BenchPort port;
        port.failSendsFrom(50);
        addStream(port);
        PcapBackend backend(&port);

        QVERIFY(backend.prepare().ok);
        QVERIFY(backend.start().ok);

        BackendStats stats = backend.snapshot();
        QCOMPARE(stats.txAttempts, quint64(100));
        QCOMPARE(stats.txPkts, quint64(50));
        QCOMPARE(stats.txFailures, quint64(50));

        port.resetStats();
        stats = backend.snapshot();
        QCOMPARE(stats.txAttempts, quint64(0));
        QCOMPARE(stats.txFailures, quint64(0));
    }

    void memoryLimitFailsPrepare()
    {
        BenchPort port;
        port.setPacketListMemoryLimit(100);
        addStream(port);
        PcapBackend backend(&port);
        const QString cause = packetListErrorText(
            FrameValueAttrib::MemoryLimitError, 100);

        for (int i = 0; i < 2; i++) {
            const BackendResult result = backend.prepare();
            QVERIFY(!result.ok);
            QVERIFY(!result.error.isEmpty());
            QCOMPARE(result.error, cause);
            QCOMPARE(backend.state(), JobState::Failed);
            QVERIFY(port.isDirty());
            QVERIFY(!backend.start().ok);
            QCOMPARE(port.startCalls(), 0);
        }

        port.setPacketListMemoryLimit(1 << 20);
        QVERIFY(backend.prepare().ok);
        QVERIFY(backend.start().ok);
        QCOMPARE(port.startCalls(), 1);
    }

    void emptyBurstsDoNotStall_data()
    {
        QTest::addColumn<bool>("bursts");
        QTest::newRow("bursts of no packet") << true;
        QTest::newRow("frames of 4 bytes") << false;
    }

    // A stream that sends nothing takes no part in the schedule: its 10^6 per
    // second would be 10^15 steps to the only packet of the other one
    void emptyBurstsDoNotStall()
    {
        QFETCH(bool, bursts);
        BenchPort port;
        setInterleaved(port);
        if (bursts)
            addRateStream(port, 1e6, 64, 0);
        else
            addRateStream(port, 1e6, 4);
        addRateStream(port, 1e-9);
        PcapBackend backend(&port);

        const BackendResult result = backend.prepare();
        QVERIFY2(result.ok, qPrintable(result.error));
        QCOMPARE(port.appendedPackets(), quint64(1));
    }

    void hugeTurnStopsAtTheMemoryLimit()
    {
        BenchPort port;
        setInterleaved(port);
        port.setPacketListMemoryLimit(1 << 20);
        addRateStream(port, 1e6);
        addRateStream(port, 1e-3); // 10^9 packets of the other in a turn
        PcapBackend backend(&port);

        QElapsedTimer timer;
        timer.start();
        const BackendResult result = backend.prepare();
        QVERIFY(!result.ok);
        QCOMPARE(result.error, packetListErrorText(
                     FrameValueAttrib::MemoryLimitError, 1 << 20));
        QCOMPARE(port.appendedPackets(), quint64(0));
        QVERIFY(port.isDirty());
        QVERIFY2(timer.elapsed() < 2000,
                 qPrintable(QString::number(timer.elapsed())));
    }

    // Frames with no data are not sent, so the memory limit does not stop them
    void emptyFixedFramesEndAtOnce()
    {
        BenchPort port;
        addRateStream(port, 0, 4, 4294967295u, 4294967295u);
        PcapBackend backend(&port);

        QElapsedTimer timer;
        timer.start();
        const BackendResult result = backend.prepare();
        QVERIFY2(result.ok, qPrintable(result.error));
        QCOMPARE(port.appendedPackets(), quint64(0));
        QVERIFY2(timer.elapsed() < 1000,
                 qPrintable(QString::number(timer.elapsed())));
    }

    void tooManyStepsRefusedAtOnce_data()
    {
        QTest::addColumn<int>("streams");
        QTest::addColumn<double>("slow");
        QTest::newRow("20000 streams") << 20000 << 0.1;
        QTest::newRow("10^15 steps") << 2 << 1e-9;
    }

    void tooManyStepsRefusedAtOnce()
    {
        QFETCH(int, streams);
        QFETCH(double, slow);
        BenchPort port;
        setInterleaved(port);
        addRateStream(port, 1e6);
        for (int i = 2; i < streams; i++)
            addRateStream(port, 1);
        addRateStream(port, slow);
        PcapBackend backend(&port);

        QElapsedTimer timer;
        timer.start();
        const BackendResult result = backend.prepare();
        QVERIFY(!result.ok);
        QCOMPARE(result.error, packetListErrorText(
                     FrameValueAttrib::TooManyStepsError, 0));
        QCOMPARE(port.appendedPackets(), quint64(0));
        QVERIFY(port.isDirty());
        QVERIFY2(timer.elapsed() < 5000,
                 qPrintable(QString::number(timer.elapsed())));
    }

    void emptyVariableFramesStop_data()
    {
        QTest::addColumn<bool>("interleaved");
        QTest::newRow("sequential") << false;
        QTest::newRow("interleaved") << true;
    }

    void emptyVariableFramesStop()
    {
        QFETCH(bool, interleaved);
        BenchPort port;
        if (interleaved)
            setInterleaved(port);
        addEmptyVariableStream(port);
        PcapBackend backend(&port);
        const QString cause = packetListErrorText(
            FrameValueAttrib::TooManyStepsError, 0);

        for (int i = 0; i < 2; i++) {
            const BackendResult result = backend.prepare();
            QVERIFY(!result.ok);
            QCOMPARE(result.error, cause);
            QCOMPARE(backend.state(), JobState::Failed);
            QCOMPARE(port.appendedPackets(), quint64(0));
            QVERIFY(port.isDirty());
            QVERIFY(!backend.start().ok);
        }
        QCOMPARE(port.startCalls(), 0);
    }

    void prepareRefusesABadLengthList()
    {
        OstProto::StreamCore core;
        core.set_is_enabled(true);
        core.set_len_mode(OstProto::StreamCore::e_fl_list);
        core.add_length_list()->set_length(64);
        core.mutable_length_list(0)->set_weight(0);
        expectRefused(core, "weight");
    }

    void prepareRefusesAnUnknownAlgorithm()
    {
        OstProto::StreamCore core;
        core.set_is_enabled(true);
        core.set_random_seed(1);
        core.set_random_algorithm(2);
        expectRefused(core, "algorithm");
    }

    void unresolvedMacIsAWarning()
    {
        BenchPort port;
        addUnresolvedStream(port);
        PcapBackend backend(&port);

        const BackendResult result = backend.prepare();
        QVERIFY(result.ok);
        QCOMPARE(result.warning, packetListErrorText(
                     FrameValueAttrib::UnresolvedDstMacError, 0));
        QVERIFY(!result.warning.isEmpty());
        QVERIFY(backend.start().ok);
        QCOMPARE(port.startCalls(), 1);
    }

    void startNeedsPrepare()
    {
        BenchPort port;
        addStream(port);
        PcapBackend backend(&port);

        QVERIFY(!backend.start().ok);
        QVERIFY(backend.prepare().ok);
        port.setDirty();
        QVERIFY(!backend.start().ok);
        QCOMPARE(port.startCalls(), 0);
    }

    void finishedPortIsReportedAsCompleted()
    {
        BenchPort port;
        port.keepTransmitting(true);
        addStream(port);
        PcapBackend backend(&port);
        const PcapBackend &reader = backend;

        QVERIFY(backend.prepare().ok);
        QVERIFY(backend.start().ok);
        QCOMPARE(reader.state(), JobState::Running);
        port.finishTransmit();
        QCOMPARE(reader.state(), JobState::Completed);
        QVERIFY(backend.stop().ok); // only records it
        QCOMPARE(port.stopCalls(), 0);
        QCOMPARE(reader.state(), JobState::Completed);
    }

    void stateFromTwoReaders()
    {
        BenchPort port;
        port.keepTransmitting(true);
        addStream(port);
        PcapBackend backend(&port);
        QVERIFY(backend.prepare().ok);
        QVERIFY(backend.start().ok);

        QReadWriteLock lock;
        std::atomic<int> reading{0};
        std::atomic<bool> wrong{false};
        const PcapBackend &reader = backend;
        const auto read = [&]() {
            bool completed = false;
            for (int i = 0; i < 1000000 && !completed; i++) {
                QReadLocker locker(&lock);
                completed = reader.state() == JobState::Completed;
                if ((!completed && reader.state() != JobState::Running
                            && reader.state() != JobState::Completed)
                        || reader.snapshot().txAttempts != 100)
                    wrong = true;
                if (i == 0)
                    reading++;
                if (!completed)
                    QThread::yieldCurrentThread();
            }
            if (!completed)
                wrong = true;
        };
        std::unique_ptr<QThread> first(QThread::create(read));
        std::unique_ptr<QThread> second(QThread::create(read));
        first->start();
        second->start();
        while (reading < 2)
            QThread::yieldCurrentThread();
        port.finishTransmit();
        first->wait();
        second->wait();
        QVERIFY(!wrong);
    }

    void destroyWhileRunningStops()
    {
        BenchPort port;
        port.keepTransmitting(true);
        addStream(port);
        {
            PcapBackend backend(&port);
            QVERIFY(backend.prepare().ok);
            QVERIFY(backend.start().ok);
        }
        QCOMPARE(port.stopCalls(), 1);
        QVERIFY(!port.isTransmitOn());
        QCOMPARE(port.streamCount(), 1);
    }

    void capabilitiesFromPort()
    {
        BenchPort port;
        PcapBackend backend(&port);
        const EngineCapabilities caps = backend.capabilities();

        QCOMPARE(caps.engineId, "pcap");
        QCOMPARE(caps.engineVersion, QString(version));
        QCOMPARE(caps.minFrameBytes, 5);
        QCOMPARE(caps.maxFrameBytes, 16388);
        QCOMPARE(caps.lengthModes, pcapCapabilities().lengthModes);
        QCOMPARE(caps.fieldModifiers, pcapCapabilities().fieldModifiers);
        QCOMPARE(caps.features, pcapCapabilities().features);
        QVERIFY(caps.lengthModes.contains("list"));
    }

    void validateReportsFrameAboveMax()
    {
        BenchPort port;
        addStream(port, 1, 16389);
        PcapBackend backend(&port);

        const QList<ValidationIssue> issues = backend.validate();
        QCOMPARE(issues.size(), 1);
        QCOMPARE(issues.at(0).code, "out_of_range");
        QVERIFY(backend.prepare().ok);
    }

    void samplerCopiesCounters()
    {
        StatsTuple counters;
        counters.pkts = 1;
        counters.bytes = 2;
        counters.attempts = 3;
        counters.failures = 4;
        AbstractPort::PortStats port{};
        PcapTxStats sampler;
        sampler.setTxThreadStats(&counters);
        sampler.setPortStats(&port);

        sampler.sample();
        QCOMPARE(port.txAttempts, quint64(3));
        QCOMPARE(port.txFailures, quint64(4));
        QCOMPARE(port.txPkts, quint64(0)); // tx_pkts has another source

        sampler.useExternalStats(&port);
        sampler.sample();
        QCOMPARE(port.txPkts, quint64(1));
        QCOMPARE(port.txBytes, quint64(2));
        QCOMPARE(port.txAttempts, quint64(3));
        QCOMPARE(port.txFailures, quint64(4));
    }

#ifdef Q_OS_LINUX
    void realThreadCountsFailures()
    {
        pcap_t *dead = pcap_open_dead(DLT_EN10MB, 65535);
        QVERIFY(dead);
        AbstractPort::PortStats stats{};
        {
            PcapTransmitter tx("ost-no-such-device", &stats);
            tx.setHandle(dead);
            tx.useExternalStats(&stats);
            fillList(tx, false);
            tx.start();
            QTRY_VERIFY(!tx.isRunning());
            QCOMPARE(stats.txAttempts, quint64(100));
            QCOMPARE(stats.txFailures, quint64(100));
            QCOMPARE(stats.txPkts, quint64(0));
        }
        pcap_close(dead);
    }

    void realThreadIsStoppedWhenDestroyed()
    {
        pcap_t *dead = pcap_open_dead(DLT_EN10MB, 65535);
        QVERIFY(dead);
        AbstractPort::PortStats stats{};
        {
            PcapTransmitter tx("ost-no-such-device", &stats);
            tx.setHandle(dead);
            fillList(tx, true);
            tx.start();
            QVERIFY(tx.isRunning());
        }
        QVERIFY(stats.txAttempts > 0); // the last sample of the TX thread
        pcap_close(dead);
    }

    // After the last packet the thread waits its gap and no longer looks at the
    // stop: the next transmit must not find it set, or it ends at one packet
    void realThreadStoppedInItsLastGapStartsAgain()
    {
        pcap_t *dead = pcap_open_dead(DLT_EN10MB, 65535);
        QVERIFY(dead);
        AbstractPort::PortStats stats{};
        {
            PcapTransmitter tx("ost-no-such-device", &stats);
            tx.setHandle(dead);
            const uchar packet[64] = {};
            tx.loopNextPacketSet(2, 1, 0, 300000000); // 2 packets, then 300 ms
            tx.appendToPacketList(0, 0, packet, sizeof(packet));
            tx.appendToPacketList(0, 0, packet, sizeof(packet));
            tx.setPacketListLoopMode(false, 0, 0);
            tx.setPacketListTtagMarkers({}, 0);
            tx.start();
            QTest::qWait(100);
            tx.stop();
            QCOMPARE(stats.txAttempts, quint64(2));

            tx.start();
            QTRY_VERIFY(!tx.isRunning());
            QCOMPARE(stats.txAttempts, quint64(4));
        }
        pcap_close(dead);
    }

    // A list with sequence numbers: the failed sends are counted, no number
    // is used up and the list is left as it was built
    void realThreadWithSequenceKeepsItsList()
    {
        pcap_t *dead = pcap_open_dead(DLT_EN10MB, 65535);
        QVERIFY(dead);
        StatsTuple stats{};
        {
            PcapTxThread tx("ost-no-such-device");
            tx.setHandle(dead);
            tx.setStats(&stats, nullptr);
            // 64 bytes: payload and the trailer of a stream with sequence
            // numbers (common/sign.h)
            uchar packet[64] = {};
            const uchar trailer[] = {0x00, 0, 0, 0, 0, 0x86, 0x00, 0x24,
                0x00, 0x00, 0x07, 0x61, 0x00, 0x22, 0x1d, 0x10, 0xc0, 0xda};
            memcpy(packet + sizeof(packet) - sizeof(trailer), trailer,
                   sizeof(trailer));
            tx.loopNextPacketSet(100, 1, 0, 0);
            for (int i = 0; i < 100; i++)
                QVERIFY(tx.appendToPacketList(0, i * 1000, packet,
                                              sizeof(packet)));
            tx.setPacketListLoopMode(false, 0, 0);
            tx.setPacketListTtagMarkers({}, 0);
            QVERIFY(!tx.sequence_.isEmpty());

            const pcap_send_queue *queue =
                tx.packetSequenceList_.at(0)->sendQueue_;
            const QByteArray built(queue->buffer, int(queue->len));
            tx.start();
            QTRY_VERIFY(!tx.isRunning());
            tx.wait();

            QCOMPARE(quint64(stats.attempts), quint64(100));
            QCOMPARE(quint64(stats.failures), quint64(100));
            QCOMPARE(quint64(stats.pkts), quint64(0));
            QCOMPARE(QByteArray(queue->buffer, int(queue->len)), built);

            // The copy in the list, sent once more: it is numbered, and no
            // failed send has used up a number
            uchar *first = reinterpret_cast<uchar*>(queue->buffer)
                + sizeof(pcap_pkthdr);
            quint32 seq = 99;
            quint8 job = 0;
            uint guid = 0;
            sendTxPacket([&](const uchar *p, int l) {
                SignProtocol::packetSequence(p, l, &guid, &seq, &job);
                return 0;
            }, first, int(sizeof(packet)), false, 0, &tx.sequence_);
            QCOMPARE(guid, 7u);
            QCOMPARE(seq, quint32(0));
        }
        pcap_close(dead);
    }

    void udelayWaits()
    {
        for (const unsigned long usec : {1UL, 2000UL}) {
            const auto start = std::chrono::steady_clock::now();
            PcapTxThread::udelay(usec);
            QVERIFY(std::chrono::steady_clock::now() - start
                    >= std::chrono::microseconds(usec));
        }
    }

    void windowsOfTheLastRun()
    {
        pcap_t *dead = pcap_open_dead(DLT_EN10MB, 65535);
        QVERIFY(dead);
        AbstractPort::PortStats stats{};
        {
            PcapTransmitter tx("ost-no-such-device", &stats);
            tx.setHandle(dead);
            fillList(tx, true);
            tx.start();
            QTest::qWait(1200);
            tx.stop();
            const TxWindowStats windows = tx.txWindows();
            QVERIFY(windows.count >= 1);
            // Every send fails on this handle
            QCOMPARE(windows.minPps, 0.0);
            QCOMPARE(windows.maxPps, 0.0);

            tx.clearPacketList();
            fillList(tx, false);
            tx.start();
            QTRY_VERIFY(!tx.isRunning());
            QCOMPARE(tx.txWindows().count, quint32(0));
        }
        pcap_close(dead);
    }

private:
    // 100 packets; in a loop, with 1 ms between the passes
    static void fillList(PcapTransmitter &tx, bool loop)
    {
        // 64 bytes keep the records of the queue aligned: with others, UBSan
        // reports the misaligned headers that the queue of libpcap has
        const uchar packet[64] = {};
        tx.loopNextPacketSet(100, 1, 0, 0);
        for (int i = 0; i < 100; i++)
            tx.appendToPacketList(0, i * 1000, packet, sizeof(packet));
        tx.setPacketListLoopMode(loop, 0, 1000000);
        tx.setPacketListTtagMarkers({}, 0);
    }
#endif
};

QTEST_GUILESS_MAIN(TestPcapBackend)

#include "tst_pcapbackend.moc"
