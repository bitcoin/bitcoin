// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#ifndef BITCOIN_HTTPSERVER_SETTINGS_H
#define BITCOIN_HTTPSERVER_SETTINGS_H

#include <chainparamsbase.h>
#include <common/setting.h>
#include <httpserver.h>

#include <string>
#include <vector>

namespace settings {

using RpcPort = common::Setting<
    "-rpcport=<port>", int64_t, common::SettingOptions{.legacy = true, .network_only = true},
    "Listen for JSON-RPC connections on <port> (default: %u, testnet3: %u, testnet4: %u, signet: %u, regtest: %u)">
    ::DefaultFn<[] { return BaseParams().RPCPort(); }>
    ::HelpFn<[](const auto& help, const auto& defaultBaseParams, const auto& testnetBaseParams, const auto& testnet4BaseParams, const auto& signetBaseParams, const auto& regtestBaseParams) { return help.Format(defaultBaseParams->RPCPort(), testnetBaseParams->RPCPort(), testnet4BaseParams->RPCPort(), signetBaseParams->RPCPort(), regtestBaseParams->RPCPort()); }>
    ::Category<OptionsCategory::RPC>;

using RpcAllowIp = common::Setting<
    "-rpcallowip=<ip>", std::vector<std::string>, common::SettingOptions{.legacy = true},
    "Allow JSON-RPC connections from specified source. Valid values for <ip> are a single IP (e.g. 1.2.3.4), a network/netmask (e.g. 1.2.3.4/255.255.255.0), a network/CIDR (e.g. 1.2.3.4/24), all ipv4 (0.0.0.0/0), or all ipv6 (::/0). RFC4193 is allowed only if -cjdnsreachable=0. This option can be specified multiple times">
    ::Category<OptionsCategory::RPC>;

using RpcServerTimeout = common::Setting<
    "-rpcservertimeout=<n>", int64_t, common::SettingOptions{.legacy = true, .debug_only = true},
    "Timeout during HTTP requests (default: %d)">
    ::Default<DEFAULT_HTTP_SERVER_TIMEOUT>
    ::Category<OptionsCategory::RPC>;

using RpcWorkQueue = common::Setting<
    "-rpcworkqueue=<n>", int, common::SettingOptions{.legacy = true, .debug_only = true},
    "Set the maximum depth of the work queue to service RPC calls (default: %d)">
    ::Default<DEFAULT_HTTP_WORKQUEUE>
    ::Category<OptionsCategory::RPC>;

using RpcThreads = common::Setting<
    "-rpcthreads=<n>", int, common::SettingOptions{.legacy = true},
    "Set the number of threads to service RPC calls (default: %d)">
    ::Default<DEFAULT_HTTP_THREADS>
    ::Category<OptionsCategory::RPC>;

} // namespace settings

#endif // BITCOIN_HTTPSERVER_SETTINGS_H
