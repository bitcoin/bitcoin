// Copyright (c) 2023-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_IPC_CAPNP_COMMON_TYPES_H
#define BITCOIN_IPC_CAPNP_COMMON_TYPES_H

#include <clientversion.h>
#include <interfaces/types.h>
#include <primitives/transaction.h>
#include <serialize.h>
#include <streams.h>
#include <univalue.h>

#include <cassert>
#include <cstddef>
#include <kj/function.h>
#include <kj/memory.h>
#include <mp/proxy-io.h>
#include <mp/proxy-types.h>
#include <mp/type-chrono.h>
#include <mp/type-context.h>
#include <mp/type-data.h>
#include <mp/type-decay.h>
#include <mp/type-interface.h>
#include <mp/type-message.h>
#include <mp/type-number.h>
#include <mp/type-optional.h>
#include <mp/type-pointer.h>
#include <mp/type-stop-token.h>
#include <mp/type-string.h>
#include <mp/type-struct.h>
#include <mp/type-threadmap.h>
#include <mp/type-vector.h>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace ipc {
namespace capnp {
//! Construct a ParamsStream wrapping a data stream with serialization parameters
//! needed to pass transaction objects between bitcoin processes.
//! In the future, more params may be added here to serialize other objects that
//! require serialization parameters. Params should just be chosen to serialize
//! objects completely and ensure that serializing and deserializing objects
//! with the specified parameters produces equivalent objects. It's also
//! harmless to specify serialization parameters here that are not used.
template <typename S>
auto Wrap(S& s)
{
    return ParamsStream{s, TX_WITH_WITNESS};
}

//! Detect if type has a deserialize_type constructor, which is
//! used to deserialize types like CTransaction that can't be unserialized into
//! existing objects because they are immutable.
template <typename T>
concept Deserializable = std::is_constructible_v<T, ::deserialize_type, ::DataStream&>;
} // namespace capnp
} // namespace ipc

//! Functions to serialize / deserialize common bitcoin types.
namespace mp {
//! Overload multiprocess library's CustomBuildField hook to allow any
//! serializable object to be stored in a capnproto Data field or passed to a
//! capnproto interface. Use Priority<1> so this hook has medium priority, and
//! higher priority hooks could take precedence over this one.
template <typename LocalType, typename Value, typename Output>
void CustomBuildField(TypeList<LocalType>, Priority<1>, InvokeContext& invoke_context, Value&& value, Output&& output)
// Enable if serializeable and if LocalType is not cv or reference qualified. If
// LocalType is cv or reference qualified, it is important to fall back to
// lower-priority Priority<0> implementation of this function that strips cv
// references, to prevent this CustomBuildField overload from taking precedence
// over more narrow overloads for specific LocalTypes.
requires Serializable<LocalType, DataStream> && std::is_same_v<LocalType, std::remove_cv_t<std::remove_reference_t<LocalType>>>
{
    DataStream stream;
    auto wrapper{ipc::capnp::Wrap(stream)};
    value.Serialize(wrapper);
    auto result = output.init(stream.size());
    memcpy(result.begin(), stream.data(), stream.size());
}

//! Overload multiprocess library's CustomReadField hook to allow any object
//! with an Unserialize method to be read from a capnproto Data field or
//! returned from capnproto interface. Use Priority<1> so this hook has medium
//! priority, and higher priority hooks could take precedence over this one.
template <typename LocalType, typename Input, typename ReadDest>
decltype(auto) CustomReadField(TypeList<LocalType>, Priority<1>, InvokeContext& invoke_context, Input&& input, ReadDest&& read_dest)
requires Unserializable<LocalType, DataStream> && (!ipc::capnp::Deserializable<LocalType>)
{
    return read_dest.update([&](auto& value) {
        if (!input.has()) return;
        auto data = input.get();
        SpanReader stream({data.begin(), data.end()});
        auto wrapper{ipc::capnp::Wrap(stream)};
        value.Unserialize(wrapper);
    });
}

//! Overload multiprocess library's CustomReadField hook to allow any object
//! with a deserialize constructor to be read from a capnproto Data field or
//! returned from capnproto interface. Use Priority<1> so this hook has medium
//! priority, and higher priority hooks could take precedence over this one.
template <typename LocalType, typename Input, typename ReadDest>
decltype(auto) CustomReadField(TypeList<LocalType>, Priority<1>, InvokeContext& invoke_context, Input&& input, ReadDest&& read_dest)
requires ipc::capnp::Deserializable<LocalType>
{
    assert(input.has());
    auto data = input.get();
    SpanReader stream({data.begin(), data.end()});
    auto wrapper{ipc::capnp::Wrap(stream)};
    return read_dest.construct(::deserialize, wrapper);
}

//! Overload CustomBuildField and CustomReadField to serialize UniValue
//! parameters and return values as JSON strings.
template <typename Value, typename Output>
void CustomBuildField(TypeList<UniValue>, Priority<1>, InvokeContext& invoke_context, Value&& value, Output&& output)
{
    std::string str = value.write();
    auto result = output.init(str.size());
    memcpy(result.begin(), str.data(), str.size());
}

template <typename Input, typename ReadDest>
decltype(auto) CustomReadField(TypeList<UniValue>, Priority<1>, InvokeContext& invoke_context, Input&& input,
                               ReadDest&& read_dest)
{
    return read_dest.update([&](auto& value) {
        auto data = input.get();
        if (!value.read(std::string_view{data.begin(), data.size()})) {
            throw std::runtime_error{"invalid JSON received over IPC"};
        }
    });
}

//! Interpret empty Data fields as null CTransactionRef values. This is safe to
//! do because no CTransaction is ever serialized as empty Data, and it is
//! convenient because this allows std::vector<CTransactionRef> to be passed as
//! List(Data) even if the vector contains null values, and even though Cap'n
//! Proto does not (currently) allow distinguishing between null and empty Data
//! values in a List. Interpreting empty Data values as null CTransactionRef
//! values works well for this purpose.
template <typename Input>
bool CustomHasField(TypeList<CTransaction>, InvokeContext& invoke_context, const Input& input)
{
    return input.get().size() > 0;
}

#ifndef __cpp_lib_jthread
// Overloads for the interfaces::StopToken replacement type, used when the
// standard library doesn't provide std::stop_token. They work like the
// std::stop_token overloads in mp/type-stop-token.h.
template <>
inline constexpr bool IsCancelParam<interfaces::StopToken> = true;

//! Make the call cancelable when stop is possible on the token.
inline void CustomBuildExtraParam(TypeList<interfaces::StopToken>, ClientInvokeContext& invoke_context, interfaces::StopToken&& value)
{
    if (!value.stop_possible()) return;
    invoke_context.register_cancel.emplace([token = std::move(value)](kj::Function<void()> cancel) -> kj::Own<void> {
        return kj::heap<interfaces::StopCallback<kj::Function<void()>>>(token, kj::mv(cancel));
    });
}

//! Return a token that is stopped when the request is canceled. Methods that
//! run on the event loop thread can't be canceled, so they get a token where
//! stop is not possible.
template <typename ServerContext>
interfaces::StopToken CustomReadExtraParam(TypeList<interfaces::StopToken>, ServerContext& server_context)
{
    if (!server_context.request_lock) return {};
    assert(!server_context.cancel_fn);
    interfaces::StopSource source;
    if (server_context.request_canceled) source.request_stop();
    server_context.cancel_fn = [source]() mutable { source.request_stop(); };
    return source.get_token();
}
#endif
} // namespace mp

#endif // BITCOIN_IPC_CAPNP_COMMON_TYPES_H
