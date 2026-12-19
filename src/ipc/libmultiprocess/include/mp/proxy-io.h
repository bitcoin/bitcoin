// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef MP_PROXY_IO_H
#define MP_PROXY_IO_H

#include <mp/proxy.h>
#include <mp/util.h>

#include <mp/proxy.capnp.h>

#include <capnp/rpc-twoparty.h>

#include <any>
#include <assert.h>
#include <algorithm>
#include <condition_variable>
#include <cstdlib>
#include <functional>
#include <kj/function.h>
#include <kj/io.h>
#include <kj/tuple.h> // IWYU pragma: export
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <sstream>
#include <string>
#include <thread>

namespace mp {
struct ThreadContext;
struct Listener;

struct InvokeContext
{
    Connection& connection;
};

struct ClientInvokeContext : InvokeContext
{
    ThreadContext& thread_context;
    ClientInvokeContext(Connection& conn, ThreadContext& thread_context)
        : InvokeContext{conn}, thread_context{thread_context}
    {
    }
};

template <typename ProxyServer, typename CallContext_>
struct ServerInvokeContext : InvokeContext
{
    using CallContext = CallContext_;

    ProxyServer& proxy_server;
    CallContext& call_context;
    int req;
    //! For IPC methods that execute asynchronously, not on the event-loop
    //! thread: lock preventing the event-loop thread from freeing the params or
    //! results structs if the request is canceled while the worker thread is
    //! reading params (`call_context.getParams()`) or writing results
    //! (`call_context.getResults()`).
    Lock* cancel_lock{nullptr};
    //! For IPC methods that execute asynchronously, not on the event-loop
    //! thread, this is set to true if the IPC call was canceled by the client
    //! or canceled by a disconnection. If the call runs on the event-loop
    //! thread, it can't be canceled. This should be accessed with cancel_lock
    //! held if it is not null, since in the asynchronous case it is accessed
    //! from multiple threads.
    bool request_canceled{false};

    ServerInvokeContext(ProxyServer& proxy_server, CallContext& call_context, int req)
        : InvokeContext{*proxy_server.m_context.connection}, proxy_server{proxy_server}, call_context{call_context}, req{req}
    {
    }

    //! Call fn() with cancel_lock released, so the event loop thread can
    //! handle a cancellation while fn() runs, and reacquire it afterwards.
    //!
    //! Use this for code that can wait for the event loop thread
    //! (EventLoop::sync(), a remote call, destroying a ProxyClient), because
    //! the event loop thread locks cancel_lock's mutex to cancel the request,
    //! so waiting for it with the lock held can deadlock. fn() must not access
    //! the request's params or results structs (call_context.getParams() and
    //! getResults()) from this thread, because the event loop thread can free
    //! them while the lock is released.
    //!
    //! After reacquiring the lock, throw InterruptException if the request was
    //! canceled, so the caller stops instead of accessing the freed structs. If
    //! fn() itself threw, the InterruptException takes precedence over its
    //! exception, which could not be returned to the canceled caller anyway.
    template <typename Fn>
    decltype(auto) unlocked(Fn&& fn)
    {
        if (!cancel_lock) return std::forward<Fn>(fn)();
        cancel_lock->m_lock.unlock();
        return TryFinally(std::forward<Fn>(fn), [&] {
            cancel_lock->m_lock.lock();
            if (request_canceled) throw InterruptException{"canceled"};
        });
    }
};

template <typename Interface, typename Params, typename Results>
using ServerContext = ServerInvokeContext<ProxyServer<Interface>, ::capnp::CallContext<Params, Results>>;

template <>
struct ProxyClient<Thread> : public ProxyClientBase<Thread, ::capnp::Void>
{
    using ProxyClientBase::ProxyClientBase;
    // https://stackoverflow.com/questions/22357887/comparing-two-mapiterators-why-does-it-need-the-copy-constructor-of-stdpair
    ProxyClient(const ProxyClient&) = delete;
    ~ProxyClient();

    //! Reference to callback function that is run if there is a sudden
    //! disconnect and the Connection object is destroyed before this
    //! ProxyClient<Thread> object. The callback will destroy this object and
    //! remove its entry from the thread's request_threads or callback_threads
    //! map. It will also reset m_disconnect_cb so the destructor does not
    //! access it. In the normal case where there is no sudden disconnect, the
    //! destructor will unregister m_disconnect_cb so the callback is never run.
    //! Since this variable is accessed from multiple threads, accesses should
    //! be guarded with the associated Waiter::m_mutex.
    std::optional<CleanupIt> m_disconnect_cb;
};

template <>
struct ProxyServer<Thread> final : public Thread::Server
{
public:
    ProxyServer(Connection& connection, ThreadContext& thread_context, std::thread&& thread);
    ~ProxyServer();
    kj::Promise<void> getName(GetNameContext context) override;

    //! Run a callback function fn returning T on this thread. The function will
    //! be queued and executed as soon as the thread is idle, and when fn
    //! returns, the promise returned by this method will be fulfilled with the
    //! value fn returned.
    template<typename T, typename Fn>
    kj::Promise<T> post(Fn&& fn);

    EventLoopRef m_loop;
    ThreadContext& m_thread_context;
    std::thread m_thread;
    //! Promise signaled when m_thread_context.waiter is ready and there is no
    //! post() callback function waiting to execute.
    kj::Promise<void> m_thread_ready{kj::READY_NOW};
};

//! Handler for kj::TaskSet failed task events.
class LoggingErrorHandler : public kj::TaskSet::ErrorHandler
{
public:
    LoggingErrorHandler(EventLoop& loop) : m_loop(loop) {}
    void taskFailed(kj::Exception&& exception) override;
    EventLoop& m_loop;
};

//! Log flags. Update stringify function if changed!
enum class Log {
    Trace = 0,
    Debug,
    Info,
    Warning,
    Error,
    Raise,
};

kj::StringPtr KJ_STRINGIFY(Log flags);

struct LogMessage {

    //! Message to be logged
    std::string message;

    //! The severity level of this message
    Log level;
};

using LogFn = std::function<void(LogMessage)>;

struct LogOptions {

    //! External logging callback.
    LogFn log_fn;

    //! Maximum number of characters to use when representing
    //! request and response structs as strings.
    size_t max_chars{200};

    //! Messages with a severity level less than log_level will not be
    //! reported.
    Log log_level{Log::Trace};
};

class Logger
{
public:
    Logger(const LogOptions& options, Log log_level) : m_options(options), m_log_level(log_level) {}

    Logger(Logger&&) = delete;
    Logger& operator=(Logger&&) = delete;
    Logger(const Logger&) = delete;
    Logger& operator=(const Logger&) = delete;

    ~Logger() noexcept(false)
    {
        if (enabled()) m_options.log_fn({std::move(m_buffer).str(), m_log_level});
    }

    template <typename T>
    friend Logger& operator<<(Logger& logger, T&& value)
    {
        if (logger.enabled()) logger.m_buffer << std::forward<T>(value);
        return logger;
    }

    template <typename T>
    friend Logger& operator<<(Logger&& logger, T&& value)
    {
        return logger << std::forward<T>(value);
    }

    explicit operator bool() const
    {
        return enabled();
    }

private:
    bool enabled() const
    {
        return m_options.log_fn && m_log_level >= m_options.log_level;
    }

