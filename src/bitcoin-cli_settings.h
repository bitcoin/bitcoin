// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#ifndef BITCOIN_BITCOIN_CLI_SETTINGS_H
#define BITCOIN_BITCOIN_CLI_SETTINGS_H

#include <common/setting.h>

#include <string>
#include <vector>

namespace settings {

using RpcCookieFile = common::Setting<
    "-rpccookiefile=<loc>", common::Unused, common::SettingOptions{.legacy = true},
    "Location of the auth cookie. Relative paths will be prefixed by a net-specific datadir location. (default: data dir)">;

using RpcPassword = common::Setting<
    "-rpcpassword=<pw>", std::string, common::SettingOptions{.legacy = true},
    "Password for JSON-RPC connections">;

} // namespace settings

#endif // BITCOIN_BITCOIN_CLI_SETTINGS_H
