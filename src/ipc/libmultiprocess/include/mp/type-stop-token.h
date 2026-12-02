// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef MP_PROXY_TYPE_STOP_TOKEN_H
#define MP_PROXY_TYPE_STOP_TOKEN_H

#include <mp/proxy-io.h>
#include <mp/util.h>

#include <version>

// Some standard libraries, like libc++ 19, don't provide std::stop_token
// without extra flags. This header is empty there, and applications can add
// overloads for their own token type instead.
#ifdef __cpp_lib_jthread

#include <cassert>
#include <kj/function.h>
#include <kj/memory.h>
#include <stop_token>

namespace mp {
template <>
inline constexpr bool IsCancelParam<std::stop_token> = true;

//! Guard returned to clientInvoke. It owns clientInvoke's cancel function and
//! registers it as a stop callback. If stop was already requested, the
//! stop_callback constructor runs it immediately. Destroying the guard destroys
//! the stop_callback, which waits for a callback running on another thread to
//! finish.
class StopTokenCancelGuard
{
public:
    StopTokenCancelGuard(const std::stop_token& token, kj::Function<void()> cancel)
        : m_cancel{kj::mv(cancel)}, m_callback{token, Callback{this}}
    {
    }

private:
    //! std::stop_callback requires a callback that can't throw when it is
    //! destroyed, which kj::Function doesn't promise, so the callback only
    //! holds a pointer to the guard.
    struct Callback
    {
        StopTokenCancelGuard* guard;
        void operator()() const { guard->m_cancel(); }
    };
    kj::Function<void()> m_cancel;
    //! Declared after m_cancel so it is destroyed first.
    std::stop_callback<Callback> m_callback;
};

//! Make the call cancelable when stop is possible on the token. clientInvoke
//! cancels the request if stop is requested before the call returns.
inline void CustomBuildExtraParam(TypeList<std::stop_token>, ClientInvokeContext& invoke_context, std::stop_token&& value)
{
    if (!value.stop_possible()) return;
    invoke_context.register_cancel.emplace([token = std::move(value)](kj::Function<void()> cancel) -> kj::Own<void> {
        return kj::heap<StopTokenCancelGuard>(token, kj::mv(cancel));
    });
}

//! Return a token that is stopped when the request is canceled. Methods that
//! run on the event loop thread can't be canceled, so they get a token where
//! stop is not possible.
//!
//! Stop callbacks registered on the token run on the event loop thread from
//! cancel_fn, so they should return quickly and not make IPC calls. Destroying
//! a std::stop_callback waits for its callback if it is running on another
//! thread, so a method should not destroy one while holding a mutex its
//! callback locks.
template <typename ServerContext>
std::stop_token CustomReadExtraParam(TypeList<std::stop_token>, ServerContext& server_context)
{
    // This runs with request_lock held, before the method is called, so
    // request_canceled and cancel_fn can be accessed without other locking.
    if (!server_context.request_lock) return {};
    // There is a single cancel_fn, so only one parameter can set it.
    assert(!server_context.cancel_fn);
    std::stop_source source;
    if (server_context.request_canceled) source.request_stop();
    server_context.cancel_fn = [source]() mutable { source.request_stop(); };
    return source.get_token();
}
} // namespace mp

#endif // __cpp_lib_jthread

#endif // MP_PROXY_TYPE_STOP_TOKEN_H
