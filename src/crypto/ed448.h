// Copyright (c) 2026-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit/.

#ifndef BITCOIN_CRYPTO_ED448_H
#define BITCOIN_CRYPTO_ED448_H

#include <cstddef>
#include <span>

inline constexpr size_t ED448_PUBLIC_KEY_SIZE{57};
inline constexpr size_t ED448_SIGNATURE_SIZE{114};

/** Verify a pure Ed448 signature with empty context under the draft witness rules. */
bool VerifyEd448(std::span<const unsigned char> pubkey, std::span<const unsigned char> signature,
                 std::span<const unsigned char> message);

#endif // BITCOIN_CRYPTO_ED448_H
