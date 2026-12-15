// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#ifndef BITCOIN_INIT_SETTINGS_H
#define BITCOIN_INIT_SETTINGS_H

#include <common/setting.h>
#include <mapport.h>

#include <string>
#include <vector>

namespace settings {

using NatPmp = common::Setting<
    "-natpmp", bool, common::SettingOptions{.legacy = true},
    "Use PCP or NAT-PMP to map the listening port (default: %u)">
    ::Default<DEFAULT_NATPMP>
    ::Category<OptionsCategory::CONNECTION>;

} // namespace settings

#endif // BITCOIN_INIT_SETTINGS_H
