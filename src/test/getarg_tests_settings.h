// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#ifndef BITCOIN_TEST_GETARG_TESTS_SETTINGS_H
#define BITCOIN_TEST_GETARG_TESTS_SETTINGS_H

#include <common/setting.h>

#include <string>
#include <vector>

namespace settings {

using Foo = common::Setting<
    "foo", std::string, common::SettingOptions{.legacy = true}>;

using Foo2 = common::Setting<
    "-foo", std::string, common::SettingOptions{.legacy = true}>;

using Bar = common::Setting<
    "-bar", int64_t, common::SettingOptions{.legacy = true}>;

using Fo = common::Setting<
    "-fo", bool, common::SettingOptions{.legacy = true}>;

using FooO = common::Setting<
    "-fooo", bool, common::SettingOptions{.legacy = true}>;

using Dir = common::Setting<
    "-dir", fs::path, common::SettingOptions{.legacy = true}>;

} // namespace settings

#endif // BITCOIN_TEST_GETARG_TESTS_SETTINGS_H
