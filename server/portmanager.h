/*
Copyright (C) 2010 Srivats P.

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

#ifndef _SERVER_PORT_MANAGER_H
#define _SERVER_PORT_MANAGER_H

#include "abstractport.h"
#include "jobstore.h"
#include "trafficbackend.h"

#include <pcap.h>
#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>

#include <memory>

// An interface that drone does not offer, and why: "filtered" or
// "cannot_be_opened"
struct ExcludedPort
{
    QString name, description, reason;
};

class PortManager
{
public:
    PortManager();
    ~PortManager();

    int portCount() { return portList_.size(); }
    AbstractPort* port(int id) { return portList_[id]; }
    TrafficBackend* backend(int id) { return backendList_[id]; }

    // What the start found, to tell the clients
    const QList<InterruptedJob>& interruptedJobs() const { return interrupted_; }
    const QList<ExcludedPort>& excludedPorts() const { return excluded_; }
    const QStringList& problems() const { return problems_; }

    static PortManager* instance();

private:
    AbstractPort::Accuracy rateAccuracy();
    bool filterAcceptsPort(const char *name, const char *description);

private:
    pcap_if_t* GetPortList();
    void FreePortList(pcap_if_t *deviceList);

    QList<AbstractPort*>    portList_;
    QList<TrafficBackend*>  backendList_;   // same index as portList_
    std::unique_ptr<JobStore> jobStore_;    // the engine backends write in it
    QList<InterruptedJob>   interrupted_;
    QList<ExcludedPort>     excluded_;
    QStringList             problems_;
    static PortManager      *instance_;
#ifdef Q_OS_WIN32
    HMODULE                 ipHlpApi_;
    QList<char*>            oldDescriptions_;
    QList<QByteArray*>      newDescriptions_;
#endif

};

#endif
