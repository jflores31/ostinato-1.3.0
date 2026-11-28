/*
Copyright (C) 2016 Srivats P.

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

#include "version.h"

#include <QCommandLineParser>

#include <cstdio>
#include <cstdlib>

Params::Params()
{
    localDrone_ = true;
    logsDisabled_ = true;
}

int Params::parseCommandLine(int argc, char* argv[])
{
    QStringList args;
    for (int i = 0; i < argc; i++)
        args << QString::fromLocal8Bit(argv[i]);
    return parseCommandLine(args);
}

// Returns the number of options plus positional arguments found, like the
// previous getopt() based implementation did
int Params::parseCommandLine(const QStringList &args)
{
    QCommandLineParser parser;
    parser.setSingleDashWordOptionMode(
            QCommandLineParser::ParseAsCompactedShortOptions);
    const QCommandLineOption remoteDrone("c");
    const QCommandLineOption enableLogs("d");
    const QCommandLineOption help("h");
    const QCommandLineOption showVersion("v");
    parser.addOptions({remoteDrone, enableLogs, help, showVersion});

    if (!parser.parse(args) || parser.isSet(help)) {
        printf("usage: %s [-cdhv]\n",
               args.isEmpty() ? "ostinato" : qPrintable(args.first()));
        exit(1);
    }

    if (parser.isSet(showVersion)) {
        printf("Ostinato %s rev %s\n", version, revision);
        exit(0);
    }

    if (parser.isSet(remoteDrone))
        localDrone_ = false;
    if (parser.isSet(enableLogs))
        logsDisabled_ = false;

    args_ = parser.positionalArguments();

    return int(parser.optionNames().size() + args_.size());
}

bool Params::optLocalDrone()
{
    return localDrone_;
}

bool Params::optLogsDisabled()
{
    return logsDisabled_;
}

int Params::argumentCount()
{
    return args_.size();
}

QString Params::argument(int index)
{
    return index < args_.size() ? args_.at(index) : QString();
}
