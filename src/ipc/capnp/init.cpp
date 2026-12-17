// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#include <capnp/capability.h>
#include <interfaces/chain.h>
#include <interfaces/init.h>
#include <interfaces/ipc.h>
#include <interfaces/wallet.h>
#include <ipc/capnp/chain.capnp.h>
#include <ipc/capnp/chain.capnp.proxy.h>
#include <ipc/capnp/common-types.h>
#include <ipc/capnp/context.h>
#include <ipc/capnp/init-types.h>
#include <ipc/capnp/init.capnp.h>
#include <ipc/capnp/init.capnp.proxy.h>
#include <mp/proxy-io.h>

#include <bitcoin-build-config.h> // IWYU pragma: keep

#include <memory>
#include <utility>

namespace mp {
template <typename Interface> struct ProxyClient;

::capnp::Void ProxyServerMethodTraits<ipc::capnp::messages::Init, ipc::capnp::messages::Init::MakeWalletLoaderParams>::invoke(Context& context)
{
#ifdef ENABLE_WALLET
    std::unique_ptr<ProxyClient<ipc::capnp::messages::UnstableChain>> chain;
    {
        RequestLock lock{context};
        chain = std::make_unique<ProxyClient<ipc::capnp::messages::UnstableChain>>(
            context.call_context.getParams().getChain(), context.proxy_server.m_context.connection, /* destroy_connection= */ false);
    }
    // Call makeWalletLoader without the lock, since it can block. If the
    // request is canceled meanwhile, RequestLock below throws, and the wallet
    // loader and chain client are destroyed.
    auto wallet_loader = context.proxy_server.m_impl->makeWalletLoader(*chain);
    RequestLock lock{context};
    auto results = context.call_context.getResults();
    auto result = kj::heap<ProxyServer<ipc::capnp::messages::WalletLoader>>(std::shared_ptr<interfaces::WalletLoader>(wallet_loader.release()), *context.proxy_server.m_context.connection);
    result->m_context.cleanup_fns.emplace_back([chain = chain.release()] { delete chain; });
    results.setResult(kj::mv(result));
#endif
    return {};
}
} // namespace mp