    const LogOptions& m_options;
    Log m_log_level;
    std::ostringstream m_buffer;
};

#define MP_LOGPLAIN(loop, ...) if (mp::Logger logger{(loop).m_log_opts, __VA_ARGS__}; logger) logger

#define MP_LOG(loop, ...) MP_LOGPLAIN(loop, __VA_ARGS__) << "{" << LongThreadName((loop).m_exe_name) << "} "

std::string LongThreadName(const char* exe_name);

//! Wrap a socket file descriptor as an async stream, taking ownership of the fd.
Stream MakeStream(EventLoop&loop, SocketId socket);

//! Event loop implementation.
//!
//! Cap'n Proto threading model is very simple: all I/O operations are
//! asynchronous and must be performed on a single thread. This includes:
//!
//! - Code starting an asynchronous operation (calling a function that returns a
//!   promise object)
//! - Code notifying that an asynchronous operation is complete (code using a
//!   fulfiller object)
//! - Code handling a completed operation (code chaining or waiting for a promise)
//!
//! All of this code needs to access shared state, and there is no mutex that
//! can be acquired to lock this state because Cap'n Proto
//! assumes it will only be accessed from one thread. So all this code needs to
//! actually run on one thread, and the EventLoop::loop() method is the entry point for
//! this thread. ProxyClient and ProxyServer objects that use other threads and
//! need to perform I/O operations post to this thread using the
//! EventLoop::sync() method.
//!
//! Specifically, because ProxyClient methods can be called from arbitrary
//! threads, and ProxyServer methods can run on arbitrary threads, ProxyClient
//! methods use the EventLoop thread to send requests, and ProxyServer methods
//! use the thread to return results.
//!
//! Based on https://groups.google.com/d/msg/capnproto/TuQFF1eH2-M/g81sHaTAAQAJ
class EventLoop
{
public:
    //! Construct event loop object with default logging options.
    EventLoop(const char* exe_name, LogFn log_fn, void* context = nullptr)
        : EventLoop(exe_name, LogOptions{std::move(log_fn)}, context){}

    //! Construct event loop object with specified logging options.
    EventLoop(const char* exe_name, LogOptions log_opts, void* context = nullptr);

    //! Backwards-compatible constructor for previous (deprecated) logging callback signature
    EventLoop(const char* exe_name, std::function<void(bool, std::string)> old_callback, void* context = nullptr)
        : EventLoop(exe_name,
                LogFn{[old_callback = std::move(old_callback)](LogMessage log_data) {old_callback(log_data.level == Log::Raise, std::move(log_data.message));}},
                context){}

    ~EventLoop();

    //! Run event loop. Does not return until shutdown. This should only be
    //! called once from the m_thread_id thread. This will block until the
    //! m_num_refs reference count drops to 0 and there are no pending async
    //! cleanup functions. This only happens once and loop() returns right
    //! after, so new EventLoopRef instances should only be created by code
    //! that already holds a reference, or is kept alive by one.
    void loop();

    //! Run function on event loop thread. Does not return until function completes.
    //! Must be called while the loop() function is active, and the caller must
    //! prevent loop() from returning until sync() returns, normally by holding
    //! an EventLoopRef.
    void sync(kj::FunctionParam<void()> fn);

    //! Register cleanup function to run on asynchronous worker thread without
    //! blocking the event loop thread.
    void addAsyncCleanup(std::function<void()> fn);

    //! Start asynchronous worker thread if necessary. This is only done if
    //! there are ProxyServerBase::m_impl objects that need to be destroyed
    //! asynchronously, without tying up the event loop thread. This can happen
    //! when an interface does not declare a destroy() method that would allow
    //! the client to wait for the destructor to finish and run it on a
    //! dedicated thread. It can also happen whenever this is a broken
    //! connection and the client is no longer around to call the destructors
    //! and the server objects need to be garbage collected. In both cases, it
    //! is important that ProxyServer::m_impl destructors do not run on the
    //! eventloop thread because they may need it to do I/O if they perform
    //! other IPC calls.
    void startAsyncThread() MP_REQUIRES(m_mutex);

    //! Check if loop should exit.
    bool done() const MP_REQUIRES(m_mutex);

    //! Type of m_incoming_connections list.
    using Connections = std::list<Connection>;

    //! View of incoming connections yielding Connection& for each entry.
    auto incomingConnections() { return std::views::all(m_incoming_connections); }

    //! Process name included in thread names so combined debug output from
    //! multiple processes is easier to understand.
    const char* m_exe_name;

    //! ID of the event loop thread
    std::thread::id m_thread_id = std::this_thread::get_id();

    //! Handle of an async worker thread. Joined on destruction. Unset if async
    //! method has not been called.
    std::thread m_async_thread;

    //! Callback functions to run on async thread.
    std::optional<CleanupList> m_async_fns MP_GUARDED_BY(m_mutex);

    //! Number of EventLoopRef instances referencing this event loop. This is a
    //! sum of the number of client and server objects (Connection, ProxyClient,
    //! ProxyServer) using the loop, plus a temporary reference held by the
    //! async thread while it runs each cleanup function, plus any references
    //! held by external code to keep the loop running. The loop() method exits
    //! when this count drops to 0 (and m_async_fns is empty).
    int m_num_refs MP_GUARDED_BY(m_mutex) = 0;

    //! Mutex guarding the reference count and async cleanup list.
    Mutex m_mutex;
    //! Condition variable used to wake up the async thread when a cleanup
    //! function is added or when loop() returns.
    std::condition_variable m_cv;

    //! Capnp IO context.
    kj::AsyncIoContext m_io_context;

    //! Executor for the event loop thread. sync() uses it to run functions on
    //! the event loop thread when called from other threads.
    const kj::Executor& m_executor;

    //! Promise that loop() waits on before returning. EventLoopRef::reset()
    //! fulfills it when done() becomes true.
    kj::PromiseCrossThreadFulfillerPair<void> m_stop_promise_fulfiller_pair;

    //! Capnp error handler. Needs to outlive m_task_set.
    LoggingErrorHandler m_error_handler{*this};

    //! Capnp list of pending promises.
    std::unique_ptr<kj::TaskSet> m_task_set;

    //! List of connections.
    Connections m_incoming_connections;

    //! Logging options
    LogOptions m_log_opts;

    //! External context pointer.
    void* m_context;

    //! Hook called when ProxyServer<ThreadMap>::makeThread() is called.
    std::function<void()> testing_hook_makethread;

    //! Hook called on the worker thread inside makeThread(), after the thread
    //! context is set up and thread_context promise is fulfilled, but before it
    //! starts waiting for requests.
    std::function<void()> testing_hook_makethread_created;

    //! Hook called on the worker thread when it starts to execute an async
    //! request. Used by tests to control timing or inject behavior at this
    //! point in execution.
    std::function<void()> testing_hook_async_request_start;

    //! Hook called on the worker thread just before returning results.
    std::function<void()> testing_hook_async_request_done;

    //! Hook called on the event loop thread when a client has connected.
    std::function<void()> testing_hook_connected;

    //! Hook called on the event loop thread when a client has disconnected.
    std::function<void()> testing_hook_disconnected;

    //! Hook called at the start of ~ProxyClient<Thread>, on whichever thread
    //! is destroying the object, with the object being destroyed. Used by
    //! tests to control timing during thread map teardown.
    std::function<void(ProxyClient<Thread>*)> testing_hook_thread_client_destroy;

