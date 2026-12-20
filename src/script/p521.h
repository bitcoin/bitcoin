// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_SCRIPT_P521_H
#define BITCOIN_SCRIPT_P521_H

#include <span>

class uint256;

/** Verify a P-521 Schnorr signature (132 bytes) under a 66-byte packed66
 *  public key over a 32-byte message (bip-p521-tapscript). Returns false for
 *  any other sizes, a key that is not a curve point or has a reserved bit
 *  set, or an invalid signature. Thread-safe. */
bool P521Verify(std::span<const unsigned char> sig, std::span<const unsigned char> pubkey, const uint256& msg);

#endif // BITCOIN_SCRIPT_P521_H
