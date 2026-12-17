// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#ifndef BITCOIN_BITCOIND_SETTINGS_H
#define BITCOIN_BITCOIND_SETTINGS_H

#include <common/setting.h>
#include <init.h>

#include <string>
#include <vector>

namespace settings {

using DaemonWait = common::Setting<
    "-daemonwait", bool, common::SettingOptions{.legacy = true},
    "Wait for initialization to be finished before exiting. This implies -daemon (default: %d)">
    ::Default<DEFAULT_DAEMONWAIT>;

} // namespace settings

#endif // BITCOIN_BITCOIND_SETTINGS_H
