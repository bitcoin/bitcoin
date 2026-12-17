// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#ifndef BITCOIN_BITCOIN_SETTINGS_H
#define BITCOIN_BITCOIN_SETTINGS_H

#include <common/setting.h>

#include <string>
#include <vector>

namespace settings {

using IpcConnect = common::Setting<
    "-ipcconnect", common::Unused, common::SettingOptions{.legacy = true}>;

using IpcChild = common::Setting<
    "-ipcchild", common::Unused, common::SettingOptions{.legacy = true}>;

} // namespace settings

#endif // BITCOIN_BITCOIN_SETTINGS_H
