// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#ifndef BITCOIN_NET_SETTINGS_H
#define BITCOIN_NET_SETTINGS_H

#include <common/setting.h>
#include <net.h>

#include <string>
#include <vector>

namespace settings {

using FixedSeeds = common::Setting<
    "-fixedseeds", bool, common::SettingOptions{.legacy = true},
    "Allow fixed seeds if DNS seeds don't provide peers (default: %u)">
    ::Default<DEFAULT_FIXEDSEEDS>
    ::Category<OptionsCategory::CONNECTION>;

} // namespace settings

#endif // BITCOIN_NET_SETTINGS_H
