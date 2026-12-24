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

#include "moongen.h"

#include "settings.h"
#include "streambase.h"

#include <QByteArrayList>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QMutex>

#include <algorithm>
#include <cmath>

namespace {

constexpr int kMaxStreams = 1000;
constexpr int kMaxInterleavedStreams = 64;      // each one takes a core
constexpr quint64 kMaxPackets = quint64(1) << 53;   // exact in a Lua number

// The shortest text of a rate; 0, and what drone takes for it, is top speed
QByteArray rateText(double rate)
{
    return QByteArray::number(std::isfinite(rate) && rate > 0 ? rate : 0.0,
                              'g', QLocale::FloatingPointShortest);
}

} // namespace

EngineCapabilities moonGenCapabilities()
{
    EngineCapabilities caps;
    caps.engineId = "moongen";
    caps.engineVersion = "unknown";
    caps.platforms = {"linux-x86_64"};
    caps.tx = caps.statelessStreams = true;
    caps.hardwareTimestamps = "none";
    caps.rateUnits = {"pps", "bursts_per_sec"};
    caps.transmitModes = {"sequential", "interleaved"};
    caps.lengthModes = {"fixed"};
    caps.signatures = {"guid"};
    caps.protocols = registeredProtocols();
    caps.minFrameBytes = 64;
    caps.maxFrameBytes = 1518;      // libmoon's buffers are of 2048
    caps.timestampSource = "none";
    return caps;
}

QByteArray moonGenScript(const QByteArray &luaTemplate, int device,
                         const QList<const StreamBase*> &streams,
                         OstProto::TransmitMode mode, QString *problem,
                         QString *code)
{
    problem->clear();
    code->clear();
    const auto refuse = [problem, code](const char *why, const QString &text) {
        *code = why;
        *problem = text;
        return QByteArray();
    };

    const auto enabled = std::count_if(streams.begin(), streams.end(),
        [](const StreamBase *stream) { return stream->isEnabled(); });
    if (enabled > kMaxStreams)
        return refuse("out_of_range", QStringLiteral("more than %1 streams")
                                          .arg(kMaxStreams));

    const bool interleaved = mode == OstProto::kInterleavedTransmit;
    bool loop = false;
    const QList<const StreamBase*> sent = streamsToSend(streams, mode, &loop);
    if (interleaved && sent.size() > kMaxInterleavedStreams)
        return refuse("out_of_range", QStringLiteral("more than %1 streams in "
            "interleaved mode, where each one takes a core")
            .arg(kMaxInterleavedStreams));

    QByteArray frame(kMaxDronePktSize, 0);
    QByteArrayList rows;
    for (const StreamBase *stream : sent) {
        const bool bursts = stream->sendUnit() == StreamBase::e_su_bursts;
        const QString at = QStringLiteral("stream %1: ").arg(stream->id());
        if (bursts && interleaved)
            return refuse("unsupported_feature",
                at + "MoonGen cannot send bursts in interleaved mode");
        if (stream->frameVariableCount() > 1 || stream->isFrameVariable())
            return refuse("unsupported_feature",
                at + "MoonGen sends the same frame again and again: modifiers, "
                     "addresses that change, random payloads and user scripts "
                     "that vary cannot be sent");
        if (stream->frameCount() > kMaxPackets)
            return refuse("out_of_range", at + "more than 2^53 packets");

        const int length = stream->frameValue(
            reinterpret_cast<uchar*>(frame.data()), int(frame.size()), 0);
        const quint32 count = bursts ? stream->numBursts()
                                     : stream->numPackets();
        rows.append("\t{ burst = "
            + QByteArray::number(bursts ? stream->burstSize() : 1u)
            + ", rate = "
            + rateText(bursts ? stream->burstRate() : stream->packetRate())
            // interleaved streams go on until Stop
            + ", bursts = " + QByteArray::number(interleaved ? 0u : count)
            + ", frame = \"" + frame.first(length).toHex() + "\" },");
    }
    if (rows.isEmpty())
        return {};

    // only numbers, booleans and hex go in: never a text of the user
    QByteArray script = luaTemplate;
    script.replace("@DEVICE@", QByteArray::number(device))
        .replace("@INTERLEAVED@", interleaved ? "true" : "false")
        .replace("@LOOP@", loop ? "true" : "false")
        .replace("@STREAMS@", rows.join('\n'));
    return script;
}

MoonGenBackend::MoonGenBackend(EnginePort *port,
                               const MoonGenSettings &settings, int device)
    : ScriptBackend(port), settings_(settings), device_(device)
{
}

EngineCapabilities MoonGenBackend::capabilities() const
{
    return moonGenCapabilities();
}

BackendResult MoonGenBackend::start()
{
    // the script of the last start() of any of these ports: its const methods
    // are safe without the lock of that port
    static QMutex mutex;
    static std::weak_ptr<EngineScript> last;
    const QMutexLocker lock(&mutex);
    const std::shared_ptr<EngineScript> other = last.lock();
    // alive, whatever it said: it still has the cards
    if (hasJob() && other && other != lastRun() && other->isAlive())
        return {false, "MoonGen: another port is transmitting, and only one "
                       "can", {}};
    const BackendResult result = ScriptBackend::start();
    if (result.ok && lastRun())
        last = lastRun();
    return result;
}

QByteArray MoonGenBackend::makeJob(const QList<const StreamBase*> &streams,
                                   OstProto::TransmitMode mode,
                                   QString *problem, QString *code) const
{
    QFile file(settings_.templatePath);
    const QByteArray luaTemplate =
        file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    if (luaTemplate.isEmpty()) {
        *problem = "MoonGen: the script template of drone cannot be read";
        *code = "engine_failed";
        return {};
    }
    return moonGenScript(luaTemplate, device_, streams, mode, problem, code);
}

// "MoonGen <script>". Dead, it sends nothing: no text for a run that broke
EngineScriptSpec MoonGenBackend::scriptSpec() const
{
    return {"MoonGen", settings_.path, kMoonGenPathKey, {}, {},
            "ost_moongen.lua", "OSTSTATS ", {}, settings_.silenceTimeoutMs,
            settings_.stopGraceMs,
            true};  // MoonGen itself sends: it must die with drone
}

QList<ScriptPort> createMoonGenPorts(const QSettings &settings,
                                     const QString &templatePath, int firstId,
                                     QString *problem)
{
    problem->clear();
    if (!settings.contains(kMoonGenPathKey)
            && !settings.contains(kMoonGenPortsKey))
        return {};

    const auto refuse = [problem](const char *why) {
        *problem = why;
        return QList<ScriptPort>();
    };
    const MoonGenSettings moongen{
        settings.value(kMoonGenPathKey).toString(), templatePath};
    const QFileInfo program(moongen.path);
    if (!program.isAbsolute() || !program.isFile())
        return refuse("Engines/MoonGen/Path is not the absolute path of a "
                      "file");
    if (!QFileInfo(templatePath).isFile())
        return refuse("the MoonGen script of drone is missing");
    const QList<int> numbers = enginePorts(settings, kMoonGenPortsKey);
    if (numbers.isEmpty())
        return refuse("Engines/MoonGen/Ports is not a list of different "
                      "numbers from 0 to 255");

    QList<ScriptPort> ports;
    for (int number : numbers) {
        auto *port = new EnginePort(firstId + int(ports.size()),
                                    QStringLiteral("moongen:%1").arg(number));
        ports.append({port, new MoonGenBackend(port, moongen, number)});
    }
    return ports;
}
