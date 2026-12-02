// Copyright (c) 2024-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_INTERFACES_TYPES_H
#define BITCOIN_INTERFACES_TYPES_H

#include <uint256.h>

#include <version>

#ifdef __cpp_lib_jthread
#include <stop_token>
#else
#include <condition_variable>
#include <list>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>
#endif

namespace interfaces {

//! Hash/height pair to help track and identify blocks.
struct BlockRef {
    uint256 hash;
    int height = -1;
};

//! Token types used to allow callers to interrupt a method call.
//! When building with a standard library that supports `std::stop_token`
//! (__cpp_lib_jthread), use those types directly. Otherwise, provide stub
//! classes that emulate the behavior of `stop_token`, `stop_source`, and
//! `stop_callback`.
#ifdef __cpp_lib_jthread
using StopToken = std::stop_token;
using StopSource = std::stop_source;
template <typename Fn>
class StopCallback : public std::stop_callback<Fn>
{
public:
    using std::stop_callback<Fn>::stop_callback;
};
#else
class StopState
{
public:
    struct Callback {
        virtual void run() = 0;

    protected:
        //! Not virtual because callbacks are never deleted through this type.
        ~Callback() = default;
    };

    bool RequestStop()
    {
        std::unique_lock<std::mutex> lock{m_mutex};
        if (m_stopped) return false;
        m_stopped = true;
        while (!m_callbacks.empty()) {
            m_running = m_callbacks.front();
            m_callbacks.pop_front();
            m_running_thread = std::this_thread::get_id();
            lock.unlock();
            m_running->run();
            lock.lock();
            m_running = nullptr;
            m_cv.notify_all();
        }
        return true;
    }

    //! Register callback, or run it now if stop was already requested.
    void Add(Callback& callback)
    {
        {
            const std::lock_guard<std::mutex> lock{m_mutex};
            if (!m_stopped) {
                m_callbacks.push_back(&callback);
                return;
            }
        }
        callback.run();
    }

    //! Unregister callback. If it is running on another thread, wait for it to
    //! return. If it is running on this thread, it is destroying itself.
    void Remove(Callback& callback)
    {
        std::unique_lock<std::mutex> lock{m_mutex};
        m_callbacks.remove(&callback);
        if (m_running == &callback && m_running_thread != std::this_thread::get_id()) {
            m_cv.wait(lock, [&] { return m_running != &callback; });
        }
    }

    bool Stopped()
    {
        const std::lock_guard<std::mutex> lock{m_mutex};
        return m_stopped;
    }

private:
    std::mutex m_mutex;
    std::condition_variable m_cv;
    bool m_stopped{false};
    std::list<Callback*> m_callbacks;
    Callback* m_running{nullptr};
    std::thread::id m_running_thread;
};

class StopToken
{
public:
    StopToken() = default;
    explicit StopToken(std::shared_ptr<StopState> state) : m_state{std::move(state)} {}
    //! Unlike std::stop_token, stop stays possible after every source is
    //! destroyed.
    bool stop_possible() const { return m_state != nullptr; }
    bool stop_requested() const { return m_state && m_state->Stopped(); }

    std::shared_ptr<StopState> m_state;
};

class StopSource
{
public:
    StopToken get_token() const { return StopToken{m_state}; }
    bool request_stop() { return m_state->RequestStop(); }

private:
    std::shared_ptr<StopState> m_state{std::make_shared<StopState>()};
};

template <typename Fn>
class StopCallback final : private StopState::Callback
{
public:
    template <typename F>
    StopCallback(const StopToken& token, F&& fn) : m_state{token.m_state}, m_fn{std::forward<F>(fn)}
    {
        if (m_state) m_state->Add(*this);
    }
    ~StopCallback()
    {
        if (m_state) m_state->Remove(*this);
    }
    StopCallback(const StopCallback&) = delete;
    StopCallback& operator=(const StopCallback&) = delete;

private:
    void run() override { m_fn(); }
    std::shared_ptr<StopState> m_state;
    Fn m_fn;
};
#endif

template <typename Fn>
StopCallback(const StopToken&, Fn) -> StopCallback<Fn>;

} // namespace interfaces

#endif // BITCOIN_INTERFACES_TYPES_H
