// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <script/p521.h>

#include <secp521r1.h>
#include <secp521r1_schnorrsig.h>
#include <uint256.h>

#include <cstddef>
#include <mutex>

namespace {
// bip-p521-tapscript key and signature sizes: a packed66 key and
// packed66(R) || s.
constexpr size_t P521_PUBKEY_BYTES{66};
constexpr size_t P521_SIG_BYTES{132};

//! Runs the library's self test once, as it asks before its static context
//! is used. A failure aborts.
void P521Selftest()
{
    static std::once_flag once;
    std::call_once(once, [] { secp521r1_selftest(); });
}
} // namespace

bool P521Verify(std::span<const unsigned char> sig, std::span<const unsigned char> pubkey, const uint256& msg)
{
    P521Selftest();
    // Only the 66-byte packed66 encoding: the parser also takes 67-byte
    // compressed and 133-byte uncompressed and hybrid keys, which are not
    // P-521 tapscript keys.
    if (pubkey.size() != P521_PUBKEY_BYTES || sig.size() != P521_SIG_BYTES) return false;
    secp521r1_pubkey pk;
    return secp521r1_ec_pubkey_parse(secp521r1_context_static, &pk, pubkey.data(), P521_PUBKEY_BYTES) &&
           secp521r1_schnorrsig_verify(secp521r1_context_static, sig.data(), msg.begin(), msg.size(), &pk);
}
