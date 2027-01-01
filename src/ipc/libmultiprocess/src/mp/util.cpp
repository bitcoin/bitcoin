// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <mp/config.h>
#include <mp/util.h>

#include <cerrno>
#include <cstdio>
#include <kj/common.h>
#include <kj/debug.h>
#include <kj/io.h>
#include <kj/string-tree.h>
#include <optional>
#include <csignal>
#include <sstream>
#include <string>
#include <system_error>
#include <thread> // NOLINT(misc-include-cleaner) // IWYU pragma: keep
#include <utility>
#include <vector>

#ifndef WIN32
#include <fcntl.h>
#include <spawn.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#define _getpid getpid
#else
#include <atomic>
#include <kj/exception.h>
#include <kj/function.h>
#include <process.h>
#include <windows.h>
#include <winsock2.h>
#endif

#if !defined(WIN32) || defined(HAVE_PTHREAD_GETNAME_NP) || defined(HAVE_PTHREAD_THREADID_NP) || defined(HAVE_PTHREAD_GETTHREADID_NP)
#include <pthread.h>
#endif

#ifdef __linux__
#include <sys/syscall.h>
#endif

#if defined(HAVE_PTHREAD_GETTHREADID_NP) || defined(HAVE_PTHREAD_SET_NAME_NP) || defined(HAVE_PTHREAD_GET_NAME_NP)
#include <pthread_np.h>
#endif

#if __has_include(<sys/prctl.h>)
#include <sys/prctl.h>
#endif

#ifndef WIN32
extern "C" char **environ; // NOLINT(readability-redundant-declaration)
#else
// Forward-declare internal capnp function.
namespace kj { namespace _ { int win32Socketpair(SOCKET socks[2]); } }
#endif

