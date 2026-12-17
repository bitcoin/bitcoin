// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#ifndef BITCOIN_NODE_CACHES_SETTINGS_H
#define BITCOIN_NODE_CACHES_SETTINGS_H

#include <common/setting.h>
#include <node/caches.h>

#include <string>
#include <vector>

namespace settings {

using DbCache = common::Setting<
    "-dbcache=<n>", std::optional<int64_t>, common::SettingOptions{.legacy = true},
    "Maximum database cache size <n> MiB (minimum %d, default: %d). Make sure you have enough RAM. In addition, unused memory allocated to the mempool is shared with this cache (see -maxmempool).">
    ::HelpFn<[](const auto& help) { return help.Format(MIN_DBCACHE_BYTES / 1_MiB, node::GetDefaultDBCache() / 1_MiB); }>;

} // namespace settings

#endif // BITCOIN_NODE_CACHES_SETTINGS_H