    //! Miscellaneous testing hook. Called from various places with an
    //! argument identifying the call site (typically a string literal), so
    //! tests can control timing or inject behavior at specific points without
    //! requiring a dedicated hook for each one.
    std::function<void(std::any)> testing_hook_misc;
};

//! Single element task queue used to handle recursive capnp calls. (If the
//! server makes a callback into the client in the middle of a request, while the client
//! thread is blocked waiting for server response, this is what allows the
//! client to run the request in the same thread, the same way code would run in a
//! single process, with the callback sharing the same thread stack as the original
//! call.) To support this, the clientInvoke function calls Waiter::wait() to
//! block the client IPC thread while initial request is in progress. Then if
//! there is a callback, it is executed with Waiter::post().
//!
//! The Waiter class is also used server-side by `ProxyServer<Thread>::post()`
//! to execute IPC calls on worker threads.
struct Waiter
{
    Waiter() = default;

    template <typename Fn>
    bool post(Fn&& fn)
    {
        const Lock lock(m_mutex);
        if (m_fn) return false;
        m_fn = std::forward<Fn>(fn);
        m_cv.notify_all();
        return true;
    }

    template <class Predicate>
    void wait(Lock& lock, Predicate pred) MP_REQUIRES(m_mutex)
    {
        m_cv.wait(lock.m_lock, [&]() MP_REQUIRES(m_mutex) {
            // Important for this to be "while (m_fn)", not "if (m_fn)" to avoid
            // a lost-wakeup bug. A new m_fn and m_cv notification might be sent
            // after the fn() call and before the lock.lock() call in this loop
            // in the case where a capnp response is sent and a brand new
            // request is immediately received.
            while (m_fn) {
                auto fn = std::move(*m_fn);
                m_fn.reset();
                Unlock(lock, fn);
            }
            const bool done = pred();
            return done;
        });
    }

    //! Mutex mainly used internally by waiter class, but also used externally
    //! to guard access to related state. Specifically, since the thread_local
    //! ThreadContext struct owns a Waiter, the Waiter::m_mutex is used to guard
    //! access to other parts of the struct to avoid needing to deal with more
    //! mutexes than necessary.
    //!
    //! Lock order: this mutex can be held at the same time as
    //! EventLoop::m_mutex as long as Waiter::m_mutex is locked first and
    //! EventLoop::m_mutex is locked second. ~ProxyServer<Thread> locks them
    //! in this order on the event loop thread: it clears the thread maps with
    //! Waiter::m_mutex held, and destroying the ProxyClient<Thread> objects in
    //! them releases EventLoopRef references, which locks EventLoop::m_mutex.
    //! No code locks them in the reverse order.
    //!
    //! Blocking rule: a thread other than the event loop thread must not hold
    //! this mutex while calling EventLoop::sync(). sync() blocks until the
    //! event loop thread runs the function, and the event loop thread locks
    //! Waiter::m_mutex itself (in SetThread and its disconnect callback,
    //! Waiter::post, and ~ProxyServer<Thread>), so holding the mutex across
    //! the call could deadlock. This is why ~ThreadContext releases the mutex
    //! before destroying ProxyClient<Thread> objects, whose destructor calls
    //! EventLoop::sync().
    Mutex m_mutex;
    std::condition_variable m_cv MP_GUARDED_BY(m_mutex);
    std::optional<kj::Function<void()>> m_fn MP_GUARDED_BY(m_mutex);
};

//! Counter tracking the number of live ProxyServer objects associated with a
//! Connection, used to wait for a disconnected connection's server side to
//! become quiescent.
//!
//! This count is non-zero as long as the client is holding any object handles
//! or as long as any server methods are running, even after the client has
//! disconnected or freed all its handles. When this is zero it means no more
//! ProxyServer method calls can originate from the connection and it is safe to
//! free any resources accessed through the connection.
//!
//! Why counting live server objects is a valid "no server call body running"
//! signal: a ProxyServer object is reference counted and is not destroyed
//! until its outstanding calls finish. Cap'n Proto keeps the target capability
//! alive for the duration of a call, and the mp.Context PassField overload and
//! ProxyServer<Thread>::post() additionally pin it (self = thisCap()) until
//! the call body running on a worker thread completes and its result is
//! delivered. So "object destroyed" implies "its call bodies finished", and a
//! connection whose live-object count reached zero after a disconnect has no
//! server code running. This matters because disconnecting only cancels the
//! KJ promise of an in-flight call; it does not interrupt a call body that
//! was already dispatched to a worker thread (see Connection::disconnect).
//!
//! The counter is held via shared_ptr by the Connection and by every
//! ProxyServer object created for the connection, because a ProxyServer
//! object kept alive by an in-flight call can outlive the Connection (see
//! ~ProxyServerBase), and its destructor must decrement state that is still
//! valid.
//!
//! ProxyServer<Thread> and ProxyServer<ThreadMap> are separate
//! specializations (not ProxyServerBase instances) and are intentionally not
//! counted: every application method body runs on an interface ProxyServer,
//! which is counted and stays alive for the duration of the body, so counting
//! those is sufficient.
struct ServerObjectTracker
{
    //! Called from the ProxyServerBase constructor (on the event loop thread).
    void addServerObject()
    {
        const Lock lock(m_mutex);
        m_count += 1;
    }

    //! Called from the ProxyServerBase destructor (on the event loop thread).
    void removeServerObject()
    {
        {
            const Lock lock(m_mutex);
            assert(m_count > 0);
            m_count -= 1;
        }
        m_cv.notify_all();
    }

    //! Return the current count. May be called from any thread.
    size_t pendingServerObjects() const
    {
        const Lock lock(m_mutex);
        return m_count;
    }

    //! Block until no server objects remain. Must NOT be called from the event
    //! loop thread: in-flight call bodies need the event loop to deliver their
    //! results before their server objects are destroyed, so blocking the loop
    //! here would deadlock.
    void waitDrained()
    {
        Lock lock(m_mutex);
        if (m_count != 0 && testing_hook_wait) testing_hook_wait();
        m_cv.wait(lock.m_lock, [this]() MP_REQUIRES(m_mutex) { return m_count == 0; });
    }

    mutable Mutex m_mutex;
    std::condition_variable m_cv;
    size_t m_count MP_GUARDED_BY(m_mutex){0};
    std::function<void()> testing_hook_wait;
};

//! Object holding network & rpc state associated with either an incoming server
//! connection, or an outgoing client connection. It must be created and destroyed
//! on the event loop thread.
//! In addition to Cap'n Proto state, it also holds lists of callbacks to run
//! when the connection is closed.
//!
//! Ownership: who frees a Connection depends on how it was created.
//!
//! - An incoming connection created by ServeStream() (including one accepted
//!   by ListenConnections()) is owned by EventLoop::m_incoming_connections.
//! - An outgoing connection created by ConnectStream() is owned by the
//!   returned ProxyClient.
//!
//! The destroy_connection option of these functions (true by default) says
//! whether the connection is freed automatically when it is disconnected. If
//! true, an onDisconnect handler frees it on an event loop turn after the
//! disconnect: an incoming connection is removed from m_incoming_connections,
//! and an outgoing one is deleted. If false, the connection is never freed
//! automatically, and the code that created it must free it by erasing it from
//! m_incoming_connections or deleting it.
//!
//! Either side can disconnect. When the peer disconnects, the connection is
//! torn down and then freed as described above. disconnect() does the same
//! from this side, so code that wants to close a connection only needs to call
//! disconnect(). disconnect() returns a tracker for waiting until in-flight
//! server calls finish, which stays valid after the connection is freed.
//! Destroying a connection directly also disconnects it.
//!
//! A connection that is disconnected but not freed yet (or ever, with
//! destroy_connection=false) holds no transport, RPC system, or worker
//! threads, so methods that perform I/O or make calls must not be used on it.
//! Calling disconnect() again is a no-op.
class Connection
{
public:
    Connection(EventLoop& loop, kj::Own<kj::AsyncIoStream>&& stream_)
        : m_loop(loop), m_stream(kj::mv(stream_)),
          m_network(std::in_place, *m_stream, ::capnp::rpc::twoparty::Side::CLIENT, ::capnp::ReaderOptions()),
          m_rpc_system(::capnp::makeRpcClient(*m_network)) {}
    Connection(EventLoop& loop,
        kj::Own<kj::AsyncIoStream>&& stream_,
        const std::function<::capnp::Capability::Client(Connection&)>& make_client)
        : m_loop(loop), m_stream(kj::mv(stream_)),
          m_network(std::in_place, *m_stream, ::capnp::rpc::twoparty::Side::SERVER, ::capnp::ReaderOptions()),
          m_rpc_system(::capnp::makeRpcServer(*m_network, make_client(*this))) {}

