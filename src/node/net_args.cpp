// Copyright (c) 2026-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#include <node/net_args.h>

#include <common/args.h>

namespace node {

std::vector<std::string> GetOutboundNetArgs(const ArgsManager& args)
{
    auto nets{args.GetArgs("-outboundnet")};
    const auto deprecated_nets{args.GetArgs("-onlynet")};
    nets.insert(nets.end(), deprecated_nets.begin(), deprecated_nets.end());
    return nets;
}

} // namespace node
