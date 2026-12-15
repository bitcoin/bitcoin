// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#ifndef BITCOIN_TEST_LOGGING_TESTS_SETTINGS_H
#define BITCOIN_TEST_LOGGING_TESTS_SETTINGS_H

#include <common/setting.h>

#include <string>
#include <vector>

namespace settings {

using LogLevel2 = common::Setting<
    "-loglevel", std::vector<std::string>, common::SettingOptions{.legacy = true},
    "...">
    ::Category<OptionsCategory::DEBUG_TEST>;

using LogLevel3 = common::Setting<
    "-loglevel", std::vector<std::string>, common::SettingOptions{.legacy = true},
    "...">
    ::Category<OptionsCategory::DEBUG_TEST>;

using LogLevel4 = common::Setting<
    "-loglevel", std::vector<std::string>, common::SettingOptions{.legacy = true},
    "...">
    ::Category<OptionsCategory::DEBUG_TEST>;

} // namespace settings

#endif // BITCOIN_TEST_LOGGING_TESTS_SETTINGS_H