    //! Destroy the connection. Calls disconnect() if it has not been called
    //! already. Must be called from the event loop thread.
    ~Connection() noexcept(false);

    //! Handle for waiting until no server call body for a connection is still
    //! running (see ServerObjectTracker). It stays valid after the connection
    //! is destroyed.
    using Tracker = std::shared_ptr<ServerObjectTracker>;

    //! Disconnect from the peer: close the transport so the peer observes the
    //! disconnect, cancel in-flight calls, and run the connection's cleanup
    //! handlers. The connection is then freed the same way as after a remote
    //! disconnect (see the Connection class comment). Can be called while
    //! iterating over incomingConnections(). Must be called from the event loop
    //! thread. Idempotent, and called automatically by the destructor.
    //!
    //! A server method body already dispatched to a worker thread is not
    //! interrupted and runs to completion. To wait for those, call
    //! waitDrained() on the returned tracker from a thread other than the
    //! event loop thread, e.g.:
    //!
    //!     Connection::Tracker tracker;
    //!     loop.sync([&] { tracker = connection.disconnect(); });
    //!     tracker->waitDrained();
    //!
    //! Because the connection may be freed as soon as control returns to the
    //! event loop, use the returned tracker rather than the connection after
    //! calling disconnect().
    Tracker disconnect();

    //! Register a synchronous cleanup function to run on the event loop thread
    //! (with access to capnp thread-local variables) when the connection is
    //! disconnected -- for either a remote disconnect (the peer closes the
    //! connection) or a local one (the connection is torn down on this side).
    //! Contrast onDisconnect(), whose handler runs on a later event loop turn
    //! and is skipped if the connection is destroyed first. Returns a handle
    //! that can be passed to removeSyncCleanup() to unregister the function
    //! before it runs.
    CleanupIt addSyncCleanup(std::function<void()> fn);
    void removeSyncCleanup(CleanupIt it);

    //! Register a handler to run on the event loop thread when the connection
    //! is disconnected, either by the peer or locally with disconnect(). The
    //! handler runs at most once, on a later event loop turn, and only while
    //! this Connection is still alive: if the connection is destroyed before
    //! the handler runs, the handler is not called.
    template <typename F>
    void onDisconnect(F&& f)
    {
        // m_network->onDisconnect() fires both on a remote disconnect and on a
        // local one (disconnecting resets m_rpc_system, which drops capnp's
        // last reference to the network and fulfills the promise), so f runs
        // in both cases. The m_alive weak_ptr is expired when the Connection
        // is destroyed, so f is skipped if that happens before it runs. This
        // lets onDisconnect callbacks delete the Connection without a double
        // deletion.
        m_loop->m_task_set->add(m_network->onDisconnect().then(
            [f = std::forward<F>(f), alive = std::weak_ptr<void>(m_alive)]() mutable {
                if (!alive.expired()) f();
            }));
    }

    EventLoopRef m_loop;
    kj::Own<kj::AsyncIoStream> m_stream;
    //! Liveness token checked by onDisconnect() callbacks (see there).
    //! Could be dropped if Connection lifetime were reference-counted (#336).
    std::shared_ptr<void> m_alive{std::make_shared<char>()};
    //! Wrapped in std::optional so disconnect() can tear it down (along with
    //! the stream) to sever the transport while this object stays alive.
    //! Closing the stream is what makes the peer observe the disconnect: it
    //! reads EOF and fails its outstanding calls with DISCONNECTED errors.
    std::optional<::capnp::TwoPartyVatNetwork> m_network;

    //! Tracker for live ProxyServer objects associated with this connection,
    //! used by waitDrained(). Held via shared_ptr because ProxyServer objects
    //! kept alive by in-flight calls can outlive the Connection (see
    //! ServerObjectTracker and ~ProxyServerBase).
    //!
    //! Must be declared before m_rpc_system: constructing m_rpc_system runs
    //! the make_client callback, which creates the bootstrap (Init) server
    //! object, whose ProxyServerBase constructor registers itself with this
    //! tracker.
    std::shared_ptr<ServerObjectTracker> m_server_objects{std::make_shared<ServerObjectTracker>()};

    std::optional<::capnp::RpcSystem<::capnp::rpc::twoparty::VatId>> m_rpc_system;

    // ThreadMap interface client, used to create a remote server thread when an
    // client IPC call is being made for the first time from a new thread.
    ThreadMap::Client m_thread_map{nullptr};

    //! Collection of server-side IPC worker threads (ProxyServer<Thread> objects previously returned by
    //! ThreadMap.makeThread) used to service requests to clients.
    ::capnp::CapabilityServerSet<Thread> m_threads;

    //! A thread created by makePool with associated pending work queue. Vector is filled once by makePool() and never resized.
    struct PoolSlot {
        Thread::Client client;
        size_t depth{0};
    };
    std::vector<PoolSlot> m_thread_pool;

    //! Canceler for canceling promises that we want to discard when the
    //! connection is destroyed. This is used to interrupt method calls that are
    //! still executing at time of disconnection.
    kj::Canceler m_canceler;

