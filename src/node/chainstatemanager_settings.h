// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#ifndef BITCOIN_NODE_CHAINSTATEMANAGER_SETTINGS_H
#define BITCOIN_NODE_CHAINSTATEMANAGER_SETTINGS_H

#include <common/setting.h>
#include <kernel/chainstatemanager_opts.h>
#include <node/settings.h>
#include <script/sigcache.h>

#include <string>
#include <vector>

namespace settings {

using AssumeValid = common::Setting<
    "-assumevalid=<hex>", std::optional<std::string>, common::SettingOptions{.legacy = true},
    "If this block is in the chain assume that it and its ancestors are valid and potentially skip their script verification (0 to verify all, default: %s, testnet3: %s, testnet4: %s, signet: %s)">
    ::HelpFn<[](const auto& help, const auto& defaultChainParams, const auto& testnetChainParams, const auto& testnet4ChainParams, const auto& signetChainParams) { return help.Format(defaultChainParams->GetConsensus().defaultAssumeValid.GetHex(), testnetChainParams->GetConsensus().defaultAssumeValid.GetHex(), testnet4ChainParams->GetConsensus().defaultAssumeValid.GetHex(), signetChainParams->GetConsensus().defaultAssumeValid.GetHex()); }>;

using MinimumChainWork = common::Setting<
    "-minimumchainwork=<hex>", std::optional<std::string>, common::SettingOptions{.legacy = true, .debug_only = true},
    "Minimum work assumed to exist on a valid chain in hex (default: %s, testnet3: %s, testnet4: %s, signet: %s)">
    ::HelpFn<[](const auto& help, const auto& defaultChainParams, const auto& testnetChainParams, const auto& testnet4ChainParams, const auto& signetChainParams) { return help.Format(defaultChainParams->GetConsensus().nMinimumChainWork.GetHex(), testnetChainParams->GetConsensus().nMinimumChainWork.GetHex(), testnet4ChainParams->GetConsensus().nMinimumChainWork.GetHex(), signetChainParams->GetConsensus().nMinimumChainWork.GetHex()); }>;

using Par = common::Setting<
    "-par=<n>", int64_t, common::SettingOptions{.legacy = true},
    "Set the number of script verification threads (0 = auto, up to %d, <0 = leave that many cores free, default: %d)">
    ::Default<DEFAULT_SCRIPTCHECK_THREADS>
    ::HelpArgs<MAX_SCRIPTCHECK_THREADS, DEFAULT_SCRIPTCHECK_THREADS>;

using PrevoutFetchThreads = common::Setting<
    "-prevoutfetchthreads=<n>", std::optional<int32_t>, common::SettingOptions{.legacy = true},
    "Set the number of threads used to prefetch block input prevouts from the chainstate database (0 disables, up to %d, default: %d). Negative values are rejected.">
    ::HelpArgs<MAX_PREVOUTFETCH_THREADS, DEFAULT_PREVOUTFETCH_THREADS>;

using CheckBlockIndex = common::Setting<
    "-checkblockindex", std::optional<std::string>, common::SettingOptions{.legacy = true, .debug_only = true},
    "Do a consistency check for the block tree, chainstate, and other validation data structures every <n> operations. Use 0 to disable. (default: %u, regtest: %u)">
    ::HelpFn<[](const auto& help, const auto& defaultChainParams, const auto& regtestChainParams) { return help.Format(defaultChainParams->DefaultConsistencyChecks(), regtestChainParams->DefaultConsistencyChecks()); }>
    ::Category<OptionsCategory::DEBUG_TEST>;

using MaxSigCacheSize = common::Setting<
    "-maxsigcachesize=<n>", std::optional<int64_t>, common::SettingOptions{.legacy = true, .debug_only = true},
    "Limit sum of signature cache and script execution cache sizes to <n> MiB (default: %u)">
    ::HelpArgs<(DEFAULT_VALIDATION_CACHE_BYTES >> 20)>
    ::Category<OptionsCategory::DEBUG_TEST>;

using MaxTipAge = common::Setting<
    "-maxtipage=<n>", std::optional<int64_t>, common::SettingOptions{.legacy = true, .debug_only = true},
    "Maximum tip age in seconds to consider node in initial block download (default: %u)">
    ::HelpArgs<Ticks<std::chrono::seconds>(DEFAULT_MAX_TIP_AGE)>
    ::Category<OptionsCategory::DEBUG_TEST>;

} // namespace settings

#endif // BITCOIN_NODE_CHAINSTATEMANAGER_SETTINGS_H
