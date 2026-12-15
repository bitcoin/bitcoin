// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#ifndef BITCOIN_COMMON_INIT_SETTINGS_H
#define BITCOIN_COMMON_INIT_SETTINGS_H

#include <common/args.h>
#include <common/setting.h>

#include <string>
#include <vector>

namespace settings {

using AllowIgnoredConf = common::Setting<
    "-allowignoredconf", bool, common::SettingOptions{.legacy = true},
    "For backwards compatibility, treat an unused %s file in the datadir as a warning, not an error.">
    ::HelpFn<[](const auto& help) { return help.Format(BITCOIN_CONF_FILENAME); }>;

} // namespace settings

#endif // BITCOIN_COMMON_INIT_SETTINGS_H
