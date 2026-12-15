// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#ifndef BITCOIN_NODE_BLOCKMANAGER_SETTINGS_H
#define BITCOIN_NODE_BLOCKMANAGER_SETTINGS_H

#include <common/setting.h>
#include <kernel/blockmanager_opts.h>

#include <string>
#include <vector>

namespace settings {

using BlocksXor = common::Setting<
    "-blocksxor", std::optional<bool>, common::SettingOptions{.legacy = true},
    "Whether an XOR-key applies to blocksdir *.dat files. "
                             "The created XOR-key will be zeros for an existing blocksdir or when `-blocksxor=0` is "
                             "set, and random for a freshly initialized blocksdir. "
                             "(default: %u)">
    ::HelpArgs<kernel::DEFAULT_XOR_BLOCKSDIR>;

} // namespace settings

#endif // BITCOIN_NODE_BLOCKMANAGER_SETTINGS_H
