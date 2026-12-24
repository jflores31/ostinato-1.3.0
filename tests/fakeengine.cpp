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

// A stand-in for an external engine in tst_externaljob. Its first argument
// says what it does:
//   ok        writes three lines (the second ends in CRLF, the last one has no
//             end) and exits with 0
//   fail      writes 20000 bytes and "boom" to stderr and exits with 3
//   crash     dies
//   silent    writes its pid and then nothing
//   closeout  writes its pid, closes its stdout and keeps running
//   eof       writes "ready", reads its stdin to the end, writes "bye"
//   stubborn  writes its pid, ignores its stdin and writes "tick" for ever
//   longline  writes its pid, then a line of 70000 bytes
//   echo      writes each of the other arguments as a line
//   fd        writes if the file descriptor of its argument is open (Unix)
//   tree      starts a child, writes its pid and that of the child, and sleeps
//   leave     like tree, but exits at once with 0, leaving the child
//   orphan    writes its pid, reads its stdin to the end, then writes "eof" to
//             the file of its argument and exits
//   sleep     what the child of tree does
//
// With a script (*.lua) as its argument it stands in for MoonGen in
// tst_moongen, as FAKE_MOONGEN_MODE says, and writes the path of the script to
// the file of FAKE_MOONGEN_SCRIPT_FILE:
//   ok        writes lines of its own, "running", "stats" and "end"
//   endless   writes "running", "stats" until its stdin is closed, then "end"
//   slow      writes an error once its stdin is closed, before "running"
//   silent    writes nothing
//   stubborn  writes "running" and "stats" for ever, ignoring its stdin
//   error, error-late         writes an error, before or after "running"
//   noend, dies, crash        after "running": exits, fails or crashes
//   garbage                   after "running": a line that cannot be read
//   lingers, error-lingers    writes its last line and waits for its stdin
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <thread>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#else
#include <csignal>
#include <fcntl.h>
#include <unistd.h>
#endif

static void sleepFor(int msecs)
{
    std::this_thread::sleep_for(std::chrono::milliseconds(msecs));
}

static void writePid()
{
#ifdef _WIN32
    std::printf("pid %lu\n", GetCurrentProcessId());
#else
    std::printf("pid %ld\n", long(getpid()));
#endif
    std::fflush(stdout);
}

// A child of this process that runs "sleep", with the same stdin and stdout
static long startChild()
{
    std::fflush(stdout);
#ifdef _WIN32
    wchar_t command[MAX_PATH + 16] = L"\"";
    GetModuleFileNameW(nullptr, command + 1, MAX_PATH);
    wcscat_s(command, L"\" sleep");
    STARTUPINFOW startup = {sizeof startup};
    PROCESS_INFORMATION child = {};
    if (!CreateProcessW(nullptr, command, nullptr, nullptr, TRUE, 0, nullptr,
                        nullptr, &startup, &child))
        std::exit(2);
    CloseHandle(child.hThread);
    CloseHandle(child.hProcess);
    return long(child.dwProcessId);
#else
    const pid_t child = fork();
    if (child < 0)
        std::exit(2);
    if (child == 0) {
        sleep(60);
        _exit(0);
    }
    return long(child);
#endif
}

static void crash()
{
#ifdef _WIN32
    TerminateProcess(GetCurrentProcess(), 0xC0000005);
#else
    std::raise(SIGKILL);
#endif
}

static void say(const std::string &line)
{
    std::puts(line.c_str());
    std::fflush(stdout);
}

static void waitForStdin()      // drone only closes it
{
    while (std::getchar() != EOF) {}
}

// 'n' times the counters of a first reading
static void reading(const char *event, int n, const char *more = "")
{
    say(std::string("OSTSTATS {\"event\": \"") + event
        + "\", \"opackets\": " + std::to_string(100 * n)
        + ", \"obytes\": " + std::to_string(6000 * n)
        + ", \"ipackets\": 0, \"ibytes\": 0, \"oerrors\": "
        + std::to_string(n) + ", \"ierrors\": 0, \"seconds\": "
        + std::to_string(0.5 * n) + more + "}");
}

static void running()
{
    say("OSTSTATS {\"event\": \"running\"}");
}

static void error(const char *message)
{
    say(std::string("OSTSTATS {\"event\": \"error\", \"message\": \"")
        + message + "\"}");
}

