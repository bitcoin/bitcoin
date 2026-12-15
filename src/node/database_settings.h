// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#ifndef BITCOIN_NODE_DATABASE_SETTINGS_H
#define BITCOIN_NODE_DATABASE_SETTINGS_H

#include <common/setting.h>

#include <string>
#include <vector>

namespace settings {

using ForceCompactDb = common::Setting<
    "-forcecompactdb", std::optional<bool>, common::SettingOptions{.legacy = true}>
    ::Category<OptionsCategory::HIDDEN>;

} // namespace settings

#endif // BITCOIN_NODE_DATABASE_SETTINGS_H
