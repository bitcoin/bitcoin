// Copyright (c) 2023-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#include <node/peerman_args.h>

#include <common/args.h>
#include <init_settings.h>
#include <net_processing.h>
#include <node/peerman_settings.h>

#include <algorithm>
#include <limits>

namespace node {

void ApplyArgsManOptions(const ArgsManager& argsman, PeerManager::Options& options)
{
    if (auto value{settings::TxReconciliation::Get(argsman)}) options.reconcile_txs = *value;

    if (auto value{settings::BlockReconstructionExtraTxn::Get(argsman)}) {
        options.max_extra_txs = uint32_t((std::clamp<int64_t>(*value, 0, std::numeric_limits<uint32_t>::max())));
    }

    if (auto value{settings::CaptureMessages::Get(argsman)}) options.capture_messages = *value;

    if (auto value{settings::BlocksOnly::Get(argsman)}) options.ignore_incoming_txs = *value;

    if (auto value{settings::TxSendRate::Get(argsman)}) {
        options.tx_send_rate = uint32_t(std::clamp<int64_t>(*value, 1, 1000));
    }

    if (auto value{settings::PrivateBroadcast::Get(argsman)}) options.private_broadcast = *value;
}

} // namespace node

