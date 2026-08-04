// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <mp/util.h>

#include <kj/common.h>
#include <kj/debug.h>
#include <kj/test.h>

#include <cerrno>
#include <chrono>
#include <compare>
#include <condition_variable>
#include <cstdlib>
#include <functional>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#ifndef WIN32
#include <csignal>
#include <fcntl.h>
#include <sys/wait.h>
#else
#include <atomic>
#endif

namespace mp {
namespace test {
namespace {

constexpr auto FAILURE_TIMEOUT = std::chrono::seconds{30};

#ifndef WIN32

// Poll for child process exit using waitpid(..., WNOHANG) until the child exits
// or timeout expires. Returns true if the child exited and status_out was set.
// Returns false on timeout or error.
static bool WaitPidWithTimeout(ProcessId pid, std::chrono::milliseconds timeout, int& status_out)
{
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        const int r = ::waitpid(pid, &status_out, WNOHANG);
        if (r == pid) return true;
        if (r == 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds{1});
            continue;
        }
        // waitpid error
        return false;
    }
    return false;
}

KJ_TEST("SpawnProcess does not run callback in child")
{
    // This test is designed to fail deterministically if spawn_argv is invoked
    // in the post-fork child: a mutex held by another parent thread at fork
    // time appears locked forever in the child.
    //
    // This test is Unix-only: Windows uses CreateProcess (not fork), so the
    // inherited-locked-mutex hazard does not apply there.
    std::mutex target_mutex;
    std::mutex control_mutex;
    std::condition_variable control_cv;
    bool locked{false};
    bool release{false};

    // Holds target_mutex until the releaser thread updates release
    std::thread locker([&] {
        std::unique_lock<std::mutex> target_lock(target_mutex);
        {
            std::scoped_lock g{control_mutex};
            locked = true;
        }
        control_cv.notify_one();

        std::unique_lock<std::mutex> control_lock(control_mutex);
        control_cv.wait(control_lock, [&] { return release; });
    });

    // Wait for target_mutex to be held by the locker thread.
    {
        std::unique_lock<std::mutex> l(control_mutex);
        control_cv.wait(l, [&] { return locked; });
    }

    // Release the lock shortly after SpawnProcess starts.
    std::thread releaser([&] {
        // In the unlikely event a CI machine overshoots this delay, a
        // regression could be missed. This is preferable to spurious
        // test failures.
        std::this_thread::sleep_for(std::chrono::milliseconds{50});
        {
            std::scoped_lock g{control_mutex};
            release = true;
        }
        control_cv.notify_one();
    });

    const auto [pid, socket]{SpawnProcess([&](std::string connect_info) -> std::vector<std::string> {
        // If this callback runs in the post-fork child, target_mutex appears
        // locked forever (the owning thread does not exist), so this deadlocks.
        std::scoped_lock g{target_mutex};
        return {"true", std::move(connect_info)};
    })};
    CloseSocket(socket);

    int status{0};
    // Give the child some time to exit. If it does not, terminate it and
    // reap it to avoid leaving a zombie behind.
    const bool exited{WaitPidWithTimeout(pid, FAILURE_TIMEOUT, status)};
    if (!exited) {
        ::kill(pid, SIGKILL);
        ::waitpid(pid, &status, /*options=*/0);
    }

    releaser.join();
    locker.join();

    KJ_EXPECT(exited, "Timeout waiting for child process to exit");
    KJ_EXPECT(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

KJ_TEST("SpawnProcess throws on execvp failure")
{
    try {
        SpawnProcess([&](std::string) -> std::vector<std::string> {
            return {"/nonexistent/binary"};
        });
        KJ_EXPECT(false, "expected SpawnProcess to throw");
    } catch (const std::system_error& e) {
        KJ_EXPECT(e.code().value() == ENOENT);
        KJ_EXPECT(std::string_view{e.what()}.find("execvp") != std::string_view::npos);
    }
}

KJ_TEST("SpawnProcess closes the socket passed to the callback when it throws")
{
    int callback_fd{-1};
    try {
        SpawnProcess([&](std::string connect_info) -> std::vector<std::string> {
            callback_fd = std::stoi(connect_info);
            throw std::runtime_error("callback failed");
        });
        KJ_EXPECT(false, "expected SpawnProcess to throw");
    } catch (const std::runtime_error& e) {
        KJ_EXPECT(std::string_view{e.what()} == "callback failed", e.what());
    }
    KJ_EXPECT(callback_fd >= 0);
    // The descriptor passed to the callback must have been closed.
    const int ret{::fcntl(callback_fd, F_GETFD)};
    const int err{errno};
    KJ_EXPECT(ret == -1 && err == EBADF, ret, err);
}
#else
KJ_TEST("SpawnProcess does not hang if child never connects to named pipe")
{
    // Without FILE_FLAG_OVERLAPPED on the named pipe, ConnectNamedPipe blocks
    // forever if the child exits without opening the pipe. Verify SpawnProcess
    // detects child exit and throws instead of hanging.
    //
    // Run in a detached thread so the test suite times out and reports a failure
    // instead of hanging indefinitely if the bug is reintroduced.
    std::atomic<bool> done{false};
    std::thread t([&done] {
        try {
            auto [process, socket]{SpawnProcess([](std::string) -> std::vector<std::string> {
                // A child that exits immediately without opening the named pipe.
                return {"cmd.exe", "/c", "exit 0"};
            })};
            CloseHandle(process);
            CloseSocket(socket);
        } catch (...) {
            // Throwing is the expected outcome; blocking forever is not.
        }
        done.store(true, std::memory_order_relaxed);
    });
    t.detach();

    const auto deadline{std::chrono::steady_clock::now() + FAILURE_TIMEOUT};
    while (!done.load(std::memory_order_relaxed) && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds{10});
    }
    KJ_EXPECT(done.load(std::memory_order_relaxed), "SpawnProcess hung waiting for child that never connected");
}
#endif
} // namespace
} // namespace test
} // namespace mp
