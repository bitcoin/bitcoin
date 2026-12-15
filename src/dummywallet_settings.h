// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#ifndef BITCOIN_DUMMYWALLET_SETTINGS_H
#define BITCOIN_DUMMYWALLET_SETTINGS_H

#include <common/setting.h>

#include <string>
#include <vector>

namespace settings {

using DisableWalletHidden = common::Setting<
    "-disablewallet", common::Unused, common::SettingOptions{.legacy = true}>
    ::Category<OptionsCategory::HIDDEN>;

using WalletHidden = common::Setting<
    "-wallet=<path>", common::Unused, common::SettingOptions{.legacy = true}>
    ::Category<OptionsCategory::HIDDEN>;

using AddressTypeHidden = common::Setting<
    "-addresstype", common::Unused, common::SettingOptions{.legacy = true}>
    ::Category<OptionsCategory::HIDDEN>;

using AvoidPartialSpendsHidden = common::Setting<
    "-avoidpartialspends", common::Unused, common::SettingOptions{.legacy = true}>
    ::Category<OptionsCategory::HIDDEN>;

using ChangeTypeHidden = common::Setting<
    "-changetype", common::Unused, common::SettingOptions{.legacy = true}>
    ::Category<OptionsCategory::HIDDEN>;

using ConsolidateFeeRateHidden = common::Setting<
    "-consolidatefeerate=<amt>", common::Unused, common::SettingOptions{.legacy = true}>
    ::Category<OptionsCategory::HIDDEN>;

using DiscardFeeHidden = common::Setting<
    "-discardfee=<amt>", common::Unused, common::SettingOptions{.legacy = true}>
    ::Category<OptionsCategory::HIDDEN>;

using FallbackFeeHidden = common::Setting<
    "-fallbackfee=<amt>", common::Unused, common::SettingOptions{.legacy = true}>
    ::Category<OptionsCategory::HIDDEN>;

using KeyPoolHidden = common::Setting<
    "-keypool=<n>", common::Unused, common::SettingOptions{.legacy = true}>
    ::Category<OptionsCategory::HIDDEN>;

using MaxApsFeeHidden = common::Setting<
    "-maxapsfee=<n>", common::Unused, common::SettingOptions{.legacy = true}>
    ::Category<OptionsCategory::HIDDEN>;

using MaxTxFeeHidden = common::Setting<
    "-maxtxfee=<amt>", common::Unused, common::SettingOptions{.legacy = true}>
    ::Category<OptionsCategory::HIDDEN>;

using MaxFeeRateHidden = common::Setting<
    "-maxfeerate=<amt>", common::Unused, common::SettingOptions{.legacy = true}>
    ::Category<OptionsCategory::HIDDEN>;

using MinTxFeeHidden = common::Setting<
    "-mintxfee=<amt>", common::Unused, common::SettingOptions{.legacy = true}>
    ::Category<OptionsCategory::HIDDEN>;

using SignerHidden = common::Setting<
    "-signer=<cmd>", common::Unused, common::SettingOptions{.legacy = true}>
    ::Category<OptionsCategory::HIDDEN>;

using SpendZeroConfChangeHidden = common::Setting<
    "-spendzeroconfchange", common::Unused, common::SettingOptions{.legacy = true}>
    ::Category<OptionsCategory::HIDDEN>;

using TxConfirmTargetHidden = common::Setting<
    "-txconfirmtarget=<n>", common::Unused, common::SettingOptions{.legacy = true}>
    ::Category<OptionsCategory::HIDDEN>;

using WalletBroadcastHidden = common::Setting<
    "-walletbroadcast", common::Unused, common::SettingOptions{.legacy = true}>
    ::Category<OptionsCategory::HIDDEN>;

using WalletDirHidden = common::Setting<
    "-walletdir=<dir>", common::Unused, common::SettingOptions{.legacy = true}>
    ::Category<OptionsCategory::HIDDEN>;

using WalletNotifyHidden = common::Setting<
    "-walletnotify=<cmd>", common::Unused, common::SettingOptions{.legacy = true}>
    ::Category<OptionsCategory::HIDDEN>;

using WalletRbfHidden = common::Setting<
    "-walletrbf", common::Unused, common::SettingOptions{.legacy = true}>
    ::Category<OptionsCategory::HIDDEN>;

using WalletRejectLongChainsHidden = common::Setting<
    "-walletrejectlongchains", common::Unused, common::SettingOptions{.legacy = true}>
    ::Category<OptionsCategory::HIDDEN>;

using WalletCrossChainHidden = common::Setting<
    "-walletcrosschain", common::Unused, common::SettingOptions{.legacy = true}>
    ::Category<OptionsCategory::HIDDEN>;

using UnsafeSqliteSyncHidden = common::Setting<
    "-unsafesqlitesync", common::Unused, common::SettingOptions{.legacy = true}>
    ::Category<OptionsCategory::HIDDEN>;

} // namespace settings

#endif // BITCOIN_DUMMYWALLET_SETTINGS_H
