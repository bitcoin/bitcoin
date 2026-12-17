// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#ifndef BITCOIN_COMMON_ARGS_SETTINGS_H
#define BITCOIN_COMMON_ARGS_SETTINGS_H

#include <common/args.h>
#include <common/setting.h>

#include <string>
#include <vector>

namespace settings {

using Help = common::Setting<
    "-help", bool, common::SettingOptions{.legacy = true},
    "Print this help message and exit (also -h or -?)">;

using H = common::Setting<
    "-h", bool, common::SettingOptions{.legacy = true}>
    ::Category<OptionsCategory::HIDDEN>;

using Q = common::Setting<
    "-?", bool, common::SettingOptions{.legacy = true}>
    ::Category<OptionsCategory::HIDDEN>;

using Settings = common::Setting<
    "-settings=<file>", fs::path, common::SettingOptions{.legacy = true},
    "Specify path to dynamic settings data file. Can be disabled with -nosettings. File is written at runtime and not meant to be edited by users (use %s instead for custom settings). Relative paths will be prefixed by datadir location. (default: %s)">
    ::DefaultFn<[] { return BITCOIN_SETTINGS_FILENAME; }>
    ::HelpFn<[](const auto& help) { return help.Format(BITCOIN_CONF_FILENAME, BITCOIN_SETTINGS_FILENAME); }>;

using HelpDebug = common::Setting<
    "-help-debug", bool, common::SettingOptions{.legacy = true},
    "Print help message with debugging options and exit">
    ::Category<OptionsCategory::DEBUG_TEST>;

} // namespace settings

#endif // BITCOIN_COMMON_ARGS_SETTINGS_H