namespace mp {
namespace {

#ifndef WIN32
std::vector<char*> MakeArgv(const std::vector<std::string>& args)
{
    std::vector<char*> argv;
    argv.reserve(args.size() + 1);
    for (const auto& arg : args) {
        argv.push_back(const_cast<char*>(arg.c_str()));
    }
    argv.push_back(nullptr);
    return argv;
}

//! Return highest possible file descriptor.
size_t MaxFd()
{
    struct rlimit nofile;
    if (getrlimit(RLIMIT_NOFILE, &nofile) == 0) {
        return nofile.rlim_cur - 1;
    } else {
        return 1023;
    }
}

//! Report an error and exit from the post-fork child of a multi-threaded
//! process, where only async-signal-safe calls (like write and _exit) are
//! allowed. Accepting only a reference to a char array (in practice a string
//! literal) ensures no allocation is needed at the call site.
template <std::size_t N>
[[noreturn]] void ChildFail(const char (&msg)[N]) noexcept
{
    const ssize_t written = ::write(STDERR_FILENO, msg, N - 1);
    (void)written;
    _exit(126);
}

enum class SpawnErrorOp
{
    CLOSE,
    EXECVP,
    READ,
    FCNTL,
};

struct SpawnError {
    SpawnErrorOp which;
    int err;
};

const char* SpawnErrorName(SpawnErrorOp which)
{
    switch (which) {
    case SpawnErrorOp::CLOSE: return "close";
    case SpawnErrorOp::EXECVP: return "execvp";
    case SpawnErrorOp::READ: return "read";
    case SpawnErrorOp::FCNTL: return "fcntl";
    }
    return "unknown";
}

// Read the child's error report. Returns nullopt on success, or a SpawnError to
// throw on failure. Success is a clean EOF: read() returns 0 with nothing
// buffered because the child's write end was closed by a successful exec (via
// FD_CLOEXEC). A fully-read struct is the failure the child reported. A read()
// error, or an EOF partway through the struct (the child died mid-report), is
// surfaced as a SpawnErrorOp::READ failure rather than being mistaken for
// success. A single read() is not guaranteed to return all sizeof(SpawnError)
// bytes (the socket is SOCK_STREAM, which has no message boundaries) and may be
// interrupted by a signal, so loop until the whole struct is read.
//
// Note that a clean EOF is also what happens if the child is killed before it
// reaches exec, so this function reports success in that case. There is no good
// way to distinguish the two here, but callers will still see the failure when
// they call WaitProcess and get the child's exit status.
std::optional<SpawnError> ReadSpawnResult(int fd)
{
    SpawnError error{};
    char* buf = reinterpret_cast<char*>(&error);
    size_t remaining = sizeof(error);
    while (remaining > 0) {
        const ssize_t n = ::read(fd, buf, remaining);
        if (n < 0) {
            if (errno == EINTR) continue;
            return SpawnError{.which = SpawnErrorOp::READ, .err = errno};
        }
        if (n == 0) {
            if (remaining == sizeof(error)) return std::nullopt; // clean EOF: success
            return SpawnError{.which = SpawnErrorOp::READ, .err = EPROTO}; // torn report
        }
        buf += n;
        remaining -= static_cast<size_t>(n);
    }
    return error;
}

// Write the whole SpawnError to fd, retrying short writes and EINTR so the
// parent never sees a torn struct. Runs in the post-fork child, so it must stay
// async-signal-safe: it only calls write() and does not allocate or throw. This
// is best-effort -- if the write cannot complete there is nothing useful the
// child can do, so it stops and lets the caller _exit().
void WriteSpawnError(int fd, const SpawnError& error)
{
    const char* buf = reinterpret_cast<const char*>(&error);
    size_t remaining = sizeof(error);
    while (remaining > 0) {
        const ssize_t n = ::write(fd, buf, remaining);
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        buf += n;
        remaining -= static_cast<size_t>(n);
    }
    if (remaining > 0) {
        // The parent's read end is gone (e.g. the parent exited before the
        // child could report), so the structured error can't be delivered.
        // Leave a breadcrumb on stderr and exit. The exit code is irrelevant
        // here since no live parent remains to wait on it.
        ChildFail("SpawnProcess(child): failed and could not report error to parent\n");
    }
}

// Get rid of a child process the parent is abandoning because SpawnProcess is
// about to throw, so it is not left behind as a zombie. The child may still be
// alive, so kill it first: waiting without that could block for as long as the
// spawned program runs.
void KillAndReapChild(ProcessId pid)
{
    (void)::kill(pid, SIGKILL);
    while (::waitpid(pid, /*status=*/nullptr, /*options=*/0) == -1 && errno == EINTR) {}
}

//! Call SocketPair() and take ownership of the descriptors, so they are closed
//! if an exception is thrown before they are released.
std::array<kj::AutoCloseFd, 2> OwnedSocketPair()
{
    const auto fds{SocketPair()};
    return {kj::AutoCloseFd{fds[0]}, kj::AutoCloseFd{fds[1]}};
}
#else
//! Start an overlapped operation on a pipe and wait until it completes or
//! `process` exits, whichever happens first. Returns false if the process
//! exited first. `start` issues the operation (ConnectNamedPipe or WriteFile)
//! with the OVERLAPPED it is given. The OVERLAPPED lives in this function, so
//! if the process exits first or anything throws, the pending operation is
//! cancelled and waited for before returning, and the kernel is done with it.
bool PipeIoOrExit(HANDLE pipe, HANDLE event, HANDLE process, kj::FunctionParam<BOOL(OVERLAPPED&)> start, DWORD& transferred)
{
    KJ_WIN32(ResetEvent(event), "ResetEvent");
    OVERLAPPED ov{};
    ov.hEvent = event;
    transferred = 0;
    if (!start(ov)) {
        const DWORD err{GetLastError()};
        // ConnectNamedPipe reports a client that connected before the call
        // this way. There is no pending operation to wait for.
        if (err == ERROR_PIPE_CONNECTED) return true;
        if (err != ERROR_IO_PENDING) KJ_FAIL_WIN32("pipe I/O", err);
        bool completed{false};
        KJ_DEFER(if (!completed) {
            DWORD cancelled;
            CancelIoEx(pipe, &ov);
            GetOverlappedResult(pipe, &ov, &cancelled, /*bWait=*/TRUE);
        });
        HANDLE objects[2]{event, process};
        const DWORD result{WaitForMultipleObjects(2, objects, /*bWaitAll=*/FALSE, /*dwMilliseconds=*/INFINITE)};
        KJ_WIN32(result != WAIT_FAILED, "WaitForMultipleObjects failed");
        if (result != WAIT_OBJECT_0) return false;
        completed = true;
    }
    KJ_WIN32(GetOverlappedResult(pipe, &ov, &transferred, /*bWait=*/FALSE), "pipe I/O failed");
    return true;
}
#endif

} // namespace

// Copied from https://github.com/bitcoin/bitcoin/blob/d3e40af2597/src/util/threadnames.cpp#L21-L36
void SetOsThreadName(const char* name)
{
#if defined(PR_SET_NAME)
    // Only the first 15 characters are used (16 - NUL terminator)
    ::prctl(PR_SET_NAME, name, 0, 0, 0); // Linux
#elif defined(HAVE_PTHREAD_SETNAME_NP_3ARG)
    pthread_setname_np(pthread_self(), "%s", const_cast<char*>(name)); // NetBSD
#elif defined(HAVE_PTHREAD_SET_NAME_NP)
    pthread_set_name_np(pthread_self(), name); // FreeBSD, OpenBSD, DragonFly
#elif defined(HAVE_PTHREAD_SETNAME_NP_2ARG)
    pthread_setname_np(pthread_self(), name); // illumos (glibc also has this, but Linux uses PR_SET_NAME above, which truncates long names instead of failing)
#elif defined(__APPLE__)
    pthread_setname_np(name); // macOS
#else
    // Prevent warnings for unused parameters...
    (void)name;
#endif
}

std::string ThreadName(const char* exe_name)
{
    char thread_name[16] = {0};
#if defined(HAVE_PTHREAD_GETNAME_NP)
    pthread_getname_np(pthread_self(), thread_name, sizeof(thread_name));
#elif defined(HAVE_PTHREAD_GET_NAME_NP)
    pthread_get_name_np(pthread_self(), thread_name, sizeof(thread_name));
#endif

    std::ostringstream buffer;
    buffer << (exe_name ? exe_name : "") << "-" << _getpid() << "/";

    if (thread_name[0] != '\0') {
        buffer << thread_name << "-";
    }

    // Prefer platform specific thread ids over the standard C++11 ones because
    // the former are shorter and are the same as what gdb prints "LWP ...".
#ifdef __linux__
    buffer << syscall(SYS_gettid);
#elif defined(WIN32)
    buffer << GetCurrentThreadId();
#elif defined(HAVE_PTHREAD_THREADID_NP)
    uint64_t tid = 0;
    pthread_threadid_np(nullptr, &tid);
    buffer << tid;
#elif defined(HAVE_PTHREAD_GETTHREADID_NP)
    buffer << pthread_getthreadid_np();
#else
    buffer << std::this_thread::get_id();
#endif

    return std::move(buffer).str();
}

std::string LogEscape(const kj::StringTree& string, size_t max_size)
{
    std::string result;
    string.visit([&](const kj::ArrayPtr<const char>& piece) {
        if (result.size() > max_size) return;
        for (const char c : piece) {
            if (c == '\\') {
                result.append("\\\\");
            } else if (c < 0x20 || c > 0x7e) {
                char escape[4];
                snprintf(escape, sizeof(escape), "\\%02x", static_cast<unsigned char>(c));
                result.append(escape);
            } else {
                result.push_back(c);
            }
            if (result.size() > max_size) {
                result += "...";
                break;
            }
        }
    });
    return result;
}

//! Generate command line that the executable being invoked will split up using
//! the CommandLineToArgvW function, which expects arguments with spaces to be
//! quoted, quote characters to be backslash-escaped, and backslashes to also be
//! backslash-escaped, but only if they precede a quote character.
std::string CommandLineFromArgv(const std::vector<std::string>& argv)
{
    std::string out;
    for (const auto& arg : argv) {
        if (!out.empty()) out += ' ';
        if (!arg.empty() && arg.find_first_of(" \t\"") == std::string::npos) {
            // Argument has no quotes or spaces so escaping not necessary.
            out += arg;
        } else {
            out += '"'; // Start with a quote
            for (size_t i = 0; i < arg.size(); ++i) {
                if (arg[i] == '\\') {
                    // Count consecutive backslashes
                    size_t backslash_count = 0;
                    while (i < arg.size() && arg[i] == '\\') {
                        ++backslash_count;
                        ++i;
                    }
                    if (i < arg.size() && arg[i] == '"') {
                        // Backslashes before a quote need to be doubled
                        out.append(backslash_count * 2 + 1, '\\');
                        out.push_back('"');
                    } else if (i == arg.size()) {
                        // Backslashes at the end of the argument precede the
                        // closing quote added below, so also need to be doubled
                        out.append(backslash_count * 2, '\\');
                        --i; // Compensate for the outer loop's increment
                    } else {
                        // Otherwise, backslashes remain as-is
                        out.append(backslash_count, '\\');
                        --i; // Compensate for the outer loop's increment
                    }
                } else if (arg[i] == '"') {
                    // Escape double quotes with a backslash
                    out.push_back('\\');
                    out.push_back('"');
                } else {
                    out.push_back(arg[i]);
                }
            }
            out += '"'; // End with a quote
        }
    }
    return out;
}

std::tuple<ProcessId, SocketId> SpawnProcess(const std::function<std::vector<std::string>(std::string)>& spawn_argv)
{
#ifndef WIN32
    auto fds{OwnedSocketPair()};
    // Only used for the child to report errors back to the parent, so a one-way
    // pipe would be sufficient, but reuse the existing SocketPair() helper.
    auto error_fds{OwnedSocketPair()};

    // Evaluate the callback and build the argv array before forking.
    //
    // The parent process may be multi-threaded and holding internal library
    // locks at fork time. In that case, running code that allocates memory or
    // takes locks in the child between fork() and exec() can deadlock
    // indefinitely. Precomputing arguments in the parent avoids this.
    const std::vector<std::string> args{spawn_argv(std::to_string(fds[0].get()))};
    const std::vector<char*> argv{MakeArgv(args)};

    ProcessId pid = fork();
    if (pid == -1) {
        const int err = errno;
        throw std::system_error(err, std::system_category(), "fork");
    }
    // The child never runs the AutoCloseFd destructors, because it only
    // leaves via execvp() or _exit().
    //
    // Parent process closes the descriptor for socket 0, child closes the
    // descriptor for socket 1. On failure, the parent throws, but the child
    // must _exit(126) (post-fork child must not throw).
    if (close(pid ? fds[0].release() : fds[1].get()) != 0) {
        const int err = errno;
        if (pid) {
            KillAndReapChild(pid);
            throw std::system_error(err, std::system_category(), "close");
        }
        WriteSpawnError(error_fds[0].get(), {.which = SpawnErrorOp::CLOSE, .err = err});
        _exit(126);
    }

    if (!pid) {
        // Child process must close all potentially open descriptors, except
        // socket 0 and the error-reporting socket 0. Do not throw, allocate, or
        // do non-fork-safe work here.
        const int maxFd = MaxFd();
        for (int fd = 3; fd < maxFd; ++fd) {
            if (fd != fds[0].get() && fd != error_fds[0].get()) {
                close(fd);
            }
        }

        // Clear FD_CLOEXEC on socket 0 so it survives exec. Doing this here
        // rather than in the parent before forking avoids a window where a
        // concurrent fork in another thread would leak the descriptor into an
        // unrelated child process (which would not clear it).
        // fcntl is async-signal-safe.
        const int fds0_flags = fcntl(fds[0].get(), F_GETFD);
        if (fds0_flags == -1 || fcntl(fds[0].get(), F_SETFD, fds0_flags & ~FD_CLOEXEC) == -1) {
            const int err = errno;
            WriteSpawnError(error_fds[0].get(), {.which = SpawnErrorOp::FCNTL, .err = err});
            _exit(126);
        }

        execvp(argv[0], argv.data());

        const int err = errno;
        WriteSpawnError(error_fds[0].get(), {.which = SpawnErrorOp::EXECVP, .err = err});
        _exit(127);
    }

    // Close the parent's copy of the child's write end.
    if (close(error_fds[0].release()) != 0) {
        const int err = errno;
        KillAndReapChild(pid);
        throw std::system_error(err, std::system_category(), "close");
    }

    const std::optional<SpawnError> error{ReadSpawnResult(error_fds[1].get())};
    (void)close(error_fds[1].release());
    if (error) {
        KillAndReapChild(pid);
        throw std::system_error(error->err, std::system_category(), SpawnErrorName(error->which));
    }
    return {pid, fds[1].release()};
#else
    auto fds{SocketPair()};

    // Create windows pipe to send socket over to child process.
    // FILE_FLAG_OVERLAPPED lets ConnectNamedPipe be used with
    // WaitForMultipleObjects so the parent detects child death instead of
    // blocking forever if the child exits without opening the pipe.
    static std::atomic<int> counter{1};
    std::string pipe_path{R"(\\.\pipe\mp-)" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(counter.fetch_add(1))};

    // Close both socket ends if any step below fails. The parent closes its
    // copy of the child's end (fds[0]) before returning, so track whether it
    // is still open.
    bool child_socket_open{true};
    KJ_ON_SCOPE_FAILURE({
        if (child_socket_open) closesocket(fds[0]);
        closesocket(fds[1]);
    });

    HANDLE pipe_handle{CreateNamedPipeA(pipe_path.c_str(), PIPE_ACCESS_OUTBOUND | FILE_FLAG_OVERLAPPED, PIPE_TYPE_MESSAGE | PIPE_WAIT, /*nMaxInstances=*/1, /*nOutBufferSize=*/0, /*nInBufferSize=*/0, /*nDefaultTimeOut=*/0, /*lpSecurityAttributes=*/nullptr)};
    KJ_WIN32(pipe_handle != INVALID_HANDLE_VALUE, "CreateNamedPipe failed");
    kj::AutoCloseHandle pipe{pipe_handle};

    // Start child process
    std::string cmd{CommandLineFromArgv(spawn_argv(pipe_path))};
    STARTUPINFOA si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    KJ_WIN32(CreateProcessA(/*lpApplicationName=*/nullptr, const_cast<char*>(cmd.c_str()), /*lpProcessAttributes=*/nullptr, /*lpThreadAttributes=*/nullptr, /*bInheritHandles=*/FALSE, /*dwCreationFlags=*/0, /*lpEnvironment=*/nullptr, /*lpCurrentDirectory=*/nullptr, &si, &pi), "CreateProcess failed");
    // If any step below fails, terminate the child and close its handle
    // instead of leaving it running with no way to wait on it, like
    // KillAndReapChild does on Unix.
    KJ_ON_SCOPE_FAILURE({
        TerminateProcess(pi.hProcess, 1);
        CloseHandle(pi.hProcess);
    });
    KJ_WIN32(CloseHandle(pi.hThread), "CloseHandle(hThread)");

    // Wait for the child to connect to the pipe, then send it a duplicate of
    // its socket end. Both waits also watch the child process handle, so
    // SpawnProcess fails instead of hanging if the child exits first.
    HANDLE event_handle{CreateEvent(/*lpEventAttributes=*/nullptr, /*bManualReset=*/TRUE, /*bInitialState=*/FALSE, /*lpName=*/nullptr)};
    KJ_WIN32(event_handle != nullptr, "CreateEvent failed");
    kj::AutoCloseHandle event{event_handle};
    DWORD transferred;
    KJ_REQUIRE(PipeIoOrExit(pipe, event, pi.hProcess, [&](OVERLAPPED& ov) { return ConnectNamedPipe(pipe, &ov); }, transferred),
               "child process exited before connecting to named pipe");

    // Duplicate socket for the child using its PID.
    WSAPROTOCOL_INFO info{};
    KJ_WINSOCK(WSADuplicateSocket(fds[0], pi.dwProcessId, &info), "WSADuplicateSocket failed");
    // Close the parent's copy of the child's socket end. Without this, the
    // parent holds fds[0] open indefinitely, so the peer socket (fds[1]) never
    // sees a disconnection when the child exits, resulting in hangs reading or
    // writing to fds[1].
    child_socket_open = false;
    CloseSocket(fds[0]);
    KJ_REQUIRE(PipeIoOrExit(pipe, event, pi.hProcess, [&](OVERLAPPED& ov) { return WriteFile(pipe, &info, sizeof(info), nullptr, &ov); }, transferred),
               "child process exited before reading from named pipe");
    KJ_REQUIRE(transferred == sizeof(info), "WriteFile(pipe): short write");

    return {pi.hProcess, fds[1]};
#endif
}

SocketId StartSpawned(const std::string& connect_info)
{
#ifndef WIN32
    try {
        return std::stoi(connect_info);
    } catch (const std::exception&) {
        throw std::system_error(EINVAL, std::system_category(),
            std::string("StartSpawned: invalid connect_info '") + connect_info + "'");
    }
#else
    HANDLE pipe = CreateFileA(connect_info.c_str(), /*dwDesiredAccess=*/GENERIC_READ, /*dwShareMode=*/0, /*lpSecurityAttributes=*/nullptr, /*dwCreationDisposition=*/OPEN_EXISTING, /*dwFlagsAndAttributes=*/0, /*hTemplateFile=*/nullptr);
    KJ_WIN32(pipe != INVALID_HANDLE_VALUE, "CreateFile(pipe) failed");

    WSAPROTOCOL_INFO info{};
    DWORD rd;
    KJ_WIN32(ReadFile(pipe, &info, sizeof(info), &rd, nullptr) && rd == sizeof(info), "ReadFile(pipe) failed");
    KJ_WIN32(CloseHandle(pipe), "CloseHandle(pipe)");

    WSADATA dontcare;
    if (int wsaErr = WSAStartup(MAKEWORD(2, 2), &dontcare)) KJ_FAIL_WIN32("WSAStartup()", wsaErr);

    SOCKET socket{WSASocket(FROM_PROTOCOL_INFO, FROM_PROTOCOL_INFO, FROM_PROTOCOL_INFO, &info, /*g=*/0, WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT)};
    KJ_WINSOCK(socket, "WSASocket(FROM_PROTOCOL_INFO) failed");
    return socket;
#endif
}

std::array<SocketId, 2> SocketPair()
{
#ifndef WIN32
    // Set FD_CLOEXEC atomically when possible. Setting it with fcntl() after
    // socketpair() leaves a window where a fork() in another thread can leak
    // the descriptors into an unrelated child process. SpawnProcess relies on
    // FD_CLOEXEC to close its error-reporting socket on successful exec, and
    // SOCK_CLOEXEC sets the same descriptor flag.
    int pair[2];
#ifdef SOCK_CLOEXEC
    KJ_SYSCALL(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair));
    return {pair[0], pair[1]};
#else
    KJ_SYSCALL(socketpair(AF_UNIX, SOCK_STREAM, 0, pair));
    kj::AutoCloseFd fd0{pair[0]}, fd1{pair[1]};
    KJ_SYSCALL(fcntl(fd0.get(), F_SETFD, FD_CLOEXEC));
    KJ_SYSCALL(fcntl(fd1.get(), F_SETFD, FD_CLOEXEC));
    return {fd0.release(), fd1.release()};
#endif
#else
    SOCKET pair[2];
    KJ_WINSOCK(kj::_::win32Socketpair(pair));
    return {pair[0], pair[1]};
#endif
}

