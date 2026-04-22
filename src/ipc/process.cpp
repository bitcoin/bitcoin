// Copyright (c) 2021-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <ipc/process.h>
#include <ipc/protocol.h>
#include <mp/util.h>
#include <tinyformat.h>
#include <util/fs.h>
#include <util/log.h>
#include <util/strencodings.h>
#include <util/syserror.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cerrno>
#include <exception>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

#ifdef WIN32
#include <afunix.h>
#include <windows.h>
#define sock_errno WSAGetLastError()
#else
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#define closesocket close
#define sock_errno errno
#endif

using util::RemovePrefixView;

namespace ipc {
namespace {
//! Delete the Unix socket file at path, if any, so a new socket can be bound
//! to the same address. Other kinds of files are not deleted.
//!
//! This also takes over the address from a process still listening on it.
//! That is known and keeps this simple, and it can be useful to replace a
//! running process without downtime, but it should probably be opt-in (e.g.
//! an -ipcbind overwrite option) with an error by default.
void RemoveSocketFile(const fs::path& path)
{
#ifndef WIN32
    if (fs::symlink_status(path).type() == fs::file_type::socket) fs::remove(path);
#else
    // Use Win32 calls because the C++ filesystem library can't identify or reliably
    // delete Windows socket files, which are reparse points that can't be
    // opened:
    // - MSVC: symlink_status() returns file_type::regular, and status(),
    //   exists() and file_size() throw ERROR_CANT_ACCESS_FILE.
    // - MinGW with ucrtbase.dll on Windows 10 / Server 2022 and earlier: the
    //   file appears not to exist, and remove() does nothing.
    // - MinGW with msvcrt.dll, or ucrtbase.dll on Windows 11 24H2 / Server
    //   2025: the file appears to be an empty regular file.
    // FindFirstFileW returns the reparse tag without opening the file.
    WIN32_FIND_DATAW data;
    HANDLE find{FindFirstFileW(path.c_str(), &data)};
    if (find == INVALID_HANDLE_VALUE) return;
    FindClose(find);
    if ((data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && data.dwReserved0 == IO_REPARSE_TAG_AF_UNIX) {
        if (!DeleteFileW(path.c_str())) {
            throw std::system_error(static_cast<int>(GetLastError()), std::system_category());
        }
    }
#endif
}

class ProcessImpl : public Process
{
public:
    std::tuple<mp::ProcessId, mp::SocketId> spawn(const std::string& new_exe_name, const fs::path& argv0_path) override
    {
        return mp::SpawnProcess([&](std::string connect_info) {
            fs::path path = argv0_path;
            path.remove_filename();
            path /= fs::PathFromString(new_exe_name);
            return std::vector<std::string>{fs::PathToString(path), "-ipcchild", std::move(connect_info)};
        });
    }
    int waitSpawned(mp::ProcessId pid) override { return mp::WaitProcess(pid); }
    std::optional<mp::SocketId> checkSpawned(int argc, char* argv[]) override
    {
        // If this process was not started with a single -ipcchild argument, it
        // is not a process spawned by the spawn() call above, so return
        // std::nullopt and do not try to serve requests.
        if (argc != 3 || strcmp(argv[1], "-ipcchild") != 0) {
            return std::nullopt;
        }
        // If a single -ipcchild argument was provided, return the socket id so
        // Protocol::serve() can be called to handle requests from the parent
        // process. The -ipcchild argument is not valid in combination with
        // other arguments because the parent process should be able to control
        // the child process through the IPC protocol without passing
        // information out of band.
        try {
            return mp::StartSpawned(argv[2]);
        } catch (const std::exception& e) {
            throw std::runtime_error(strprintf("Invalid -ipcchild value '%s' (%s)", argv[2], e.what()));
        }
    }
    mp::SocketId connect(const fs::path& data_dir,
                const std::string& dest_exe_name,
                std::string& address) override;
    mp::SocketId bind(const fs::path& data_dir, const std::string& exe_name, std::string& address) override;
};

static bool ParseAddress(std::string& address,
                  const fs::path& data_dir,
                  const std::string& dest_exe_name,
                  struct sockaddr_un& addr,
                  std::string& error)
{
    if (address == "unix" || address.starts_with("unix:")) {
        fs::path path;
        if (address.size() <= 5) {
            path = data_dir / fs::PathFromString(strprintf("%s.sock", RemovePrefixView(dest_exe_name, "bitcoin-")));
        } else {
            path = data_dir / fs::PathFromString(address.substr(5));
        }
        std::string path_str = fs::PathToString(path);
        address = strprintf("unix:%s", path_str);
        if (path_str.size() >= sizeof(addr.sun_path)) {
            error = strprintf("Unix address path %s exceeded maximum socket path length", fs::quoted(fs::PathToString(path)));
            return false;
        }
        memset(&addr, 0, sizeof(addr));
        addr.sun_family = AF_UNIX;
        strncpy(addr.sun_path, path_str.c_str(), sizeof(addr.sun_path)-1);
        return true;
    }

    error = strprintf("Unrecognized address '%s'", address);
    return false;
}

mp::SocketId ProcessImpl::connect(const fs::path& data_dir,
                         const std::string& dest_exe_name,
                         std::string& address)
{
    struct sockaddr_un addr;
    std::string error;
    if (!ParseAddress(address, data_dir, dest_exe_name, addr, error)) {
        throw std::invalid_argument(error);
    }

    mp::SocketId fd;
    if ((fd = ::socket(addr.sun_family, SOCK_STREAM, 0)) == mp::SocketError) {
        throw std::system_error(sock_errno, std::system_category());
    }
    if (::connect(fd, (struct sockaddr*)&addr, sizeof(addr)) == 0) {
        return fd;
    }
    int connect_error = sock_errno;
    if (::closesocket(fd) != 0) {
        LogWarning("Error closing file descriptor %i '%s': %s", fd, address, SysErrorString(sock_errno));
    }
#ifdef WIN32
    // Map Windows errors to the std::errc values POSIX would give, so callers
    // can check for them. connect() fails with WSAECONNREFUSED whether or not
    // the socket file exists, so check for the file separately. Use
    // GetFileAttributesW because fs::exists() can't see socket files with some
    // C++ libraries (see RemoveSocketFile).
    if (addr.sun_family == AF_UNIX && GetFileAttributesW(fs::PathFromString(addr.sun_path).c_str()) == INVALID_FILE_ATTRIBUTES) {
        throw std::system_error(std::make_error_code(std::errc::no_such_file_or_directory));
    }
    if (connect_error == WSAECONNREFUSED) {
        throw std::system_error(std::make_error_code(std::errc::connection_refused));
    }
#endif
    throw std::system_error(connect_error, std::system_category());
}

mp::SocketId ProcessImpl::bind(const fs::path& data_dir, const std::string& exe_name, std::string& address)
{
    struct sockaddr_un addr;
    std::string error;
    if (!ParseAddress(address, data_dir, exe_name, addr, error)) {
        throw std::invalid_argument(error);
    }

    if (addr.sun_family == AF_UNIX) {
        fs::path path = addr.sun_path;
        if (path.has_parent_path()) fs::create_directories(path.parent_path());
        RemoveSocketFile(path);
    }

    mp::SocketId fd;
    if ((fd = ::socket(addr.sun_family, SOCK_STREAM, 0)) == mp::SocketError) {
        throw std::system_error(sock_errno, std::system_category());
    }

    if (::bind(fd, (struct sockaddr*)&addr, sizeof(addr)) == 0) {
        return fd;
    }
    int bind_error = sock_errno;
    if (::closesocket(fd) != 0) {
        LogWarning("Error closing file descriptor %i: %s", fd, SysErrorString(sock_errno));
    }
    throw std::system_error(bind_error, std::system_category());
}
} // namespace

std::unique_ptr<Process> MakeProcess() { return std::make_unique<ProcessImpl>(); }
} // namespace ipc
