/*
Copyright (C) 2019 Srivats P.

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

#include "params.h"
#include "pcapextra.h"
#include "turbo.h"
#include "version.h"

#include <QCommandLineParser>

#include <cstdio>
#include <cstdlib>

Params::Params()
{
    logsDisabled_ = true;
    myPort_ = 7878;
}

// Returns the number of recognized options plus positional arguments found,
// like the previous getopt() based implementation did. Unknown single letter
// options are offered to the turbo add-on (see turbo.h) before failing.
int Params::parseCommandLine(int argc, char* argv[])
{
    QStringList args;
    for (int i = 0; i < argc; i++)
        args << QString::fromLocal8Bit(argv[i]);

    QCommandLineParser parser;
    parser.setSingleDashWordOptionMode(
            QCommandLineParser::ParseAsCompactedShortOptions);
    const QCommandLineOption address("a", QString(), "address");
    const QCommandLineOption enableLogs("d");
    const QCommandLineOption help("h");
    const QCommandLineOption port("p", QString(), "port-number");
    const QCommandLineOption showVersion("v");
    parser.addOptions({address, enableLogs, help, port, showVersion});

    bool ok = parser.parse(args);
    if (!ok && !parser.unknownOptionNames().isEmpty()) {
        ok = true;
        for (const QString &name : parser.unknownOptionNames()) {
            if ((name.size() != 1) || !processTurboOption(name.at(0).toLatin1()))
                ok = false;
        }
    }

    if (!ok || parser.isSet(help)) {
        printf("usage: %s [-dhv] [-a <address>] [-p <port-number>]\n",
                argc > 0 ? argv[0] : "drone");
        exit(1);
    }

    if (parser.isSet(showVersion)) {
        printf("Ostinato Drone %s rev %s\n", version, revision);
        printf("PCAP Lib: %s\n", pcap_lib_version());
#ifdef Q_OS_WIN32
        printf("Service npf status %s\n", pcapServiceStatus(L"npf"));
        printf("Service npcap status %s\n", pcapServiceStatus(L"npcap"));
#endif
        exit(0);
    }

    if (parser.isSet(enableLogs))
        logsDisabled_ = false;
    if (parser.isSet(port))
        myPort_ = parser.value(port).toInt();
    if (parser.isSet(address))
        rpcServerAddress_ = parser.value(address);

    args_ = parser.positionalArguments();

    return int(parser.optionNames().size() + args_.size());
}

bool Params::optLogsDisabled()
{
    return logsDisabled_;
}

int Params::servicePortNumber()
{
    return myPort_;
}

std::optional<QString> Params::rpcServerAddress() const
{
    return rpcServerAddress_;
}

int Params::argumentCount()
{
    return args_.size();
}

QString Params::argument(int index)
{
    return index < args_.size() ? args_.at(index) : QString();
}
