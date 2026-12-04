// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit/.

#ifndef BITCOIN_CRYPTO_MLDSA65_H
#define BITCOIN_CRYPTO_MLDSA65_H

#include <stddef.h>

#define MLDSA65_PUBLIC_KEY_SIZE 1952
#define MLDSA65_SIGNATURE_SIZE 3309

#ifdef __cplusplus
extern "C" {
#endif

/** Verify pure ML-DSA-65 with the bounded sampling rules from FIPS 204 Appendix C. */
int bitcoin_mldsa65_verify(const unsigned char* signature, size_t signature_len,
                           const unsigned char* public_key, size_t public_key_len,
                           const unsigned char* message, size_t message_len,
                           const unsigned char* context, size_t context_len);

#ifdef __cplusplus
}
#endif

#endif // BITCOIN_CRYPTO_MLDSA65_H
