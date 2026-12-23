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

// ostinato-cli: import, export and run streams without the GUI

#include "clicommands.h"

#include "protocolmanager.h"
#include "version.h"

#include <QCoreApplication>
#include <QVariant>

#include <cstdio>

extern ProtocolManager *OstProtocolManager;

// The hooks of ostproto for the addresses of the emulated devices: they are
// drone's, the CLI does not know them
quint64 getDeviceMacAddress(int /*portId*/, int /*streamId*/,
                            int /*frameIndex*/)
{
    return 0;
}

quint64 getNeighborMacAddress(int /*portId*/, int /*streamId*/,
                              int /*frameIndex*/)
{
    return 0;
}

namespace {

// Warnings and logs go to stderr (stdout is for the document), debug nowhere
void messageHandler(QtMsgType type, const QMessageLogContext &,
                    const QString &message)
{
    if (type != QtDebugMsg)
        fprintf(stderr, "%s\n", message.toUtf8().constData());
}

} // namespace

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    qInstallMessageHandler(messageHandler);

    // What a saved .ostm records about its generator
    QCoreApplication::setApplicationName(QStringLiteral("Ostinato"));
    app.setProperty("version", version);
    app.setProperty("revision", revision);

    OstProtocolManager = new ProtocolManager();

    QTextStream out(stdout);
    QTextStream err(stderr);
    return int(cliMain(app.arguments(), out, err));
}
