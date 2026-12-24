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

// Stands in for drone in the tests that kill it: runs a process as drone runs
// an engine and copies its lines to stdout
// With --jobs it records the process in that folder, as drone does
//   jobsupervisor [--jobs <folder>] <killWithDrone: 0 or 1> <program>
//                 [argument...]

#include "externaljob.h"
#include "jobstore.h"

#include <QCoreApplication>

#include <cstdio>

int main(int argc, char **argv)
{
    const QCoreApplication app(argc, argv);
    QStringList arguments = app.arguments();
    std::unique_ptr<JobStore> store;    // before the job, which uses it
    if (arguments.value(1) == "--jobs") {
        store = std::make_unique<JobStore>(arguments.value(2));
        arguments.remove(1, 2);
    }
    if (arguments.size() < 3)
        return 2;

    ExternalJobSpec spec;
    spec.killWithDrone = arguments.at(1) == "1";
    spec.program = arguments.at(2);
    spec.arguments = arguments.mid(3);
    spec.silenceTimeoutMs = 60000;
    if (store) {
        spec.onStarted = [&store, program = spec.program](qint64 pid) {
            return store->add("supervised:0", program, pid);
        };
    }

    ExternalJob job;
    job.start(spec, [](const QByteArray &line) {
        std::fwrite(line.constData(), 1, size_t(line.size()), stdout);
        std::fputc('\n', stdout);
        std::fflush(stdout);
    });
    job.waitForEnd(60000);      // ~ExternalJob kills what still runs
    return 0;
}
