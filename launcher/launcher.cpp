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

// Ostinato.exe and Drone.exe at the top of the Windows distribution: they
// run bin\ostinato.exe and bin\drone.exe with the same arguments, so the
// folder shows two clear entry points while bin\ keeps the Qt libraries and
// plugins next to the real programs.
//
// Built twice: without LAUNCH_DRONE, a GUI program that starts ostinato.exe
// and returns; with it, a console program that runs drone.exe in the same
// console, waits for it and returns its exit code.
//
// Plain Win32 with a static C runtime, so that the launchers need no DLL.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstdio>
#include <string>

namespace {

#ifdef LAUNCH_DRONE
const wchar_t kProgram[] = L"drone.exe";
#else
const wchar_t kProgram[] = L"ostinato.exe";
#endif

// Directory of this executable, with a trailing backslash
std::wstring launcherDir()
{
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        const DWORD size = static_cast<DWORD>(path.size());
        const DWORD length = GetModuleFileNameW(nullptr, path.data(), size);
        if (length == 0)
            return std::wstring();
        if (length < size) {
            path.resize(length);
            break;
        }
        path.resize(path.size() * 2);   // truncated: try a larger buffer
    }
    return path.substr(0, path.find_last_of(L"\\/") + 1);
}

// The command line after the program name, untouched (quotes included).
// The program name ends at the closing quote when it starts with one,
// otherwise at the first space or tab - the rules of CommandLineToArgvW.
const wchar_t *arguments()
{
    const wchar_t *p = GetCommandLineW();
    if (*p == L'"') {
        ++p;
        while (*p && *p != L'"')
            ++p;
        if (*p)
            ++p;
    } else {
        while (*p && *p != L' ' && *p != L'\t')
            ++p;
    }
    while (*p == L' ' || *p == L'\t')
        ++p;
    return p;
}

std::wstring errorText(DWORD error)
{
    wchar_t *text = nullptr;
    const DWORD length = FormatMessageW(
            FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM
                | FORMAT_MESSAGE_IGNORE_INSERTS,
            nullptr, error, 0, reinterpret_cast<wchar_t *>(&text), 0, nullptr);
    std::wstring message = length ? std::wstring(text, length)
                                  : L"error " + std::to_wstring(error);
    LocalFree(text);
    return message;
}

void reportError(const std::wstring &message)
{
#ifdef LAUNCH_DRONE
    fwprintf(stderr, L"%ls\n", message.c_str());
#else
    MessageBoxW(nullptr, message.c_str(), L"Ostinato", MB_OK | MB_ICONERROR);
#endif
}

// Starts bin\<program> with our arguments; returns false on error
bool start(PROCESS_INFORMATION *process)
{
    const std::wstring program = launcherDir() + L"bin\\" + kProgram;
    // CreateProcessW() may modify the command line buffer
    std::wstring commandLine = L"\"" + program + L"\" " + arguments();

    STARTUPINFOW startup = {};
    startup.cb = sizeof(startup);
#ifdef LAUNCH_DRONE
    // Our standard handles, so that redirections work: Drone.exe > drone.log
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    const BOOL inheritHandles = TRUE;
#else
    const BOOL inheritHandles = FALSE;
#endif
    if (!CreateProcessW(program.c_str(), commandLine.data(), nullptr, nullptr,
                        inheritHandles, 0, nullptr, nullptr, &startup, process)) {
        reportError(L"Unable to start " + program + L":\n"
                    + errorText(GetLastError()));
        return false;
    }
    return true;
}

} // namespace

#ifdef LAUNCH_DRONE

int wmain()
{
    PROCESS_INFORMATION process = {};
    if (!start(&process))
        return 1;
    // Ctrl+C reaches drone in the same console: keep waiting for it. Only
    // once drone runs - child processes inherit ignoring Ctrl+C.
    SetConsoleCtrlHandler(nullptr, TRUE);
    CloseHandle(process.hThread);
    WaitForSingleObject(process.hProcess, INFINITE);
    DWORD exitCode = 1;
    GetExitCodeProcess(process.hProcess, &exitCode);
    CloseHandle(process.hProcess);
    return static_cast<int>(exitCode);
}

#else

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    PROCESS_INFORMATION process = {};
    if (!start(&process))
        return 1;
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return 0;
}

#endif
