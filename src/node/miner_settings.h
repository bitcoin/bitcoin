// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#ifndef BITCOIN_NODE_MINER_SETTINGS_H
#define BITCOIN_NODE_MINER_SETTINGS_H

#include <common/setting.h>

#include <string>
#include <vector>

namespace settings {

using BlockVersion = common::Setting<
    "-blockversion=<n>", int64_t, common::SettingOptions{.legacy = true, .debug_only = true},
    "Override block version to test forking scenarios">
    ::Category<OptionsCategory::BLOCK_CREATION>;

} // namespace settings

#endif // BITCOIN_NODE_MINER_SETTINGS_H
