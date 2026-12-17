// Copyright (c) 2026-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#ifndef BITCOIN_NODE_NET_ARGS_H
#define BITCOIN_NODE_NET_ARGS_H

#include <string>
#include <vector>

class ArgsManager;

namespace node {
/** Return the networks given to -outboundnet and to its deprecated alias -onlynet. */
std::vector<std::string> GetOutboundNetArgs(const ArgsManager& args);
} // namespace node

#endif // BITCOIN_NODE_NET_ARGS_H
