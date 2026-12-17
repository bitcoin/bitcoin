// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#ifndef BITCOIN_NODE_MEMPOOL_SETTINGS_H
#define BITCOIN_NODE_MEMPOOL_SETTINGS_H

#include <common/setting.h>
#include <kernel/mempool_options.h>
#include <policy/feerate.h>
#include <txgraph.h>
#include <util/moneystr.h>

#include <string>
#include <vector>

namespace settings {

using MaxMemPool = common::Setting<
    "-maxmempool=<n>", std::optional<int64_t>, common::SettingOptions{.legacy = true},
    "Keep the transaction memory pool below <n> megabytes (default: %u)">
    ::HelpArgs<DEFAULT_MAX_MEMPOOL_SIZE_MB>;

using MempoolExpiry = common::Setting<
    "-mempoolexpiry=<n>", std::optional<int64_t>, common::SettingOptions{.legacy = true},
    "Do not keep transactions in the mempool longer than <n> hours (default: %u)">
    ::HelpArgs<DEFAULT_MEMPOOL_EXPIRY_HOURS>;

using CheckMempool = common::Setting<
    "-checkmempool=<n>", int64_t, common::SettingOptions{.legacy = true, .debug_only = true},
    "Run mempool consistency checks every <n> transactions. Use 0 to disable. (default: %u, regtest: %u)">
    ::HelpFn<[](const auto& help, const auto& defaultChainParams, const auto& regtestChainParams) { return help.Format(defaultChainParams->DefaultConsistencyChecks(), regtestChainParams->DefaultConsistencyChecks()); }>
    ::Category<OptionsCategory::DEBUG_TEST>;

using LimitAncestorCount = common::Setting<
    "-limitancestorcount=<n>", int64_t, common::SettingOptions{.legacy = true, .debug_only = true},
    "Deprecated setting to not accept transactions if number of in-mempool ancestors is <n> or more (default: %u); replaced by cluster limits (see -limitclustercount) and only used by wallet for coin selection">
    ::HelpArgs<DEFAULT_ANCESTOR_LIMIT>
    ::Category<OptionsCategory::DEBUG_TEST>;

using LimitDescendantCount = common::Setting<
    "-limitdescendantcount=<n>", int64_t, common::SettingOptions{.legacy = true, .debug_only = true},
    "Deprecated setting to not accept transactions if any ancestor would have <n> or more in-mempool descendants (default: %u); replaced by cluster limits (see -limitclustercount) and only used by wallet for coin selection">
    ::HelpArgs<DEFAULT_DESCENDANT_LIMIT>
    ::Category<OptionsCategory::DEBUG_TEST>;

using LimitClusterCount = common::Setting<
    "-limitclustercount=<n>", int64_t, common::SettingOptions{.legacy = true, .debug_only = true},
    "Do not accept transactions into mempool which are directly or indirectly connected to <n> or more other unconfirmed transactions (default: %u, maximum: %u)">
    ::HelpArgs<DEFAULT_CLUSTER_LIMIT, MAX_CLUSTER_COUNT_LIMIT>
    ::Category<OptionsCategory::DEBUG_TEST>;

using LimitClusterSize = common::Setting<
    "-limitclustersize=<n>", std::optional<int64_t>, common::SettingOptions{.legacy = true, .debug_only = true},
    "Do not accept transactions whose virtual size with all in-mempool connected transactions exceeds <n> kilobytes (default: %u)">
    ::HelpArgs<DEFAULT_CLUSTER_SIZE_LIMIT_KVB>
    ::Category<OptionsCategory::DEBUG_TEST>;

using AcceptNonstdTxn = common::Setting<
    "-acceptnonstdtxn", bool, common::SettingOptions{.legacy = true, .debug_only = true},
    "Relay and mine \"non-standard\" transactions (test networks only; default: %u)">
    ::Default<DEFAULT_ACCEPT_NON_STD_TXN>
    ::Category<OptionsCategory::NODE_RELAY>;

using IncrementalRelayFee = common::Setting<
    "-incrementalrelayfee=<amt>", std::optional<std::string>, common::SettingOptions{.legacy = true, .debug_only = true},
    "Fee rate (in %s/kvB) used to define cost of relay, used for mempool limiting and replacement policy. (default: %s)">
    ::HelpFn<[](const auto& help) { return help.Format(CURRENCY_UNIT, FormatMoney(DEFAULT_INCREMENTAL_RELAY_FEE)); }>
    ::Category<OptionsCategory::NODE_RELAY>;

using DustRelayFee = common::Setting<
    "-dustrelayfee=<amt>", std::optional<std::string>, common::SettingOptions{.legacy = true, .debug_only = true},
    "Fee rate (in %s/kvB) used to define dust, the value of an output such that it will cost more than its value in fees at this fee rate to spend it. (default: %s)">
    ::HelpFn<[](const auto& help) { return help.Format(CURRENCY_UNIT, FormatMoney(DUST_RELAY_TX_FEE)); }>
    ::Category<OptionsCategory::NODE_RELAY>;

using DataCarrier = common::Setting<
    "-datacarrier", bool, common::SettingOptions{.legacy = true},
    "Relay and mine data carrier transactions (default: %u)">
    ::Default<DEFAULT_ACCEPT_DATACARRIER>
    ::Category<OptionsCategory::NODE_RELAY>;

using DataCarrierSize = common::Setting<
    "-datacarriersize", int64_t, common::SettingOptions{.legacy = true},
    "Relay and mine transactions whose data-carrying raw scriptPubKeys in aggregate are of this size or less, allowing multiple outputs (default: %u)">
    ::Default<MAX_OP_RETURN_RELAY>
    ::Category<OptionsCategory::NODE_RELAY>;

using PermitBareMultiSig = common::Setting<
    "-permitbaremultisig", bool, common::SettingOptions{.legacy = true},
    "Relay transactions creating non-P2SH multisig outputs (default: %u)">
    ::Default<DEFAULT_PERMIT_BAREMULTISIG>
    ::Category<OptionsCategory::NODE_RELAY>;

using MinRelayTxFee = common::Setting<
    "-minrelaytxfee=<amt>", std::optional<std::string>, common::SettingOptions{.legacy = true},
    "Fees (in %s/kvB) smaller than this are considered zero fee for relaying, mining and transaction creation (default: %s)">
    ::HelpFn<[](const auto& help) { return help.Format(CURRENCY_UNIT, FormatMoney(DEFAULT_MIN_RELAY_TX_FEE)); }>
    ::Category<OptionsCategory::NODE_RELAY>;

} // namespace settings

#endif // BITCOIN_NODE_MEMPOOL_SETTINGS_H
