// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#ifndef BITCOIN_NODE_COINS_VIEW_SETTINGS_H
#define BITCOIN_NODE_COINS_VIEW_SETTINGS_H

#include <common/setting.h>
#include <node/caches.h>

#include <string>
#include <vector>

namespace settings {

using DbBatchSize = common::Setting<
    "-dbbatchsize", std::optional<int64_t>, common::SettingOptions{.legacy = true, .debug_only = true},
    "Maximum database write batch size in bytes (default: %u)">
    ::HelpArgs<DEFAULT_DB_CACHE_BATCH>;

using DbCrashRatio = common::Setting<
    "-dbcrashratio", std::optional<int64_t>, common::SettingOptions{.legacy = true}>
    ::Category<OptionsCategory::HIDDEN>;

} // namespace settings

#endif // BITCOIN_NODE_COINS_VIEW_SETTINGS_H
