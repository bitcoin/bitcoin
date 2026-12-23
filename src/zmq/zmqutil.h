// Copyright (c) 2014-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_ZMQ_ZMQUTIL_H
#define BITCOIN_ZMQ_ZMQUTIL_H

#include <optional>
#include <string>

void zmqError(const std::string& str);

/** Prefix for unix domain socket addresses (which are local filesystem paths) */
inline const std::string ADDR_PREFIX_IPC = "ipc://"; // used by libzmq, example "ipc:///root/path/to/file"

/**
 * Return a canonical key for a ZMQ address so that equivalent endpoints share
 * a socket. For example, tcp://localhost:1234 and tcp://127.0.0.1:1234 map to
 * the same key when localhost resolves to 127.0.0.1.
 *
 * Returns std::nullopt if the address cannot be parsed.
 */
std::optional<std::string> ZMQAddressKey(const std::string& address);

#endif // BITCOIN_ZMQ_ZMQUTIL_H
