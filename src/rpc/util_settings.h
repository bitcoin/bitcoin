// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#ifndef BITCOIN_RPC_UTIL_SETTINGS_H
#define BITCOIN_RPC_UTIL_SETTINGS_H

#include <common/setting.h>
#include <rpc/util.h>

#include <string>
#include <vector>

namespace settings {

using RpcDocCheck = common::Setting<
    "-rpcdoccheck", bool, common::SettingOptions{.legacy = true, .debug_only = true},
    "Throw a non-fatal error at runtime if the documentation for an RPC is incorrect (default: %u)">
    ::Default<DEFAULT_RPC_DOC_CHECK>
    ::Category<OptionsCategory::RPC>;

} // namespace settings

#endif // BITCOIN_RPC_UTIL_SETTINGS_H