    //! Cleanup functions to run if connection is broken unexpectedly.  List
    //! will be empty if all ProxyClient are destroyed cleanly before the
    //! connection is destroyed.
    CleanupList m_sync_cleanup_fns;
};

//! Vat id for server side of connection. Required argument to RpcSystem::bootStrap()
//!
//! "Vat" is Cap'n Proto nomenclature for a host of various objects that facilitates
//! bidirectional communication with other vats; it is often but not always 1-1 with
//! processes. Cap'n Proto doesn't reference clients or servers per se; instead everything
//! is just a vat.
//!
//! See also: https://github.com/capnproto/capnproto/blob/9021f0c722b36cb11e3690b0860939255ebad39c/c%2B%2B/src/capnp/rpc.capnp#L42-L56
struct ServerVatId
{
    ::capnp::word scratch[4]{};
    ::capnp::MallocMessageBuilder message{scratch};
    ::capnp::rpc::twoparty::VatId::Builder vat_id{message.getRoot<::capnp::rpc::twoparty::VatId>()};
    ServerVatId() { vat_id.setSide(::capnp::rpc::twoparty::Side::SERVER); }
};

template <typename Interface, typename Impl>
ProxyClientBase<Interface, Impl>::ProxyClientBase(typename Interface::Client client,
    Connection* connection,
    bool destroy_connection)
    : m_client(std::move(client)), m_context(connection)

{
    MP_LOG(*m_context.loop, Log::Debug) << "Creating " << CxxTypeName(*this) << " " << this;
    // Handler for the connection getting destroyed before this client object.
    auto disconnect_cb = m_context.connection->addSyncCleanup([this]() {
        // Release client capability by move-assigning to temporary.
        {
            typename Interface::Client(std::move(m_client));
        }
        Lock lock{m_context.loop->m_mutex};
        m_context.connection = nullptr;
    });

    // Two shutdown sequences are supported:
    //
    // - A normal sequence where client proxy objects are deleted by external
    //   code that no longer needs them
    //
    // - A garbage collection sequence where the connection or event loop shuts
    //   down while external code is still holding client references.
    //
    // The first case is handled here when m_context.connection is not null. The
    // second case is handled by the disconnect_cb function, which sets
    // m_context.connection to null so nothing happens here.
    m_context.cleanup_fns.emplace_front([this, destroy_connection, disconnect_cb]{
    {
        // If the capnp interface defines a destroy method, call it to destroy
        // the remote object, waiting for it to be deleted server side. If the
        // capnp interface does not define a destroy method, this will just call
        // an empty stub defined in the ProxyClientBase class and do nothing.
        // Exceptions are caught and logged rather than propagated because
        // ~ProxyClientBase is noexcept and the peer may be gone by the time
        // this runs.
        if (kj::runCatchingExceptions([&]{ Sub::destroy(*this); }) != nullptr) {
            MP_LOG(*m_context.loop, Log::Warning) << "Remote destroy call failed during cleanup. Continuing.";
        }

        // FIXME: Could just invoke removed addCleanup fn here instead of duplicating code
        m_context.loop->sync([&]() {
            // Remove disconnect callback on cleanup so it doesn't run and try
            // to access this object after it's destroyed. This call needs to
            // run inside loop->sync() on the event loop thread because
            // otherwise, if there were an ill-timed disconnect, the remote
            // disconnect handler could fire and delete the Connection object
            // before the removeSyncCleanup call.
            if (m_context.connection) m_context.connection->removeSyncCleanup(disconnect_cb);

            // Release client capability by move-assigning to temporary.
            {
                typename Interface::Client(std::move(m_client));
            }
            if (destroy_connection) {
                delete m_context.connection;
                m_context.connection = nullptr;
            }
        });
    }
    });
    // If construct() fails, run the cleanup functions before rethrowing,
    // because ~ProxyClientBase will not run for an object whose constructor
    // threw, and the connection would otherwise be leaked.
    try {
        Sub::construct(*this);
    } catch (...) {
        MP_LOG(*m_context.loop, Log::Debug) << "Cleaning up " << CxxTypeName(*this) << " " << this << " after construct() failure";
        CleanupRun(m_context.cleanup_fns);
        throw;
    }

    // If this client owns the connection, delete the connection on disconnect.
    if (destroy_connection) {
        m_context.loop->sync([&] {
            EventLoop& loop = *m_context.loop;
            Connection* connection = m_context.connection;
            connection->onDisconnect([&loop, connection] {
                MP_LOG(loop, Log::Warning) << "IPC client: unexpected network disconnect.";
                delete connection;
            });
        });
    }
}

template <typename Interface, typename Impl>
ProxyClientBase<Interface, Impl>::~ProxyClientBase() noexcept
{
    MP_LOG(*m_context.loop, Log::Debug) << "Cleaning up " << CxxTypeName(*this) << " " << this;
    CleanupRun(m_context.cleanup_fns);
    MP_LOG(*m_context.loop, Log::Debug) << "Destroying " << CxxTypeName(*this) << " " << this;
}

template <typename Interface, typename Impl>
ProxyServerBase<Interface, Impl>::ProxyServerBase(std::shared_ptr<Impl> impl, Connection& connection)
    : m_impl(std::move(impl)), m_context(&connection), m_server_objects(connection.m_server_objects)
{
    // Register this object with the connection's live-object tracker. This
    // runs on the event loop thread, so it is ordered before any connection
    // teardown (which also runs on the event loop thread): code that
    // disconnects the connection and then calls waitDrained() on its tracker is
    // guaranteed to see this object.
    m_server_objects->addServerObject();
    MP_LOG(*m_context.loop, Log::Debug) << "Creating " << CxxTypeName(*this) << " " << this;
    assert(m_impl);
}

//! ProxyServer destructor, called from the EventLoop thread by Cap'n Proto
//! garbage collection code after there are no more references to this object.
//! This will typically happen when the corresponding ProxyClient object on the
//! other side of the connection is destroyed. It can also happen earlier if the
//! connection is broken or destroyed. In the latter case this destructor will
//! typically be called inside m_rpc_system.reset() call in the ~Connection
//! destructor while the Connection object still exists. However, because
//! ProxyServer objects are refcounted, and the Connection object could be
//! destroyed while asynchronous IPC calls are still in-flight, it's possible
//! for this destructor to be called after the Connection object no longer
//! exists, so it is NOT valid to dereference the m_context.connection pointer
//! from this function.
template <typename Interface, typename Impl>
ProxyServerBase<Interface, Impl>::~ProxyServerBase()
{
    MP_LOG(*m_context.loop, Log::Debug) << "Cleaning up " << CxxTypeName(*this) << " " << this;
    if (m_impl) {
        // If impl is non-null at this point, it means no client is waiting for
        // the m_impl server object to be destroyed synchronously. This can
        // happen either if the interface did not define a "destroy" method (see
        // invokeDestroy method below), or if a destroy method was defined, but
        // the connection was broken before it could be called.
        //
        // In either case, be conservative and run the cleanup on an
        // asynchronous thread, to avoid destructors or cleanup functions
        // blocking or deadlocking the current EventLoop thread, since they
        // could be making IPC calls.
        //
        // Technically this is a little too conservative since if the interface
        // defines a "destroy" method, but the destroy method does not accept a
        // Context parameter specifying a worker thread, the cleanup method
        // would run on the EventLoop thread normally (when connection is
        // unbroken), but will not run on the EventLoop thread now (when
        // connection is broken). Probably some refactoring of the destructor
        // and invokeDestroy function is possible to make this cleaner and more
        // consistent.
        m_context.loop->addAsyncCleanup([impl=std::move(m_impl), fns=std::move(m_context.cleanup_fns)]() mutable {
            impl.reset();
            CleanupRun(fns);
        });
    }
    assert(m_context.cleanup_fns.empty());
    MP_LOG(*m_context.loop, Log::Debug) << "Destroying " << CxxTypeName(*this) << " " << this;
    // Deregister this object from the connection's live-object tracker,
    // through the shared m_server_objects handle since m_context.connection
    // may be dangling here (see comment above). Done at the end of the
    // destructor so a zero count means destruction fully completed. Note that
    // any m_impl destruction scheduled through addAsyncCleanup above is NOT
    // covered by the tracker: it runs later on the async cleanup thread, so
    // ServerObjectTracker::waitDrained() waits for server call bodies, not for
    // m_impl destructors.
    m_server_objects->removeServerObject();
}

//! If the capnp interface defined a special "destroy" method, as described the
//! ProxyClientBase class, this method will be called and synchronously destroy
//! m_impl before returning to the client.
//!
//! If the capnp interface does not define a "destroy" method, this will never
//! be called and the ~ProxyServerBase destructor will be responsible for
//! deleting m_impl asynchronously, whenever the ProxyServer object gets garbage
//! collected by Cap'n Proto.
//!
//! This method is called in the same way other proxy server methods are called,
//! via the serverInvoke function. Basically serverInvoke just calls this as a
//! substitute for a non-existent m_impl->destroy() method. If the destroy
//! method has any parameters or return values they will be handled in the
//! normal way by PassField/ReadField/BuildField functions. Particularly if a
//! Context.thread parameter was passed, this method will run on the worker
//! thread specified by the client. Otherwise it will run on the EventLoop
//! thread, like other server methods without an assigned thread.
//!
//! Non-libmultiprocess clients can send destroy while other requests are
//! running, so it is rejected in that case.
template <typename Interface, typename Impl>
void ProxyServerBase<Interface, Impl>::invokeDestroy()
{
    // A destroy request with an mp.Context runs on a worker thread and is
    // counted in m_active_calls itself.
    const int self_count{std::this_thread::get_id() == m_context.loop->m_thread_id ? 0 : 1};
    // Move m_impl out on the event loop thread, where serverInvoke checks it,
    // and destroy it after returning to this thread.
    std::shared_ptr<Impl> impl;
    m_context.loop->sync([&] {
        if (m_active_calls == self_count) impl = std::move(m_impl);
    });
    if (!impl) throw std::runtime_error("destroy called while other calls are in progress");
    impl.reset();
    CleanupRun(m_context.cleanup_fns);
}

//! Map from Connection to local or remote thread handle which will be used over
//! that connection. This map will typically only contain one entry, but can
//! contain multiple if a single thread makes IPC calls over multiple
//! connections. A std::optional value type is used to avoid the map needing to
//! be locked while ProxyClient<Thread> objects are constructed, see
//! ThreadContext "Synchronization note" below.
using ConnThreads = std::map<Connection*, std::optional<ProxyClient<Thread>>>;
using ConnThread = ConnThreads::iterator;

// Retrieve ProxyClient<Thread> object associated with this connection from a
// map, or create a new one and insert it into the map. Return map iterator and
// inserted bool.
std::tuple<ConnThread, bool> SetThread(GuardedRef<ConnThreads> threads, Connection* connection, const std::function<Thread::Client()>& make_thread);

//! The thread_local ThreadContext struct (see CurrentThread()) provides information
//! about individual threads and a way of communicating between them. Because
//! it's a thread local struct, each ThreadContext instance is initialized by
//! the thread that owns it.
//!
//! ThreadContext is used for any client threads created externally which make
//! IPC calls, and for server threads created by
//! ProxyServer<ThreadMap>::makeThread() which execute IPC calls for clients.
//!
//! In both cases, the struct holds information like the thread name, and a
//! Waiter object where the EventLoop can post incoming IPC requests to execute
//! on the thread. The struct also holds ConnThread maps associating the thread
//! with local and remote ProxyClient<Thread> objects.
struct ThreadContext
{
    //! Identifying string for debug.
    std::string thread_name;

