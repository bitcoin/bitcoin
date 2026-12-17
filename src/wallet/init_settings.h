// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#ifndef BITCOIN_WALLET_INIT_SETTINGS_H
#define BITCOIN_WALLET_INIT_SETTINGS_H

#include <common/setting.h>
#include <outputtype.h>
#include <policy/feerate.h>
#include <util/moneystr.h>
#include <wallet/coincontrol.h>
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

using Wallet = common::Setting<
    "-wallet=<path>", std::vector<std::string>, common::SettingOptions{.legacy = true, .network_only = true},
    "Specify wallet path to load at startup. Can be used multiple times to load multiple wallets. Path is to a directory containing wallet data and log files. If the path is not absolute, it is interpreted relative to <walletdir>. This only loads existing wallets and does not create new ones. For backwards compatibility this also accepts names of existing top-level data files in <walletdir>.">
    ::Category<OptionsCategory::WALLET>;

using AddressType = common::Setting<
    "-addresstype", std::string, common::SettingOptions{.legacy = true},
    "What type of addresses to use (%s, default: \"%s\")">
    ::HelpFn<[](const auto& help) { return help.Format(FormatAllOutputTypes(), FormatOutputType(DEFAULT_ADDRESS_TYPE)); }>
    ::Category<OptionsCategory::WALLET>;

using AvoidPartialSpends = common::Setting<
    "-avoidpartialspends", bool, common::SettingOptions{.legacy = true},
    "Group outputs by address, selecting many (possibly all) or none, instead of selecting on a per-output basis. Privacy is improved as addresses are mostly swept with fewer transactions and outputs are aggregated in clean change addresses. It may result in higher fees due to less optimal coin selection caused by this added limitation and possibly a larger-than-necessary number of inputs being used. Always enabled for wallets with \"avoid_reuse\" enabled, otherwise default: %u.">
    ::DefaultFn<[] { return DEFAULT_AVOIDPARTIALSPENDS; }>
    ::Category<OptionsCategory::WALLET>;

using ChangeType = common::Setting<
    "-changetype", std::string, common::SettingOptions{.legacy = true},
    "What type of change to use (%s). Default is \"legacy\" when "
                   "-addresstype=legacy, else it is an implementation detail.">
    ::HelpFn<[](const auto& help) { return help.Format(FormatAllOutputTypes()); }>
    ::Category<OptionsCategory::WALLET>;

using ConsolidateFeeRate = common::Setting<
    "-consolidatefeerate=<amt>", std::optional<std::string>, common::SettingOptions{.legacy = true},
    "The maximum feerate (in %s/kvB) at which transaction building may use more inputs than strictly necessary so that the wallet's UTXO pool can be reduced (default: %s).">
    ::HelpFn<[](const auto& help) { return help.Format(CURRENCY_UNIT, FormatMoney(DEFAULT_CONSOLIDATE_FEERATE)); }>
    ::Category<OptionsCategory::WALLET>;

using DiscardFee = common::Setting<
    "-discardfee=<amt>", std::optional<std::string>, common::SettingOptions{.legacy = true},
    "The fee rate (in %s/kvB) that indicates your tolerance for discarding change by adding it to the fee (default: %s). "
                                                                "Note: An output is discarded if it is dust at this rate, but we will always discard up to the dust relay fee and a discard fee above that is limited by the fee estimate for the longest target">
    ::HelpFn<[](const auto& help) { return help.Format(CURRENCY_UNIT, FormatMoney(DEFAULT_DISCARD_FEE)); }>
    ::Category<OptionsCategory::WALLET>;

using FallbackFee = common::Setting<
    "-fallbackfee=<amt>", std::optional<std::string>, common::SettingOptions{.legacy = true},
    "A fee rate (in %s/kvB) that will be used when fee estimation has insufficient data. 0 to entirely disable the fallbackfee feature. (default: %s)">
    ::HelpFn<[](const auto& help) { return help.Format(CURRENCY_UNIT, FormatMoney(DEFAULT_FALLBACK_FEE)); }>
    ::Category<OptionsCategory::WALLET>;

using KeyPool = common::Setting<
    "-keypool=<n>", int64_t, common::SettingOptions{.legacy = true},
    "Set key pool size to <n> (default: %u). Warning: Smaller sizes may increase the risk of losing funds when restoring from an old backup, if none of the addresses in the original keypool have been used.">
    ::Default<DEFAULT_KEYPOOL_SIZE>
    ::Category<OptionsCategory::WALLET>;

using MaxApsFee = common::Setting<
    "-maxapsfee=<n>", std::optional<std::string>, common::SettingOptions{.legacy = true},
    "Spend up to this amount in additional (absolute) fees (in %s) if it allows the use of partial spend avoidance (default: %s)">
    ::HelpFn<[](const auto& help) { return help.Format(CURRENCY_UNIT, FormatMoney(DEFAULT_MAX_AVOIDPARTIALSPEND_FEE)); }>
    ::Category<OptionsCategory::WALLET>;

