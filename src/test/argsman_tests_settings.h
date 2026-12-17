// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#ifndef BITCOIN_TEST_ARGSMAN_TESTS_SETTINGS_H
#define BITCOIN_TEST_ARGSMAN_TESTS_SETTINGS_H

#include <common/setting.h>

#include <string>
#include <vector>

namespace settings {

using RegTest = common::Setting<
    "-regtest", common::Unused, common::SettingOptions{.legacy = true},
    "regtest">;

using TestNet4 = common::Setting<
    "-testnet4", common::Unused, common::SettingOptions{.legacy = true},
    "testnet4">;

using H = common::Setting<
    "-h", std::vector<std::string>, common::SettingOptions{.legacy = true}>;

using Opt1 = common::Setting<
    "-opt1=<file name>", common::Unused, common::SettingOptions{.legacy = true, .allow_disabled = false},
    "Opt 1">
    ::Category<OptionsCategory::COMMAND_OPTIONS>;

using Opt2 = common::Setting<
    "-opt2=<file name>", common::Unused, common::SettingOptions{.legacy = true, .allow_disabled = false},
    "Opt 2">
    ::Category<OptionsCategory::COMMAND_OPTIONS>;

using Opt3 = common::Setting<
    "-opt3=<file name>", common::Unused, common::SettingOptions{.legacy = true, .allow_disabled = false},
    "Opt 3">;

using Value = common::Setting<
    "-value", std::vector<std::string>, common::SettingOptions{.legacy = true}>;

using A = common::Setting<
    "-a", std::vector<std::string>, common::SettingOptions{.legacy = true}>;

using B = common::Setting<
    "-b", std::vector<std::string>, common::SettingOptions{.legacy = true}>;

using Ccc = common::Setting<
    "-ccc", std::vector<std::string>, common::SettingOptions{.legacy = true}>;

using F = common::Setting<
    "f", bool, common::SettingOptions{.legacy = true}>
    ::Default<true>
    ::HelpArgs<>;

using F2 = common::Setting<
    "-f", bool, common::SettingOptions{.legacy = true}>
    ::Default<true>
    ::HelpArgs<>;

using D = common::Setting<
    "-d", std::vector<std::string>, common::SettingOptions{.legacy = true}>;

using Nob = common::Setting<
    "-nob", common::Unused, common::SettingOptions{.legacy = true}>;

using C = common::Setting<
    "-c", bool, common::SettingOptions{.legacy = true}>
    ::Default<true>
    ::HelpArgs<>;

using E = common::Setting<
    "-e", bool, common::SettingOptions{.legacy = true}>
    ::Default<true>
    ::HelpArgs<>;

using Foo = common::Setting<
    "-foo", std::vector<std::string>, common::SettingOptions{.legacy = true}>;

using Bar = common::Setting<
    "-bar", std::vector<std::string>, common::SettingOptions{.legacy = true}>;

using Fff = common::Setting<
    "-fff", std::vector<std::string>, common::SettingOptions{.legacy = true}>;

using Ggg = common::Setting<
    "-ggg", std::vector<std::string>, common::SettingOptions{.legacy = true}>;

using I = common::Setting<
    "-i", std::vector<std::string>, common::SettingOptions{.legacy = true}>;

using Zzz = common::Setting<
    "-zzz", std::vector<std::string>, common::SettingOptions{.legacy = true}>;

using Iii = common::Setting<
    "-iii", std::string, common::SettingOptions{.legacy = true}>;

using Nofff = common::Setting<
    "-nofff", std::vector<std::string>, common::SettingOptions{.legacy = true}>;

using Noggg = common::Setting<
    "-noggg", std::vector<std::string>, common::SettingOptions{.legacy = true}>;

using Noh = common::Setting<
    "-noh", std::vector<std::string>, common::SettingOptions{.legacy = true}>;

using Noi = common::Setting<
    "-noi", std::vector<std::string>, common::SettingOptions{.legacy = true}>;

using StrTest1 = common::Setting<
    "strtest1", std::string, common::SettingOptions{.legacy = true}>;

using StrTest2 = common::Setting<
    "strtest2", std::string, common::SettingOptions{.legacy = true}>;

using IntTest1 = common::Setting<
    "inttest1", int64_t, common::SettingOptions{.legacy = true}>
    ::Default<-1>
    ::HelpArgs<>;

using IntTest2 = common::Setting<
    "inttest2", int64_t, common::SettingOptions{.legacy = true}>
    ::Default<-1>
    ::HelpArgs<>;

using IntTest3 = common::Setting<
    "inttest3", int64_t, common::SettingOptions{.legacy = true}>
    ::Default<-1>
    ::HelpArgs<>;

using BoolTest1 = common::Setting<
    "booltest1", bool, common::SettingOptions{.legacy = true}>;

using BoolTest2 = common::Setting<
    "booltest2", bool, common::SettingOptions{.legacy = true}>;

using BoolTest3 = common::Setting<
    "booltest3", bool, common::SettingOptions{.legacy = true}>;

using BoolTest4 = common::Setting<
    "booltest4", bool, common::SettingOptions{.legacy = true}>;

using PriTest1 = common::Setting<
    "pritest1", std::string, common::SettingOptions{.legacy = true}>;

using PriTest2 = common::Setting<
    "pritest2", std::string, common::SettingOptions{.legacy = true}>;

using PriTest3 = common::Setting<
    "pritest3", std::string, common::SettingOptions{.legacy = true}>;

using PriTest4 = common::Setting<
    "pritest4", std::string, common::SettingOptions{.legacy = true}>;

} // namespace settings

#endif // BITCOIN_TEST_ARGSMAN_TESTS_SETTINGS_H