    //! Waiter object used to allow remote clients to execute code on this
    //! thread. For server threads created by
    //! ProxyServer<ThreadMap>::makeThread(), this is initialized in that
    //! function. Otherwise, for client threads created externally, this is
    //! initialized the first time the thread tries to make an IPC call. Having
    //! a waiter is necessary for threads making IPC calls in case a server they
    //! are calling expects them to execute a callback during the call, before
    //! it sends a response.
    //!
    //! For IPC client threads, the Waiter pointer is never cleared and the Waiter
    //! just gets destroyed when the thread does. For server threads created by
    //! makeThread(), this pointer is set to null in the ~ProxyServer<Thread> as
    //! a signal for the thread to exit and destroy itself. In both cases, the
    //! same Waiter object is used across different calls and only created and
    //! destroyed once for the lifetime of the thread.
    std::unique_ptr<Waiter> waiter = nullptr;

    //! When client is making a request to a server, this is the
    //! `callbackThread` argument it passes in the request, used by the server
    //! in case it needs to make callbacks into the client that need to execute
    //! while the client is waiting. This will be set to a local thread object.
    //!
    //! Synchronization note: The callback_thread and request_thread maps are
    //! only ever accessed internally by this thread's destructor and externally
    //! by Cap'n Proto event loop threads. Since it's possible for IPC client
    //! threads to make calls over different connections that could have
    //! different event loops, these maps are guarded by Waiter::m_mutex in case
    //! different event loop threads add or remove map entries simultaneously.
    //! However, individual ProxyClient<Thread> objects in the maps will only be
    //! associated with one event loop and are used on that event loop's
    //! thread (through EventLoop::sync() when called from other threads). So
    //! Waiter::m_mutex does not need to be held while accessing individual
    //! ProxyClient<Thread> instances, and must be released before destroying
    //! one from a thread other than the event loop thread, because
    //! ~ProxyClient<Thread> calls EventLoop::sync() (see the blocking rule in
    //! the Waiter::m_mutex documentation).
    ConnThreads callback_threads MP_GUARDED_BY(waiter->m_mutex);

    //! When client is making a request to a server, this is the `thread`
    //! argument it passes in the request, used to control which thread on
    //! server will be responsible for executing it. If client call is being
    //! made from a local thread, this will be a remote thread object returned
    //! by makeThread. If a client call is being made from a thread currently
    //! handling a server request, this will be set to the `callbackThread`
    //! request thread argument passed in that request.
    //!
    //! Synchronization note: \ref callback_threads note applies here as well.
    ConnThreads request_threads MP_GUARDED_BY(waiter->m_mutex);

    //! Whether this thread is a capnp event loop thread. Not really used except
    //! to assert false if there's an attempt to execute a blocking operation
    //! which could deadlock the thread.
    bool loop_thread = false;

