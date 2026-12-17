// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#ifndef BITCOIN_NODE_KERNEL_NOTIFICATIONS_SETTINGS_H
#define BITCOIN_NODE_KERNEL_NOTIFICATIONS_SETTINGS_H

#include <common/setting.h>
#include <node/kernel_notifications.h>

#include <string>
#include <vector>

namespace settings {

using AlertNotify = common::Setting<
    "-alertnotify=<cmd>", std::string, common::SettingOptions{.legacy = true},
    "Execute command when an alert is raised (%s in cmd is replaced by message)">;

using StopAtHeight = common::Setting<
    "-stopatheight", std::optional<int64_t>, common::SettingOptions{.legacy = true, .debug_only = true},
    "Stop running after reaching the given height in the main chain (default: %u). Blocks after target height may be processed during shutdown.">
    ::HelpArgs<node::DEFAULT_STOPATHEIGHT>
    ::Category<OptionsCategory::DEBUG_TEST>;

} // namespace settings

#endif // BITCOIN_NODE_KERNEL_NOTIFICATIONS_SETTINGS_H
