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

// A stand-in for tshark in tst_pdmlimport. FAKE_TSHARK_MODE says what it does:
//   sleep    waits 60 seconds and exits with 0 (the test cancels it before)
//   fail     writes "boom" to stderr and exits with 2
//   partial  copies the file named by FAKE_TSHARK_PDML to stdout, as it is,
//            writes "partial" to stderr and exits with 14, like tshark on a
//            truncated capture
//   other    exits with 3
// It ignores its arguments.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

int main()
{
    const char *mode = std::getenv("FAKE_TSHARK_MODE");

    if (mode && std::strcmp(mode, "sleep") == 0) {
        std::this_thread::sleep_for(std::chrono::seconds(60));
        return 0;
    }
    if (mode && std::strcmp(mode, "fail") == 0) {
        std::fputs("boom\n", stderr);
        return 2;
    }
    if (mode && std::strcmp(mode, "partial") == 0) {
        const char *path = std::getenv("FAKE_TSHARK_PDML");
        std::FILE *in = path ? std::fopen(path, "rb") : nullptr;
        if (!in) {
            std::fputs("cannot read FAKE_TSHARK_PDML\n", stderr);
            return 4;
        }
#ifdef _WIN32
        _setmode(_fileno(stdout), _O_BINARY);
#endif
        char buf[4096];
        size_t n;
        while ((n = std::fread(buf, 1, sizeof buf, in)) > 0)
            std::fwrite(buf, 1, n, stdout);
        std::fclose(in);
        std::fflush(stdout);
        std::fputs("partial\n", stderr);
        return 14;
    }
    return 3;
}
