// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#ifndef BITCOIN_BITCOIN_WALLET_SETTINGS_H
#define BITCOIN_BITCOIN_WALLET_SETTINGS_H

#include <common/setting.h>

#include <string>
#include <vector>

namespace settings {

using Version = common::Setting<
    "-version", bool, common::SettingOptions{.legacy = true},
    "Print version and exit">;

using DataDir = common::Setting<
    "-datadir=<dir>", std::string, common::SettingOptions{.legacy = true, .allow_disabled = false},
    "Specify data directory">;

using Wallet = common::Setting<
    "-wallet=<wallet-name>", std::string, common::SettingOptions{.legacy = true, .network_only = true},
    "Specify wallet name">;

using DumpFile = common::Setting<
    "-dumpfile=<file name>", std::string, common::SettingOptions{.legacy = true, .allow_disabled = false},
    "When used with 'dump', writes out the records to this file. When used with 'createfromdump', loads the records into a new wallet.">
    ::Category<OptionsCategory::COMMAND_OPTIONS>;

using Debug = common::Setting<
    "-debug=<category>", bool, common::SettingOptions{.legacy = true},
    "Output debugging information (default: 0).">
    ::Category<OptionsCategory::DEBUG_TEST>;

using PrintToConsole = common::Setting<
    "-printtoconsole", bool, common::SettingOptions{.legacy = true},
    "Send trace/debug info to console (default: 1 when no -debug is true, 0 otherwise).">
    ::Category<OptionsCategory::DEBUG_TEST>;

} // namespace settings

#endif // BITCOIN_BITCOIN_WALLET_SETTINGS_H
