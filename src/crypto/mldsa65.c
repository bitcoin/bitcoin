// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit/.

#include "mldsa65.h"

#define MLD_CONFIG_PARAMETER_SET 65
#define MLD_CONFIG_NAMESPACE_PREFIX bitcoin_mldsa65_native
#define MLD_CONFIG_NO_KEYPAIR_API
#define MLD_CONFIG_NO_SIGN_API
#define MLD_CONFIG_NO_RANDOMIZED_API
#define MLD_CONFIG_SERIAL_FIPS202_ONLY
#define MLD_CONFIG_REDUCE_RAM
#define MLD_CONFIG_NO_ASM
#include "mldsa/src/common.h"
#include "mldsa/src/symmetric.h"
#include "mldsa/mldsa_native.h"

enum { REJ_NTT_BYTES = 894, SAMPLE_IN_BALL_BYTES = 221 };
_Static_assert(MLDSA65_PUBLIC_KEY_SIZE == MLDSA_PUBLICKEYBYTES(65), "ML-DSA-65 public key size");
_Static_assert(MLDSA65_SIGNATURE_SIZE == MLDSA_BYTES(65), "ML-DSA-65 signature size");

static int matrix_within_bound(const uint8_t rho[MLDSA_SEEDBYTES])
{
    uint8_t seed[MLDSA_SEEDBYTES + 2];
    MLD_ALIGN uint8_t bytes[((REJ_NTT_BYTES + SHAKE128_RATE - 1) / SHAKE128_RATE) * SHAKE128_RATE];
    mld_memcpy(seed, rho, MLDSA_SEEDBYTES);
    for (uint8_t row = 0; row < MLDSA_K; ++row) {
        for (uint8_t col = 0; col < MLDSA_L; ++col) {
            seed[MLDSA_SEEDBYTES] = col;
            seed[MLDSA_SEEDBYTES + 1] = row;
            mld_xof128_ctx xof;
            mld_xof128_init(&xof);
            mld_xof128_absorb_once(&xof, seed, sizeof(seed));
            mld_xof128_squeezeblocks(bytes, sizeof(bytes) / SHAKE128_RATE, &xof);
            mld_xof128_release(&xof);

            unsigned int accepted = 0;
            for (size_t pos = 0; pos < REJ_NTT_BYTES && accepted < MLDSA_N; pos += 3) {
                uint32_t coefficient = (uint32_t)bytes[pos] | ((uint32_t)bytes[pos + 1] << 8) |
                                       ((uint32_t)(bytes[pos + 2] & 0x7f) << 16);
                accepted += coefficient < MLDSA_Q;
            }
            if (accepted != MLDSA_N) return 0;
        }
    }
    return 1;
}

static int challenge_within_bound(const uint8_t seed[MLDSA_CTILDEBYTES])
{
    uint8_t bytes[SAMPLE_IN_BALL_BYTES];
    mld_shake256(bytes, sizeof(bytes), seed, MLDSA_CTILDEBYTES);
    unsigned int index = MLDSA_N - MLDSA_TAU;
    for (size_t pos = 8; pos < sizeof(bytes) && index < MLDSA_N; ++pos) {
        if (bytes[pos] <= index) ++index;
    }
    return index == MLDSA_N;
}

int bitcoin_mldsa65_verify(const unsigned char* signature, size_t signature_len,
                           const unsigned char* public_key, size_t public_key_len,
                           const unsigned char* message, size_t message_len,
                           const unsigned char* context, size_t context_len)
{
    if (signature_len != MLDSA65_SIGNATURE_SIZE || public_key_len != MLDSA65_PUBLIC_KEY_SIZE || context_len > 255) return 0;

    // Establish termination of the pinned verifier's public-input sampling loops
    // before calling it. The first bytes of the key and signature encode rho and c-tilde.
    if (!challenge_within_bound(signature) || !matrix_within_bound(public_key)) return 0;
    return bitcoin_mldsa65_native_verify(signature, message, message_len, context, context_len, public_key) == 0;
}

#include "mldsa/mldsa_native.c"
