// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#ifndef BITCOIN_BITCOIN_CLI_SETTINGS_H
#define BITCOIN_BITCOIN_CLI_SETTINGS_H

#include <common/args.h>
#include <common/setting.h>

#include <cstdint>
#include <string>
#include <vector>

static const char DEFAULT_RPCCONNECT[] = "127.0.0.1";
static constexpr const char* DEFAULT_RPC_REQ_ID{"1"};
static const int DEFAULT_HTTP_CLIENT_TIMEOUT=900;
static constexpr int DEFAULT_WAIT_CLIENT_TIMEOUT = 0;
static const bool DEFAULT_NAMED=false;
static constexpr uint8_t NETINFO_MAX_LEVEL{4};

/** Default number of blocks to generate for RPC generatetoaddress. */
static constexpr auto DEFAULT_NBLOCKS = "1";

/** Default -color setting. */
static constexpr auto DEFAULT_COLOR_SETTING{"auto"};

namespace settings {

using RpcCookieFile = common::Setting<
    "-rpccookiefile=<loc>", common::Unused, common::SettingOptions{.legacy = true},
    "Location of the auth cookie. Relative paths will be prefixed by a net-specific datadir location. (default: data dir)">;

using RpcPassword = common::Setting<
    "-rpcpassword=<pw>", std::string, common::SettingOptions{.legacy = true},
    "Password for JSON-RPC connections">;

using Conf = common::Setting<
    "-conf=<file>", common::Unused, common::SettingOptions{.legacy = true},
    "Specify configuration file. Relative paths will be prefixed by datadir location. (default: %s)">
    ::HelpFn<[](const auto& help) { return help.Format(BITCOIN_CONF_FILENAME); }>;

} // namespace settings

#endif // BITCOIN_BITCOIN_CLI_SETTINGS_H
