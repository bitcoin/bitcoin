// Copyright (c) 2014-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <zmq/zmqutil.h>

#include <netaddress.h>
#include <netbase.h>
#include <util/log.h>
#include <util/strencodings.h>

#include <zmq.h>

#include <cerrno>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

void zmqError(const std::string& str)
{
    LogDebug(BCLog::ZMQ, "Error: %s, msg: %s\n", str, zmq_strerror(errno));
}

std::optional<std::string> ZMQAddressKey(const std::string& address)
{
    constexpr std::string_view TCP_PREFIX{"tcp://"};
    if (!address.starts_with(TCP_PREFIX)) {
        // Non-TCP transports (ipc, inproc, ...) are already unambiguous.
        return address;
    }

    const std::string host_port{address.substr(TCP_PREFIX.size())};
    uint16_t port{0};
    std::string host;
    if (!SplitHostPort(host_port, port, host) || port == 0) {
        return std::nullopt;
    }

    // With ZMQ_IPV6 disabled (as for these hosts), libzmq binds the IPv4
    // wildcard address when the host is empty or "*".
    if (host.empty() || host == "*") {
        return CService{CNetAddr{in_addr{}}, port}.ToStringAddrPort();
    }

    const std::vector<CNetAddr> resolved{LookupHost(host, /*nMaxSolutions=*/0, /*fAllowLookup=*/true)};
    if (resolved.empty()) {
        return std::nullopt;
    }

    // IsZMQAddressIPV6() only enables ZMQ_IPV6 for numeric IPv6 addresses.
    // For hostnames, libzmq resolves and binds IPv4, so prefer an IPv4 result
    // to make the canonical key match the actual socket endpoint.
    const bool is_ipv6_literal{[&] {
        const std::optional<CNetAddr> addr{LookupHost(host, /*fAllowLookup=*/false)};
        return addr && addr->IsIPv6();
    }()};
    for (const CNetAddr& addr : resolved) {
        if (is_ipv6_literal ? addr.IsIPv6() : addr.IsIPv4()) {
            return CService{addr, port}.ToStringAddrPort();
        }
    }
    return CService{resolved.front(), port}.ToStringAddrPort();
}