    //! Destructor which destroys the thread maps, coordinating with event
    //! loop threads that remove entries from them concurrently when
    //! connections are broken (see the code comment).
    ~ThreadContext();
};

template<typename T, typename Fn>
kj::Promise<T> ProxyServer<Thread>::post(Fn&& fn)
{
    auto ready = kj::newPromiseAndFulfiller<void>(); // Signaled when waiter is ready to post again.
    auto cancel_monitor_ptr = kj::heap<CancelMonitor>();
    CancelMonitor& cancel_monitor = *cancel_monitor_ptr;
    // Keep a reference to the ProxyServer<Thread> instance by assigning it to
    // the self variable. ProxyServer instances are reference-counted and if the
    // client drops its reference, this variable keeps the instance alive until
    // the thread finishes executing. The self variable needs to be destroyed on
    // the event loop thread so it is freed in a sync() call below.
    auto self = thisCap();
    auto ret = m_thread_ready.then([this, self = std::move(self), fn = std::forward<Fn>(fn), ready_fulfiller = kj::mv(ready.fulfiller), cancel_monitor_ptr = kj::mv(cancel_monitor_ptr)]() mutable {
        auto result = kj::newPromiseAndFulfiller<T>(); // Signaled when fn() is called, with its return value.
        bool posted = m_thread_context.waiter->post([this, self = std::move(self), fn = std::forward<Fn>(fn), ready_fulfiller = kj::mv(ready_fulfiller), result_fulfiller = kj::mv(result.fulfiller), cancel_monitor_ptr = kj::mv(cancel_monitor_ptr)]() mutable {
            // Fulfill ready.promise now, as soon as the Waiter starts executing
            // this lambda, so the next ProxyServer<Thread>::post() call can
            // immediately call waiter->post(). It is important to do this
            // before calling fn() because fn() can make an IPC call back to the
            // client, which can make another IPC call to this server thread.
            // (This typically happens when IPC methods take std::function
            // parameters.) When this happens the second call to the server
            // thread should not be blocked waiting for the first call.
            m_loop->sync([ready_fulfiller = kj::mv(ready_fulfiller)]() mutable {
                ready_fulfiller->fulfill();
                ready_fulfiller = nullptr;
            });
            std::optional<T> result_value;
            kj::Maybe<kj::Exception> exception{kj::runCatchingExceptions([&]{ result_value.emplace(fn(*cancel_monitor_ptr)); })};
            m_loop->sync([this, &result_value, &exception, self = kj::mv(self), result_fulfiller = kj::mv(result_fulfiller), cancel_monitor_ptr = kj::mv(cancel_monitor_ptr)]() mutable {
                // Destroy CancelMonitor here before fulfilling or rejecting the
                // promise so it doesn't get triggered when the promise is
                // destroyed.
                cancel_monitor_ptr = nullptr;
                // Send results to the fulfiller. Technically it would be ok to
                // skip this if promise was canceled, but it's simpler to just
                // do it unconditionally.
                KJ_IF_MAYBE(e, exception) {
                    assert(!result_value);
                    result_fulfiller->reject(kj::mv(*e));
                } else {
                    assert(result_value);
                    result_fulfiller->fulfill(kj::mv(*result_value));
                    result_value.reset();
                }
                result_fulfiller = nullptr;
                // Use evalLater to destroy the ProxyServer<Thread> self
                // reference, if it is the last reference, because the
                // ProxyServer<Thread> destructor needs to join the thread,
                // which can't happen until this sync() block has exited.
                m_loop->m_task_set->add(kj::evalLater([self = kj::mv(self)] {}));
            });
        });
        // Assert that calling Waiter::post did not fail. It could only return
        // false if a new function was posted before the previous one finished
        // executing, but new functions are only posted when m_thread_ready is
        // signaled, so this should never happen.
        assert(posted);
        return kj::mv(result.promise);
    }).attach(kj::heap<CancelProbe>(cancel_monitor));
    m_thread_ready = kj::mv(ready.promise);
    return ret;
}

//! Given a stream, make a new ProxyClient object to send requests over it.
//! Also create a new Connection object embedded in the client that is freed
//! when the client is closed.
//!
//! If the init interface declares a construct() method, creating the client
//! calls it, so this function may block making an IPC call and may throw if
//! the call fails.
//!
//! If destroy_connection is false, the returned client does not take
//! ownership of the connection, and the caller is responsible for
//! disconnecting and freeing it (accessible as client->m_context.connection)
//! whenever it is done with it.
template <typename InitInterface>
std::unique_ptr<ProxyClient<InitInterface>> ConnectStream(EventLoop& loop, Stream stream, bool destroy_connection = true)
{
    typename InitInterface::Client init_client(nullptr);
    std::unique_ptr<Connection> connection;
    loop.sync([&] {
        connection = std::make_unique<Connection>(loop, kj::mv(stream));
        init_client = connection->m_rpc_system->bootstrap(ServerVatId().vat_id).castAs<InitInterface>();
    });
    return std::make_unique<ProxyClient<InitInterface>>(kj::mv(init_client), connection.release(), destroy_connection);
}

//! Given stream and init objects, construct a new ProxyServer object that
//! handles requests from the stream by calling the init object. Embed the
//! ProxyServer in a Connection object that is stored in
//! loop.m_incoming_connections. This should be called from the event loop
//! thread. Returns the new ProxyServer along with an iterator to its
//! Connection.
//!
//! If destroy_connection is false, the connection is not erased
//! automatically when the peer disconnects, and the caller is responsible
//! for erasing loop.m_incoming_connections at the returned iterator
//! whenever it is done with the connection.
template <typename InitInterface, typename InitImpl, typename OnDisconnect>
std::pair<ProxyServer<InitInterface>*, EventLoop::Connections::iterator> _Serve(EventLoop& loop,
    kj::Own<kj::AsyncIoStream>&& stream,
    std::shared_ptr<InitImpl> init,
    OnDisconnect&& on_disconnect,
    bool destroy_connection = true)
{
    ProxyServer<InitInterface>* server = nullptr;
    loop.m_incoming_connections.emplace_front(loop, kj::mv(stream), [&](Connection& connection) {
        auto proxy_server = kj::heap<ProxyServer<InitInterface>>(std::move(init), connection);
        server = proxy_server;
        return capnp::Capability::Client(kj::mv(proxy_server));
    });
    auto it = loop.m_incoming_connections.begin();
    MP_LOG(loop, Log::Info) << "IPC server: socket connected.";
    if (loop.testing_hook_connected) loop.testing_hook_connected();
    // Run on_disconnect (e.g. the listener's active-connection counter
    // decrement) on any disconnect. It is registered with addSyncCleanup rather
    // than placed in the onDisconnect handler below because that handler is
    // skipped when a connection is destroyed before it runs; if on_disconnect
    // lived there, destroying a connection would leave the listener's slot
    // count stuck and stop it from accepting again.
    it->addSyncCleanup(std::forward<OnDisconnect>(on_disconnect));
    it->onDisconnect([&loop, it, destroy_connection]() mutable {
        MP_LOG(loop, Log::Info) << "IPC server: socket disconnected.";
        if (destroy_connection) loop.m_incoming_connections.erase(it);
        if (loop.testing_hook_disconnected) loop.testing_hook_disconnected();
    });
    return {server, it};
}

//! Overload of _Serve that takes a reference to the init object instead of a
//! shared_ptr. ProxyServer objects use shared_ptr's internally to optionally
//! take ownership of interfaces being served, and free them when clients are
//! no longer using them. Some libmultiprocess callers take advantage of this
//! and pass shared_ptr's directly. But other callers that do not give away
//! ownership are not required to use shared_ptr, so this overload converts
//! references they pass into shared_ptr's with empty deleters. This prevents
//! the ProxyServer object from deleting the init object when the client is
//! disconnected.
template <typename InitInterface, typename InitImpl, typename OnDisconnect>
std::pair<ProxyServer<InitInterface>*, EventLoop::Connections::iterator> _Serve(EventLoop& loop,
    kj::Own<kj::AsyncIoStream>&& stream,
    InitImpl& init,
    OnDisconnect&& on_disconnect,
    bool destroy_connection = true)
{
    return _Serve<InitInterface>(loop, kj::mv(stream), std::shared_ptr<InitImpl>(&init, [](InitImpl*){}),
        std::forward<OnDisconnect>(on_disconnect), destroy_connection);
}

struct Listener
{
    explicit Listener(EventLoop& loop,
        kj::Own<kj::ConnectionReceiver>&& receiver,
        std::optional<size_t> max_connections,
        kj::Function<void()> on_stop)
        : m_receiver(kj::mv(receiver)),
          m_accept_tasks(std::in_place, loop.m_error_handler),
          m_on_stop(kj::mv(on_stop)),
          m_max_connections(max_connections) {}

    bool atCapacity() const
    {
        return m_max_connections && m_active_connections >= *m_max_connections;
    }

