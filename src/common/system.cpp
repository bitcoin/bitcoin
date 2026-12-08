// Copyright (c) 2009-2010 Satoshi Nakamoto
// Copyright (c) 2009-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <bitcoin-build-config.h>

#include <common/system.h>

#include <util/log.h>
#include <util/string.h>
#include <util/time.h>

#ifdef WIN32
#include <compat/compat.h>
#include <util/check.h>
#include <util/fs.h>
#include <windows.h>
#else
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

#ifdef HAVE_MALLOPT_ARENA_MAX
#include <malloc.h>
#endif

#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <thread>

using util::ReplaceAll;

#ifndef WIN32
std::string ShellEscape(const std::string& arg)
{
    std::string escaped = arg;
    ReplaceAll(escaped, "'", "'\"'\"'");
    return "'" + escaped + "'";
}
#endif

#if HAVE_SYSTEM
#ifdef WIN32
namespace {
int RunCommandWindows(const std::string& strCommand)
{
    // Convert the UTF-8 command to UTF-16 with the same helper used for paths.
    const std::wstring command{fs::PathFromString(strCommand).wstring()};

    // Run the command through the same interpreter the C runtime's system()
    // uses, but create the child with bInheritHandles=FALSE. With the default
    // (TRUE) the child inherits every inheritable handle held by bitcoind,
    // including the debug.log file handle, and Windows refuses to delete those
    // files until the child exits. See issue #28529.
    wchar_t comspec[MAX_PATH];
    const DWORD comspec_len{GetEnvironmentVariableW(L"ComSpec", comspec, MAX_PATH)};
    const std::wstring interpreter{comspec_len > 0 && comspec_len < MAX_PATH
                                       ? std::wstring(comspec, comspec_len)
                                       : std::wstring(L"cmd.exe")};

    std::wstring cmdline{L"\"" + interpreter + L"\" /c " + command};

    STARTUPINFOW startup_info{};
    startup_info.cb = sizeof(startup_info);
    PROCESS_INFORMATION process_info{};

    if (!CreateProcessW(/*lpApplicationName=*/nullptr, cmdline.data(), nullptr, nullptr, /*bInheritHandles=*/FALSE,
                        /*dwCreationFlags=*/0, /*lpEnvironment=*/nullptr, /*lpCurrentDirectory=*/nullptr,
                        &startup_info, &process_info)) {
        return -1;
    }
    CloseHandle(process_info.hThread);
    WaitForSingleObject(process_info.hProcess, INFINITE);
    DWORD exit_code{0};
    const BOOL got_exit_code{GetExitCodeProcess(process_info.hProcess, &exit_code)};
    CloseHandle(process_info.hProcess);
    return got_exit_code ? static_cast<int>(exit_code) : -1;
}
} // namespace
#endif

void runCommand(const std::string& strCommand)
{
    if (strCommand.empty()) return;
#ifdef WIN32
    int nErr = RunCommandWindows(strCommand);
#else
    int nErr = ::system(strCommand.c_str());
#endif
    if (nErr) {
        LogWarning("runCommand error: system(%s) returned %d", strCommand, nErr);
    }
}
#endif

void SetupEnvironment()
{
#ifdef HAVE_MALLOPT_ARENA_MAX
    // glibc-specific: On 32-bit systems set the number of arenas to 1.
    // By default, since glibc 2.10, the C library will create up to two heap
    // arenas per core. This is known to cause excessive virtual address space
    // usage in our usage. Work around it by setting the maximum number of
    // arenas to 1.
    if (sizeof(void*) == 4) {
        mallopt(M_ARENA_MAX, 1);
    }
#endif

#if defined(WIN32)
    assert(GetACP() == CP_UTF8);
    // Set the default input/output charset is utf-8
    SetConsoleCP(CP_UTF8);
    SetConsoleOutputCP(CP_UTF8);
#endif

#ifndef WIN32
    constexpr mode_t private_umask = 0077;
    umask(private_umask);
#endif
}

bool SetupNetworking()
{
#ifdef WIN32
    // Initialize Windows Sockets
    WSADATA wsadata;
    int ret = WSAStartup(MAKEWORD(2,2), &wsadata);
    if (ret != NO_ERROR || LOBYTE(wsadata.wVersion ) != 2 || HIBYTE(wsadata.wVersion) != 2)
        return false;
#endif
    return true;
}

int GetNumCores()
{
    return std::thread::hardware_concurrency();
}

std::optional<uint64_t> TryGetTotalRam()
{
    static const auto total_ram{[]() -> std::optional<uint64_t> {
#ifdef WIN32
        if (MEMORYSTATUSEX m{}; (m.dwLength = sizeof(m), GlobalMemoryStatusEx(&m))) return m.ullTotalPhys;
#elif defined(__APPLE__) || defined(__FreeBSD__) || defined(__NetBSD__) || defined(__OpenBSD__) || defined(__illumos__) || defined(__linux__)
        if (long p{sysconf(_SC_PHYS_PAGES)}, s{sysconf(_SC_PAGESIZE)}; p > 0 && s > 0) return 1ULL * p * s;
#endif
        return std::nullopt;
    }()};
    return total_ram;
}

namespace {
    const auto g_startup_time{SteadyClock::now()};
} // namespace

SteadyClock::duration GetUptime() { return SteadyClock::now() - g_startup_time; }
