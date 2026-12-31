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

// Not a test: a FakeDrone (tests/fakedrone.h) as a process, for tst_sdk_python.
// It writes its address in one line and ends when its stdin is closed

#include "fakedrone.h"

#include <QCoreApplication>

#include <cstdio>
#include <thread>

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    const QStringList arguments = app.arguments();
    FakeDrone drone;
    drone.holders.insert(2, QStringLiteral("someone"));
    if (arguments.contains(QStringLiteral("--endless")))
        drone.txPolls = -1;     // the transmit does not end by itself
    if (arguments.contains(QStringLiteral("--slow-lease")))
        drone.slowMs.insert("acquireLease", 2000);
    if (!drone.start())
        return 1;
    std::printf("%s\n", qPrintable(drone.address()));
    std::fflush(stdout);

    // The event loop serves the drone while another thread waits for stdin
    std::thread reader([&app] {
        while (std::getchar() != EOF) {
        }
        QMetaObject::invokeMethod(&app, &QCoreApplication::quit,
                                  Qt::QueuedConnection);
    });
    const int code = app.exec();
    reader.join();
    return code;
}