    //! Stop accepting new connections and close the listening socket.
    //! Must be called on the event loop thread. Does not disconnect already
    //! accepted connections.
    void stop()
    {
        // Reset m_accept_tasks even if already stopped. After an accept() error
        // the error callback can't destroy the TaskSet it is running inside, so
        // it is destroyed here. The TaskSet is empty by then, but resetting it
        // means that after stop() the listener holds no KJ objects that belong
        // to the event loop.
        m_accept_tasks.reset();
        stopImpl();
    }

    //! Return whether the listener has stopped accepting connections.
    //! Must be called on the event loop thread.
    bool stopped() const { return !m_receiver; }

    //! Close the listening socket and notify m_on_stop without destroying
    //! m_accept_tasks. Used by stop() and by the accept() error handler,
    //! which runs inside m_accept_tasks and cannot destroy it synchronously.
    void stopImpl()
    {
        if (!m_receiver) return;
        m_receiver = nullptr;
        auto on_stop{kj::mv(m_on_stop)};
        on_stop();
    }

    //! Listening socket. Reset when stopped to close the socket, so new
    //! clients get "connection refused" and clients in the backlog are
    //! disconnected. Null after the listener stops, from stop() or after an
    //! accept() error, and no new accept() is started after that.
    kj::Own<kj::ConnectionReceiver> m_receiver;
    //! Task set holding the pending accept() promise, separate from
    //! EventLoop::m_task_set so stop() can cancel the pending accept
    //! immediately by destroying it.
    std::optional<kj::TaskSet> m_accept_tasks;
    //! Called once when the listener stops, whether from stop() or after an
    //! accept() error.
    kj::Function<void()> m_on_stop;
    std::optional<size_t> m_max_connections;
    size_t m_active_connections{0};
};

template <typename InitInterface, typename InitImpl>
void _Listen(const std::shared_ptr<Listener>& listener, EventLoop& loop, InitImpl& init)
{
    if (!listener->m_receiver || listener->atCapacity()) return;

    auto* receiver = listener->m_receiver.get();
    // Callbacks capture a weak_ptr because the listener owns m_accept_tasks,
    // which owns the accept() promise, so a shared_ptr capture would be a
    // reference cycle. The listener is kept alive by the shutdown task in
    // ListenConnections() until it is stopped.
    std::weak_ptr<Listener> weak_listener{listener};
    listener->m_accept_tasks->add(receiver->accept().then(
        [&loop, &init, weak_listener](kj::Own<kj::AsyncIoStream>&& stream) {
            // The listener can't be destroyed or stopped here, because stop()
            // and ~Listener destroy m_accept_tasks, which cancels this callback.
            auto listener = weak_listener.lock();
            assert(listener && listener->m_receiver);
            ++listener->m_active_connections;
            _Serve<InitInterface>(loop, kj::mv(stream), init, [&loop, &init, weak_listener] {
                auto listener = weak_listener.lock();
                if (!listener) return;
                const bool resume_accept{listener->atCapacity()};
                assert(listener->m_active_connections > 0);
                --listener->m_active_connections;
                if (resume_accept) _Listen<InitInterface>(listener, loop, init);
            });
            _Listen<InitInterface>(listener, loop, init);
        },
        [weak_listener](auto&& e) {
            auto listener = weak_listener.lock();
            assert(listener);
            listener->stopImpl();
            throw kj::mv(e);
        }));
}

//! Given a stream and an init object, handle requests on the stream by calling
//! methods on the Init object. See _Serve for details on the return value and
//! the destroy_connection parameter.
template <typename InitInterface, typename InitImpl>
std::pair<ProxyServer<InitInterface>*, EventLoop::Connections::iterator> ServeStream(
    EventLoop& loop, Stream stream, InitImpl&& init, bool destroy_connection = true)
{
    return _Serve<InitInterface>(loop, kj::mv(stream), std::forward<InitImpl>(init), /*on_disconnect=*/ [] {}, destroy_connection);
}

//! Given listening socket identifier and an init object, handle incoming
//! connections and requests by calling methods on the Init object. Returns a
//! Listener handle whose stop() method can be called on the event loop thread
//! to stop accepting new connections and close the listening socket. Dropping
//! the returned pointer does not stop listening; the listener keeps accepting
//! until stop() is called or the event loop exits.
//!
//! The listener does not hold an EventLoopRef, so the caller needs to hold
//! one for as long as connections should be accepted. Otherwise the event
//! loop exits after the last accepted connection is closed.
template <typename InitInterface, typename InitImpl>
std::shared_ptr<Listener> ListenConnections(EventLoop& loop, SocketId fd, InitImpl& init, std::optional<size_t> max_connections = std::nullopt)
{
    std::shared_ptr<Listener> listener;
    loop.sync([&]() {
        auto stopped{kj::newPromiseAndFulfiller<void>()};
        listener = std::make_shared<Listener>(
            loop,
            loop.m_io_context.lowLevelProvider->wrapListenSocketFd(fd, kj::LowLevelAsyncIoProvider::TAKE_OWNERSHIP),
            max_connections,
            [fulfiller = kj::mv(stopped.fulfiller)]() mutable { fulfiller->fulfill(); });
        // Add a task to m_task_set that holds a reference to the listener and
        // calls stop() when the task is destroyed. This happens in one of two
        // ways:
        //
        // - If the event loop exits before the listener is stopped, destroying
        //   m_task_set destroys the task, and stop() releases the socket and
        //   pending accept on the event loop thread while it is still running.
        //   This is the case the stop() call is for.
        // - If the listener is stopped first, stopImpl() fulfills the `stopped`
        //   promise, the task completes and releases its reference, and the
        //   extra stop() call is harmless.
        //
        // Holding the reference until then keeps the listener alive while it is
        // accepting, since the accept callbacks only hold weak pointers and
        // callers can drop the returned pointer. Once stopped, the listener
        // holds no event loop resources and the caller can destroy it on any
        // thread.
        loop.m_task_set->add(stopped.promise.attach(kj::defer([listener] { listener->stop(); })));
        _Listen<InitInterface>(listener, loop, init);
    });
    return listener;
}

extern thread_local ThreadContext g_thread_context; // NOLINT(bitcoin-nontrivial-threadlocal)
// Silence nonstandard bitcoin tidy error "Variable with non-trivial destructor
// cannot be thread_local" which should not be a problem on modern platforms, and
// could lead to a small memory leak at worst on older ones.

//! Return the current thread's ThreadContext.
//!
//! Why per-thread state is needed at all: libmultiprocess has no control over
//! which threads the C++ application uses to call ProxyClient methods after
//! the proxy objects are returned to it. The thread-mapping model (see
//! "Thread Mapping" in doc/design.md) gives each application thread making
//! IPC calls a dedicated server-side thread that executes its requests, so
//! thread-local state and recursive mutexes work as expected across the
//! process boundary and callbacks from the server run on the originating
//! client thread. The client-side handles for those dedicated server threads
//! (the ProxyClient<Thread> objects returned by ThreadMap.makeThread, stored
//! per connection in the request_threads / callback_threads maps below) are
//! state that must be keyed implicitly by the calling thread, and must be
//! released when the client thread exits so the corresponding server threads
//! are freed. A thread_local object is the C++ mechanism that provides both
//! of these: per-thread storage plus a destructor that runs at thread exit
//! (the C equivalent would be a pthread key destructor). This is why
//! ThreadContext is thread_local and why its destructor is nontrivial.
ThreadContext& CurrentThread();

} // namespace mp

#endif // MP_PROXY_IO_H
