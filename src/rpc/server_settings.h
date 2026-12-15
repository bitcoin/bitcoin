// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#ifndef BITCOIN_RPC_SERVER_SETTINGS_H
#define BITCOIN_RPC_SERVER_SETTINGS_H

#include <common/setting.h>

#include <string>
#include <vector>

namespace settings {

using DeprecatedRpc = common::Setting<
    "-deprecatedrpc=<method>", std::vector<std::string>, common::SettingOptions{.legacy = true, .debug_only = true},
    "Allows deprecated RPC method(s) to be used">
    ::Category<OptionsCategory::DEBUG_TEST>;

} // namespace settings

#endif // BITCOIN_RPC_SERVER_SETTINGS_H
