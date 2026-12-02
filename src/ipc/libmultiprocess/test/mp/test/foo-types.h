// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef MP_TEST_FOO_TYPES_H
#define MP_TEST_FOO_TYPES_H

#include <mp/proxy.h>
#include <mp/proxy-types.h>

// IWYU pragma: begin_exports
#include <any>
#include <capnp/common.h>
#include <cstddef>
#include <mp/test/foo.capnp.h>
#include <mp/type-context.h>
#include <mp/type-data.h>
#include <mp/type-decay.h>
#include <mp/type-function.h>
#include <mp/type-interface.h>
#include <mp/type-map.h>
#include <mp/type-message.h>
#include <mp/type-number.h>
#include <mp/type-optional.h>
#include <mp/type-pointer.h>
#include <mp/type-set.h>
#include <mp/type-stop-token.h>
#include <mp/type-string.h>
#include <mp/type-struct.h>
#include <mp/type-threadmap.h>
#include <mp/type-unordered-set.h>
#include <mp/type-vector.h>
#include <string>
#include <type_traits>
// IWYU pragma: end_exports

namespace mp {
namespace test {
namespace messages {
struct ExtendedCallback; // IWYU pragma: export
struct FlatCallback; // IWYU pragma: export
struct FooCallback; // IWYU pragma: export
struct FooFn; // IWYU pragma: export
struct FooInterface; // IWYU pragma: export
struct BarInterface; // IWYU pragma: export
} // namespace messages

template <typename Output>
void CustomBuildField(TypeList<FooCustom>, Priority<1>, InvokeContext& invoke_context, const FooCustom& value, Output&& output)
{
    BuildField(TypeList<std::string>(), invoke_context, output, value.v1);
    output.setV2(value.v2);
    BuildField(TypeList<std::vector<int>>(), invoke_context, output, value.v3);
}

template <typename Input, typename ReadDest>
decltype(auto) CustomReadField(TypeList<FooCustom>, Priority<1>, InvokeContext& invoke_context, Input&& input, ReadDest&& read_dest)
{
    messages::FooCustom::Reader custom = input.get();
    return read_dest.update([&](FooCustom& value) {
        value.v1 = ReadField(TypeList<std::string>(), invoke_context, mp::Make<mp::ValueField>(custom.getV1()), ReadDestTemp<std::string>());
        value.v2 = custom.getV2();
        value.v3 = ReadField(TypeList<std::vector<int>>(), invoke_context, mp::Make<mp::ValueField>(custom.getV3()), ReadDestTemp<std::vector<int>>());
    });
}

} // namespace test

template <typename Input>
bool CustomHasField(TypeList<test::FooData>, InvokeContext&, const Input& input)
{
    // Cap'n Proto C++ cannot distinguish null vs empty Data in List(Data), so
    // interpret empty Data as null for this specific type.
    return input.get().size() != 0;
}

inline void CustomBuildMessage(InvokeContext& invoke_context,
                        const test::FooMessage& src,
                        test::messages::FooMessage::Builder&& builder)
{
    const auto& hook{invoke_context.connection.m_loop->testing_hook_misc};
    if (hook) hook("build FooMessage");
    builder.setMessage(src.message + " build");
}

inline void CustomReadMessage(InvokeContext&,
                       const test::messages::FooMessage::Reader& reader,
                       test::FooMessage& dest)
{
    dest.message = std::string{reader.getMessage()} + " read";
}

inline void CustomBuildMessage(InvokeContext&,
                        const test::FooMutable& src,
                        test::messages::FooMutable::Builder&& builder)
{
    builder.setMessage(src.message + " build");
}

inline void CustomReadMessage(InvokeContext&,
                       const test::messages::FooMutable::Reader& reader,
                       test::FooMutable& dest)
{
    dest.message = std::string{reader.getMessage()} + " read";
}

inline void CustomPassMessage(InvokeContext&,
                       const test::messages::FooMutable::Reader& reader,
                       test::messages::FooMutable::Builder builder,
                       std::function<void(test::FooMutable&)>&& fn)
{
    test::FooMutable mut;
    mut.message = std::string{reader.getMessage()} + " pass";
    fn(mut);
    builder.setMessage(mut.message + " return");
}

inline void CustomBuildExtraParam(TypeList<int>, ClientInvokeContext& invoke_context, int&& value)
{
    auto& loop = *invoke_context.connection.m_loop;
    if (loop.testing_hook_misc) loop.testing_hook_misc(value);
}

template <typename ServerContext>
int CustomReadExtraParam(TypeList<int>, ServerContext&)
{
    return 1;
}

#ifndef __cpp_lib_jthread
// Overloads for the test::StopToken replacement type, used when the standard
// library doesn't provide std::stop_token. They work like the overloads in
// mp/type-stop-token.h.
template <>
inline constexpr bool IsCancelParam<test::StopToken> = true;

inline void CustomBuildExtraParam(TypeList<test::StopToken>, ClientInvokeContext& invoke_context, test::StopToken&& value)
{
    if (!value.stop_possible()) return;
    invoke_context.register_cancel.emplace([token = std::move(value)](kj::Function<void()> cancel) -> kj::Own<void> {
        return kj::heap<test::StopCallback<kj::Function<void()>>>(token, kj::mv(cancel));
    });
}

template <typename ServerContext>
test::StopToken CustomReadExtraParam(TypeList<test::StopToken>, ServerContext& server_context)
{
    if (!server_context.request_lock) return {};
    assert(!server_context.cancel_fn);
    test::StopSource source;
    if (server_context.request_canceled) source.request_stop();
    server_context.cancel_fn = [source]() mutable { source.request_stop(); };
    return source.get_token();
}
#endif
} // namespace mp

#endif // MP_TEST_FOO_TYPES_H
