// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef MP_TEST_FOO_H
#define MP_TEST_FOO_H

#include <cassert>
#include <condition_variable>
#include <cstddef>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <memory_resource>
#include <mutex>
#include <optional>
#include <string>
#include <set>
#include <thread>
#include <unordered_set>
#include <utility>
#include <vector>
#include <version>

#ifdef __cpp_lib_jthread
#include <stop_token>
#endif

namespace mp {
namespace test {

#ifdef __cpp_lib_jthread
//! Token types used by the cancellation tests. They are the standard types
//! where the standard library provides them.
using StopToken = std::stop_token;
using StopSource = std::stop_source;
template <typename Fn>
class StopCallback : public std::stop_callback<Fn>
{
public:
    using std::stop_callback<Fn>::stop_callback;
};
#else
//! Minimal replacement for std::stop_token and related types, for standard
//! libraries that don't provide them, like libc++ 19. It shows how an
//! application can make its own token type cancelable, see the
//! CustomBuildExtraParam and CustomReadExtraParam overloads in foo-types.h.
//! Unlike std::stop_token, stop stays possible after every source is
//! destroyed.
class StopState
{
public:
    struct Callback
    {
        virtual void run() = 0;

    protected:
        //! Not virtual because callbacks are never deleted through this type.
        ~Callback() = default;
    };

    bool requestStop()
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
    void add(Callback& callback)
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
    void remove(Callback& callback)
    {
        std::unique_lock<std::mutex> lock{m_mutex};
        m_callbacks.remove(&callback);
        if (m_running == &callback && m_running_thread != std::this_thread::get_id()) {
            m_cv.wait(lock, [&] { return m_running != &callback; });
        }
    }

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
    bool stop_possible() const { return m_state != nullptr; }
    bool stop_requested() const
    {
        if (!m_state) return false;
        const std::lock_guard<std::mutex> lock{m_state->m_mutex};
        return m_state->m_stopped;
    }
    std::shared_ptr<StopState> m_state;
};

class StopSource
{
public:
    StopToken get_token() const { return StopToken{m_state}; }
    bool request_stop() { return m_state->requestStop(); }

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
        if (m_state) m_state->add(*this);
    }
    ~StopCallback()
    {
        if (m_state) m_state->remove(*this);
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

//! Hash function used to test std::unordered_set with a custom hash.
struct FooHash
{
    size_t operator()(const std::string& str) const { return str.size(); }
};

struct FooStruct
{
    std::string name;
    std::set<int> set_int;
    std::vector<bool> vector_bool;
    std::optional<int> optional_int;
    std::unordered_set<int> unordered_set_int;
    std::map<std::string, int> map_string_int;
    // Containers with non-default comparator, allocator, and hash types.
    std::set<int, std::greater<>> set_int_desc;
    std::pmr::vector<int> pmr_vector_int;
    std::unordered_set<std::string, FooHash> unordered_set_string_hash;
    std::map<std::string, int, std::greater<>> map_string_int_desc;
};

enum class FooEnum : uint8_t { ONE = 1, TWO = 2, };

struct FooCustom
{
    std::string v1;
    int v2;
    std::vector<int> v3;
};

struct FooEmpty
{
};

struct FooMessage
{
    std::string message;
};

struct FooMutable
{
    std::string message;
};

using FooData = std::vector<char>;
using FooDataRef = std::shared_ptr<const FooData>;

class FooCallback
{
public:
    virtual ~FooCallback() = default;
    virtual int call(int arg) = 0;
};

class ExtendedCallback : public FooCallback
{
public:
    virtual int callExtended(int arg) = 0;
};

//! C++ class wrapped by the FlatCallback capnp interface, which inherits its
//! call method from the CallbackBase capnp interface. Unlike ExtendedCallback,
//! there is no C++ base class corresponding to the capnp base interface.
class FlatCallback
{
public:
    virtual ~FlatCallback() = default;
    virtual int call(int arg) = 0;
    virtual int callExtended(int arg) = 0;
};

class FooInit
{
};

//! A second, arbitrary interface used to test returning a
//! list of interface objects.
class Bar
{
public:
    virtual ~Bar() = default;
    virtual int value() = 0;
};

//! Concrete Bar that returns a fixed value, used by listBars tests.
class SimpleBar : public Bar
{
public:
    explicit SimpleBar(int value) : m_value(value) {}
    int value() override { return m_value; }
    int m_value;
};

class FooImplementation
{
public:
    int add(int a, int b) { return a + b; }
    void addOut(int a, int b, int& out) { out = a + b; }
    void addInOut(int x, int& sum) { sum += x; }
    int mapSize(const std::map<std::string, std::string>& map) { return map.size(); }
    FooStruct pass(FooStruct foo) { return foo; }
    [[noreturn]] void raise(FooStruct foo) { throw foo; }
    void initThreadMap() {}
    int callback(FooCallback& callback, int arg) { return callback.call(arg); }
    int callbackUnique(std::unique_ptr<FooCallback> callback, int arg) { return callback->call(arg); }
    int callbackShared(std::shared_ptr<FooCallback> callback, int arg) { return callback->call(arg); } // NOLINT(performance-unnecessary-value-param)
    void saveCallback(std::shared_ptr<FooCallback> callback) { m_callback = std::move(callback); }
    int callbackSaved(int arg) { return m_callback->call(arg); }
    int callbackExtended(ExtendedCallback& callback, int arg) { return callback.callExtended(arg); }
    int callbackFlat(FlatCallback& callback, int arg) { return callback.call(arg) + callback.callExtended(arg); }
    FooCustom passCustom(FooCustom foo) { return foo; }
    FooEmpty passEmpty(FooEmpty foo) { return foo; }
    FooData passData(FooData foo) { return foo; }
    FooMessage passMessage(FooMessage foo) { foo.message += " call"; return foo; }
    void passMutable(FooMutable& foo) { foo.message += " call"; }
    FooEnum passEnum(FooEnum foo) { return foo; }
    double passDouble(double value) { return value; }
    int passFn(std::function<int()> fn) { return fn(); }
    int passExtra(int arg, int extra) { return arg + extra; }
    int passExtras(int arg, int first, int second) { return arg + first * 10 + second; }
    bool passStopToken(StopToken stop_token) { return stop_token.stop_possible(); }
    std::vector<FooDataRef> passDataPointers(std::vector<FooDataRef> values) { return values; }
    std::vector<std::unique_ptr<Bar>> listBars(int n)
    {
        std::vector<std::unique_ptr<Bar>> result;
        result.reserve(n);
        for (int i = 0; i < n; ++i) result.push_back(std::make_unique<SimpleBar>(i));
        return result;
    }
    std::shared_ptr<FooCallback> m_callback;
    void callFn() { assert(m_fn); m_fn(); }
    void callFnAsync() { assert(m_fn); m_fn(); }
    int callIntFnAsync(int arg) { assert(m_int_fn); return m_int_fn(arg); }
    FooMessage callMessageAsync() { assert(m_fn); m_fn(); return {}; }
    void callCancelFnAsync(StopToken stop_token)
    {
        assert(m_stop_fn);
        m_stop_fn(std::move(stop_token));
    }
    std::function<void()> m_fn;
    std::function<int(int)> m_int_fn;
    std::function<void(StopToken)> m_stop_fn;
};

} // namespace test
} // namespace mp

#endif // MP_TEST_FOO_H
