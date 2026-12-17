// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#ifndef BITCOIN_WALLET_INIT_SETTINGS_H
#define BITCOIN_WALLET_INIT_SETTINGS_H

#include <common/setting.h>
#include <wallet/wallet.h>

#include <string>
#include <vector>

namespace wallet {

namespace settings {

using DisableWallet = common::Setting<
    "-disablewallet", bool, common::SettingOptions{.legacy = true},
    "Do not load the wallet and disable wallet RPC calls">
    ::Default<DEFAULT_DISABLE_WALLET>
    ::HelpArgs<>
    ::Category<OptionsCategory::WALLET>;

} // namespace settings
} // namespace wallet

#endif // BITCOIN_WALLET_INIT_SETTINGS_H
