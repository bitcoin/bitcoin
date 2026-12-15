// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#ifndef BITCOIN_NODE_PEERMAN_SETTINGS_H
#define BITCOIN_NODE_PEERMAN_SETTINGS_H

#include <common/setting.h>
#include <net_processing.h>

#include <string>
#include <vector>

namespace settings {

using BlockReconstructionExtraTxn = common::Setting<
    "-blockreconstructionextratxn=<n>", std::optional<int64_t>, common::SettingOptions{.legacy = true},
    "Extra transactions to keep in memory for compact block reconstructions (default: %u)">
    ::HelpArgs<DEFAULT_BLOCK_RECONSTRUCTION_EXTRA_TXN>;

using TxReconciliation = common::Setting<
    "-txreconciliation", std::optional<bool>, common::SettingOptions{.legacy = true, .debug_only = true},
    "Enable transaction reconciliations per BIP 330 (default: %d)">
    ::HelpArgs<DEFAULT_TXRECONCILIATION_ENABLE>
    ::Category<OptionsCategory::CONNECTION>;

using TxSendRate = common::Setting<
    "-txsendrate=<n>", std::optional<int64_t>, common::SettingOptions{.legacy = true, .debug_only = true},
    "Set the maximum ongoing rate for sending transactions to (inbound) peers (default: %u tx/s)">
    ::HelpArgs<DEFAULT_TX_SEND_RATE>
    ::Category<OptionsCategory::NODE_RELAY>;

} // namespace settings

#endif // BITCOIN_NODE_PEERMAN_SETTINGS_H
