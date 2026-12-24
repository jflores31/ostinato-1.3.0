/*
Copyright (C) 2010-2012 Srivats P.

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

#include "portmanager.h"
#include <QRegularExpression>

#include "bsdport.h"
#include "engines/moongen.h"
#include "engines/trexstl.h"
#include "interfaceinfo.h"
#include "linuxport.h"
#include "packetlistmemory.h"
#include "pcapbackend.h"
#include "pcapport.h"
#include "portlistfilter.h"
#include "settings.h"
#include "turbo.h"
#include "winpcapport.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QHostAddress>
#include <QStringList>

#include <cstdio>

PortManager *PortManager::instance_ = NULL;

#if defined(Q_OS_WIN32)
#include <QUuid>
#include <ipHlpApi.h>

#define MyGetProcAddress(hDll, function) \
    hDll ? reinterpret_cast<decltype(&function)> (GetProcAddress(hDll, #function)) : NULL;
#endif

PortManager::PortManager()
{
    int i;
    pcap_if_t *device;
    AbstractPort::Accuracy txRateAccuracy;

    qDebug("PCAP Lib: %s", pcap_lib_version());
#ifdef Q_OS_WIN32
    qDebug("Service npf status %s\n", pcapServiceStatus(L"npf"));
    qDebug("Service npcap status %s\n", pcapServiceStatus(L"npcap"));
#endif

    qDebug("Retrieving the device list from the local machine\n"); 

#if defined(Q_OS_WIN32)
    WinPcapPort::fetchHostNetworkInfo();
#elif defined(Q_OS_LINUX)
    LinuxPort::fetchHostNetworkInfo();
#elif defined(Q_OS_BSD4)
    BsdPort::fetchHostNetworkInfo();
#endif

    txRateAccuracy = rateAccuracy();

    // Packet list memory limit, the same for each port
    bool limitSettingValid = true;
    const quint64 packetListLimit = packetListMemoryLimit(
            appSettings->value(kPacketListMaxMemoryKey),
            physicalMemoryBytes(), &limitSettingValid);
    if (!limitSettingValid)
        qWarning("PacketList/MaxMemory is not a whole number of MiB; "
                 "using the default");
    if (packetListLimit)
        qDebug("Packet list memory limit per port: %llu MiB",
               qulonglong(packetListLimit >> 20));
    else
        qDebug("Packet list memory limit per port: none");

    // What a drone that died left running
    jobStore_ = std::make_unique<JobStore>(
        QFileInfo(appSettings->fileName()).absolutePath() + "/jobs");
    interrupted_ = jobStore_->takeInterrupted();
    for (const InterruptedJob &job : std::as_const(interrupted_)) {
        if (job.program.isEmpty())
            fprintf(stderr, "drone ended while an engine was transmitting; "
                    "the record of it is damaged\n");
        else
            fprintf(stderr, "%s: drone ended while %s was transmitting (%s)\n",
                    qPrintable(job.port), qPrintable(job.program),
                    qPrintable(job.startedAt.toUTC().toString(Qt::ISODate)));
    }
    fflush(stderr);

    pcap_if_t *deviceList = GetPortList();

    for(device = deviceList, i = 0; device != NULL; device = device->next, i++)
    {
        AbstractPort *port = nullptr;
      
        qDebug("==========\n%d. %s", i, device->name);
        if (device->description)
            qDebug(" (%s)\n", device->description);

        if (!filterAcceptsPort(device->name, device->description))
        {
            qDebug("%s (%s) rejected by filter. Skipping!",
                    device->name, device->description);
            excluded_.append({QString::fromUtf8(device->name),
                              QString::fromUtf8(device->description),
                              "filtered"});
            i--;
            continue;
        }

#if defined(Q_OS_WIN32)
        port = new WinPcapPort(i, device->name, device->description);
#elif defined(Q_OS_LINUX)
        if (isTurboPort(device->name))
            port = createTurboPort(i, device->name);
        if (!port)
            port = new LinuxPort(i, device->name);
#elif defined(Q_OS_BSD4)
        port = new BsdPort(i, device->name);
#else
        port = new PcapPort(i, device->name);
#endif

        if (port && !port->isUsable())
        {
            qDebug("%s: unable to open %s. Skipping!", __FUNCTION__,
                    device->name);
            excluded_.append({QString::fromUtf8(device->name),
                              QString::fromUtf8(device->description),
                              "cannot_be_opened"});
            delete port;
            i--;
            continue;
        }

        const InterfaceInfo *intfInfo = port->interfaceInfo();
        if (intfInfo) {
            qDebug("Mac: %012llx", intfInfo->mac);
            foreach(Ip4Config ip, intfInfo->ip4)
                qDebug("Ip4: %s/%d gw: %s",
                        qPrintable(QHostAddress(ip.address).toString()),
                        ip.prefixLength,
                        qPrintable(QHostAddress(ip.gateway).toString()));
            foreach(Ip6Config ip, intfInfo->ip6)
                qDebug("Ip6: %s/%d gw: %s",
                        qPrintable(QHostAddress(ip.address.toArray()).toString()),
                        ip.prefixLength,
                        qPrintable(QHostAddress(ip.gateway.toArray()).toString()));
            qDebug("Speed: %g Mbps", intfInfo->speed);
            qDebug("Mtu: %u", intfInfo->mtu);
        }

        if (!port->setRateAccuracy(txRateAccuracy))
            qWarning("failed to set rateAccuracy (%d)", txRateAccuracy);
        port->setPacketListMemoryLimit(packetListLimit);

        portList_.append(port);
    }

    FreePortList(deviceList);

    foreach(AbstractPort *port, portList_) {
        port->init();
        backendList_.append(new PcapBackend(port));
    }

    // After the pcap ports, which keep their numbers, those of the external
    // engines
    const auto addEnginePorts = [this](const char *engine, auto create,
                                       const char *script) {
        QString problem;
        const QList<ScriptPort> ports = create(*appSettings,
            QCoreApplication::applicationDirPath() + script,
            int(portList_.size()), &problem);
        // not qWarning(): a Release drone without -d discards it
        if (!problem.isEmpty()) {
            fprintf(stderr, "No %s ports: %s\n", engine, qPrintable(problem));
            fflush(stderr);
            problems_.append(QStringLiteral("No %1 ports: %2")
                             .arg(engine, problem));
        }
        for (const ScriptPort &made : ports) {
            made.backend->setJobStore(jobStore_.get());
            made.port->init();
            portList_.append(made.port);
            backendList_.append(made.backend);
        }
    };
    addEnginePorts("TRex", createTrexPorts, "/engines/trex/ost_trex_run.py");
    addEnginePorts("MoonGen", createMoonGenPorts,
                   "/engines/moongen/ost_moongen.lua.in");

#if defined(Q_OS_WIN32)
    WinPcapPort::freeHostNetworkInfo();
#elif defined(Q_OS_LINUX)
    LinuxPort::freeHostNetworkInfo();
#elif defined(Q_OS_BSD4)
    BsdPort::freeHostNetworkInfo();
#endif

    return;
}

PortManager::~PortManager()
{
    // The backends first: each one stops the transmit of its port
    qDeleteAll(backendList_);
    backendList_.clear();

    while (!portList_.isEmpty())
        delete portList_.takeFirst();
}

PortManager* PortManager::instance()
{
    if (!instance_)
        instance_ = new PortManager;

    return instance_;       
}

pcap_if_t* PortManager::GetPortList()
{
    pcap_if_t *deviceList = NULL;
    char errbuf[PCAP_ERRBUF_SIZE];

    if (pcap_findalldevs(&deviceList, errbuf) == -1) {
        // not qDebug(): drone has no ports and nothing else would say why
        fprintf(stderr, "Error in pcap_findalldevs: %s\n", errbuf);
        fflush(stderr);
        problems_.append(QStringLiteral("Error in pcap_findalldevs: %1")
                         .arg(QString::fromLocal8Bit(errbuf)));
    }

#if defined(Q_OS_WIN32)
    // Use windows' connection name as the description for a better UX
    ipHlpApi_ = LoadLibrary(TEXT("ipHlpApi.dll"));
    auto guid2Luid = MyGetProcAddress(ipHlpApi_, ConvertInterfaceGuidToLuid);
    auto luid2Alias = MyGetProcAddress(ipHlpApi_, ConvertInterfaceLuidToAlias);

    if (guid2Luid && luid2Alias) {
        pcap_if_t *device;
        for(device = deviceList; device != NULL; device = device->next) {
            GUID guid = static_cast<GUID>(QUuid(
                            QString(device->name).remove("\\Device\\NPF_")));
            NET_LUID luid;

            oldDescriptions_.append(device->description);
            newDescriptions_.append(new QByteArray());
            if (guid2Luid(&guid, &luid) == NO_ERROR) {
                WCHAR conn[256];
                if (luid2Alias(&luid, conn, 256) == NO_ERROR) {
                    // UTF-8: the description travels in a protobuf string
                    // and the client decodes it as UTF-8 (the ANSI code
                    // page garbled names like "Conexión de área local")
                    *(newDescriptions_.last()) = QString().fromWCharArray(conn)
                                                            .toUtf8();
                    device->description = newDescriptions_.last()->data();
                }
            }
        }
    }
#endif

    return deviceList;
}

void PortManager::FreePortList(pcap_if_t *deviceList)
{
#if defined(Q_OS_WIN32)
    int i = 0;
    pcap_if_t *device;
    if (oldDescriptions_.size()) {
        for(device = deviceList; device != NULL; device = device->next)
            device->description = oldDescriptions_.at(i++);
    }
    oldDescriptions_.clear();

    while (newDescriptions_.size())
        delete newDescriptions_.takeFirst();

    if (ipHlpApi_)
        FreeLibrary(ipHlpApi_);
#endif

    pcap_freealldevs(deviceList);
}

AbstractPort::Accuracy PortManager::rateAccuracy()
{
    QString rateAccuracy = appSettings->value(kRateAccuracyKey, 
                                  kRateAccuracyDefaultValue).toString();
    if (rateAccuracy == "High")
        return AbstractPort::kHighAccuracy;
    else if (rateAccuracy == "Low")
        return AbstractPort::kLowAccuracy;
    else
        qWarning("Unsupported RateAccuracy setting - %s", 
                 qPrintable(rateAccuracy));

    return AbstractPort::kHighAccuracy;
}

bool PortManager::filterAcceptsPort(const char *name, const char *description)
{
    const QStringList includeList = appSettings->value(kPortListIncludeKey)
                                        .toStringList();
    const QStringList excludeList = appSettings->value(kPortListExcludeKey)
                                        .toStringList();
    QStringList names;

    // Windows port names look like \Device\NPF_{...}; the description is the
    // name of the connection (see GetPortList()), which users know better, so
    // a pattern may match either. Elsewhere the port is known by its name
    names << QString::fromUtf8(name);
#if defined(Q_OS_WIN32)
    names << QString::fromUtf8(description);
#else
    Q_UNUSED(description);
#endif

    return portListAccepts(includeList, excludeList, names);
}
