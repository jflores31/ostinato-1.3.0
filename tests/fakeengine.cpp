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
#include <chrono>
#include <cstdio>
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

int main(int argc, char **argv)
{
    const std::string mode = argc > 1 ? argv[1] : "";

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
    if (mode == "crash") {
#ifdef _WIN32
        TerminateProcess(GetCurrentProcess(), 0xC0000005);
#else
        std::raise(SIGKILL);
#endif
    }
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