void CloseSocket(SocketId socket)
{
#ifndef WIN32
    KJ_SYSCALL(close(socket));
#else
    KJ_WINSOCK(closesocket(socket));
#endif
}

ProcessId StartProcess(const std::vector<std::string>& args)
{
#ifndef WIN32
    const std::vector<char*> argv{MakeArgv(args)};
    ProcessId pid;
    if (int err = posix_spawnp(&pid, argv[0], nullptr, nullptr, argv.data(), ::environ)) {
        KJ_FAIL_SYSCALL("posix_spawnp", err, args.front());
    }
    return pid;
#else
    std::string cmd{CommandLineFromArgv(args)};
    STARTUPINFOA si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    KJ_WIN32(CreateProcessA(/*lpApplicationName=*/nullptr, const_cast<char*>(cmd.c_str()), /*lpProcessAttributes=*/nullptr, /*lpThreadAttributes=*/nullptr, /*bInheritHandles=*/FALSE, /*dwCreationFlags=*/0, /*lpEnvironment=*/nullptr, /*lpCurrentDirectory=*/nullptr, &si, &pi), "CreateProcess");
    KJ_WIN32(CloseHandle(pi.hThread), "CloseHandle(hThread)");
    return pi.hProcess;
#endif
}

int WaitProcess(ProcessId pid)
{
#ifndef WIN32
    int status;
    if (::waitpid(pid, &status, /*options=*/0) != pid) {
        throw std::system_error(errno, std::system_category(), "waitpid");
    }
    return status;
#else
    DWORD result{WaitForSingleObject(pid, /*dwMilliseconds=*/INFINITE)};
    if (result != WAIT_OBJECT_0) KJ_FAIL_WIN32("WaitForSingleObject(child)", GetLastError());
    KJ_WIN32(GetExitCodeProcess(pid, &result), "GetExitCodeProcess");
    KJ_WIN32(CloseHandle(pid), "CloseHandle(process)");
    return result;
#endif
}

} // namespace mp