using MaxTxFee = common::Setting<
    "-maxtxfee=<amt>", std::optional<std::string>, common::SettingOptions{.legacy = true},
    "Maximum total fees (in %s) to use in a single wallet transaction; setting this too low may abort large transactions (default: %s)">
    ::HelpFn<[](const auto& help) { return help.Format(CURRENCY_UNIT, FormatMoney(DEFAULT_TRANSACTION_MAXFEE)); }>
    ::Category<OptionsCategory::DEBUG_TEST>;

using MaxFeeRate = common::Setting<
    "-maxfeerate=<amt>", std::optional<std::string>, common::SettingOptions{.legacy = true},
    "Maximum fee rate (in %s/kvB) for wallet transactions (default: %s)">
    ::HelpFn<[](const auto& help) { return help.Format(CURRENCY_UNIT, FormatMoney(DEFAULT_MAX_TRANSACTION_FEERATE.GetFeePerK())); }>
    ::Category<OptionsCategory::WALLET>;

using MinTxFee = common::Setting<
    "-mintxfee=<amt>", std::optional<std::string>, common::SettingOptions{.legacy = true},
    "Fee rates (in %s/kvB) smaller than this are considered zero fee for transaction creation (default: %s)">
    ::HelpFn<[](const auto& help) { return help.Format(CURRENCY_UNIT, FormatMoney(DEFAULT_TRANSACTION_MINFEE)); }>
    ::Category<OptionsCategory::WALLET>;

using Signer = common::Setting<
    "-signer=<cmd>", std::string, common::SettingOptions{.legacy = true},
    "External signing tool, see doc/external-signer.md">
    ::Category<OptionsCategory::WALLET>;

using SpendZeroConfChange = common::Setting<
    "-spendzeroconfchange", bool, common::SettingOptions{.legacy = true},
    "Spend unconfirmed change when sending transactions (default: %u)">
    ::Default<DEFAULT_SPEND_ZEROCONF_CHANGE>
    ::Category<OptionsCategory::WALLET>;

using TxConfirmTarget = common::Setting<
    "-txconfirmtarget=<n>", int64_t, common::SettingOptions{.legacy = true},
    "Include enough fee so transactions begin confirmation on average within n blocks (default: %u)">
    ::Default<DEFAULT_TX_CONFIRM_TARGET>
    ::Category<OptionsCategory::WALLET>;

using WalletBroadcast = common::Setting<
    "-walletbroadcast", bool, common::SettingOptions{.legacy = true},
    "Make the wallet broadcast transactions (default: %u)">
    ::Default<DEFAULT_WALLETBROADCAST>
    ::Category<OptionsCategory::WALLET>;

using WalletDir = common::Setting<
    "-walletdir=<dir>", fs::path, common::SettingOptions{.legacy = true, .network_only = true},
    "Specify directory to hold wallets (default: <datadir>/wallets if it exists, otherwise <datadir>)">
    ::Category<OptionsCategory::WALLET>;

using WalletNotify = common::Setting<
    "-walletnotify=<cmd>", std::string, common::SettingOptions{.legacy = true},
    "Execute command when a wallet transaction changes. %s in cmd is replaced by TxID, %w is replaced by wallet name, %b is replaced by the hash of the block including the transaction (set to 'unconfirmed' if the transaction is not included) and %h is replaced by the block height (-1 if not included). %w is not currently implemented on windows. On systems where %w is supported, it should NOT be quoted because this would break shell escaping used to invoke the command.">
    ::Category<OptionsCategory::WALLET>;

using WalletRbf = common::Setting<
    "-walletrbf", std::optional<bool>, common::SettingOptions{.legacy = true},
    "(DEPRECATED) Send transactions with full-RBF opt-in enabled (default: %u)">
    ::HelpArgs<DEFAULT_WALLET_RBF>
    ::Category<OptionsCategory::WALLET>;

using WalletRejectLongChains = common::Setting<
    "-walletrejectlongchains", bool, common::SettingOptions{.legacy = true, .debug_only = true},
    "Wallet will not create transactions that violate mempool chain limits (default: %u)">
    ::Default<DEFAULT_WALLET_REJECT_LONG_CHAINS>
    ::Category<OptionsCategory::WALLET_DEBUG_TEST>;

using WalletCrossChain = common::Setting<
    "-walletcrosschain", bool, common::SettingOptions{.legacy = true, .debug_only = true},
    "Allow reusing wallet files across chains (default: %u)">
    ::Default<DEFAULT_WALLETCROSSCHAIN>
    ::Category<OptionsCategory::WALLET_DEBUG_TEST>;

using UnsafeSqliteSync = common::Setting<
    "-unsafesqlitesync", bool, common::SettingOptions{.legacy = true, .debug_only = true},
    "Set SQLite synchronous=OFF to disable waiting for the database to sync to disk. This is unsafe and can cause data loss and corruption. This option is only used by tests to improve their performance (default: false)">
    ::Category<OptionsCategory::WALLET_DEBUG_TEST>;

} // namespace settings
} // namespace wallet

#endif // BITCOIN_WALLET_INIT_SETTINGS_H
