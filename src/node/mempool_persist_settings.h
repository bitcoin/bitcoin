// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#ifndef BITCOIN_NODE_MEMPOOL_PERSIST_SETTINGS_H
#define BITCOIN_NODE_MEMPOOL_PERSIST_SETTINGS_H

#include <common/setting.h>
#include <node/mempool_persist_args.h>

#include <string>
#include <vector>

namespace settings {

using PersistMempool = common::Setting<
    "-persistmempool", bool, common::SettingOptions{.legacy = true},
    "Whether to save the mempool on shutdown and load on restart (default: %u)">
    ::Default<node::DEFAULT_PERSIST_MEMPOOL>;

} // namespace settings

#endif // BITCOIN_NODE_MEMPOOL_PERSIST_SETTINGS_H
