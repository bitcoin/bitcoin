// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#ifndef BITCOIN_BITCOIN_UTIL_SETTINGS_H
#define BITCOIN_BITCOIN_UTIL_SETTINGS_H

#include <common/setting.h>

#include <string>
#include <vector>

namespace settings {

using Version = common::Setting<
    "-version", bool, common::SettingOptions{.legacy = true},
    "Print version and exit">;

} // namespace settings

#endif // BITCOIN_BITCOIN_UTIL_SETTINGS_H