static int moonGen(const std::string &script)
{
    const char *env = std::getenv("FAKE_MOONGEN_MODE");
    const std::string mode = env ? env : "";
    if (const char *seen = std::getenv("FAKE_MOONGEN_SCRIPT_FILE"))
        std::ofstream(seen) << script;
    // drone runs it from the folder of the script
    if (!std::ifstream("ost_moongen.lua"))
        return 2;

    if (mode == "slow") {
        waitForStdin();
        error("stdin was closed before the start");
        return 0;
    }
    if (mode == "silent") {
        sleepFor(60000);
        return 0;
    }
    if (mode == "error") {
        error("no link on port 1");
        return 0;
    }

    // as libmoon and DPDK do: not for drone
    say("[INFO] Initializing DPDK");
    say("{broken");
    say("{\"event\": \"error\", \"message\": \"without the prefix\"}");
    sleepFor(100);
    running();

    if (mode == "endless") {
        std::atomic<bool> closed{false};
        std::thread reader([&closed] {
            waitForStdin();
            closed = true;
        });
        while (!closed) {
            reading("stats", 1);
            sleepFor(50);
        }
        reader.join();
        reading("end", 2, ", \"stopped\": true");
        return 0;
    }
    if (mode == "stubborn") {
        for (int i = 0; i < 600; i++) {
            reading("stats", 1);
            sleepFor(100);
        }
        return 0;
    }
    if (mode == "lingers" || mode == "error-lingers") {
        if (mode == "lingers")
            reading("end", 2, ", \"stopped\": false");
        else
            error("no link on port 1");
        waitForStdin();
        return 0;
    }

    sleepFor(300);
    if (mode == "error-late") {
        error("a worker ended without saying why");
        return 0;
    }
    if (mode == "garbage") {
        say("OSTSTATS {");
        waitForStdin();
        return 0;
    }
    reading("stats", 1);
    if (mode == "noend")
        return 0;
    if (mode == "dies") {
        std::fputs("boom\n", stderr);
        return 3;
    }
    if (mode == "crash")
        crash();
    if (mode != "ok")
        return 2;
    sleepFor(200);
    reading("end", 2, ", \"stopped\": false");
    return 0;
}

int main(int argc, char **argv)
{
    const std::string mode = argc > 1 ? argv[1] : "";

    // no mode ends in .lua
    if (argc == 2 && mode.size() > 4
            && mode.compare(mode.size() - 4, 4, ".lua") == 0
            && std::ifstream(mode))
        return moonGen(mode);
    if (mode == "ok") {
#ifdef _WIN32
        _setmode(_fileno(stdout), _O_BINARY);
#endif
        std::fputs("one\ntwo\r\nlast", stdout);
        return 0;
    }
    if (mode == "fail") {
        std::fputs((std::string(20000, 'a') + "boom").c_str(), stderr);
        return 3;
    }
    if (mode == "crash")
        crash();
    if (mode == "silent" || mode == "closeout") {
        writePid();
        if (mode == "closeout") {
#ifdef _WIN32
            _close(1);
#else
            close(1);
#endif
        }
        sleepFor(60000);
        return 0;
    }
    if (mode == "tree" || mode == "leave") {
        const long child = startChild();
        writePid();
        std::printf("child %ld\n", child);
        std::fflush(stdout);
        if (mode == "tree")
            sleepFor(60000);
        return 0;
    }
    if (mode == "sleep") {
        sleepFor(60000);
        return 0;
    }
    if (mode == "orphan" && argc > 2) {
        writePid();
        // not for ever, should nobody close it
        std::thread([] {
            sleepFor(60000);
            std::_Exit(2);
        }).detach();
        waitForStdin();
        sleepFor(500);      // a kill that came with the closing is here by now
        std::ofstream(argv[2]) << "eof";
        return 0;
    }
    if (mode == "eof") {
        std::puts("ready");
        std::fflush(stdout);
        while (std::getchar() != EOF) {}
        std::puts("bye");
        return 0;
    }
    if (mode == "stubborn") {
        writePid();
        for (int i = 0; i < 600; i++) {
            std::puts("tick");
            std::fflush(stdout);
            sleepFor(100);
        }
        return 0;
    }
    if (mode == "longline") {
        writePid();
        std::puts(std::string(70000, 'x').c_str());
        std::fflush(stdout);
        sleepFor(60000);
        return 0;
    }
#ifndef _WIN32
    if (mode == "fd" && argc > 2) {
        std::puts(fcntl(std::stoi(argv[2]), F_GETFD) == -1 ? "closed" : "open");
        return 0;
    }
#endif
    if (mode == "echo") {
        for (int i = 2; i < argc; i++)
            std::puts(argv[i]);
        return 0;
    }
    return 2;
}
