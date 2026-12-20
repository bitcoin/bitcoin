#ifndef SHRINCS_INTERNAL_H
#define SHRINCS_INTERNAL_H

#include <stddef.h>
#include <stdint.h>

/* SHRINCS parameters */
#define WOTS_C_CHAIN_BITS      4u
#define WOTS_C_CHAIN_LEN       16u
#define WOTS_C_CHAIN_COUNT     32u
#define WOTS_C_CHAINS_SIZE     512u
#define WOTS_C_CONSTANT_SUM    240u

#define WOTS_TW_CHAIN_BITS     4u
#define WOTS_TW_CHAIN_LEN      16u
#define WOTS_TW_CHAIN_COUNT1   32u
#define WOTS_TW_CHAIN_COUNT2   3u
#define WOTS_TW_CHAIN_COUNT    35u
#define WOTS_TW_CHAINS_SIZE    560u
#define WOTS_TW_CHECKSUM_MAX   480u

#define SPHX_LAYER_COUNT       5u
#define SPHX_XMSS_HEIGHT       9u
#define SPHX_XMSS_SIG_SIZE     704u   /* 560 + 9*16 */
#define SPHX_HYPERTREE_SIZE    3520u  /* 5 * 704 */
#define SPHX_FORS_HEIGHT       13u
#define SPHX_FORS_COUNT        10u
#define SPHX_FORS_DIGEST_SIZE  17u
#define SPHX_FORS_SIG_SIZE     2240u  /* 16 * 10 * 14 */
#define SPHX_TREE_INDEX_BITS   36u
#define SPHX_SIG_SIZE          5776u  /* 16 + 2240 + 3520 */

#define FXMSS_HEIGHT           255u
#define FXMSS_INDEX_BITS       64u

/* ADRS type flags */
#define ADRS_SL_WOTS_TW_HASH   0u
#define ADRS_SL_WOTS_TW_PK     1u
#define ADRS_SL_XMSS_TREE      2u
#define ADRS_SL_FORS_TREE      3u
#define ADRS_SL_FORS_ROOTS     4u
#define ADRS_SF_WOTS_C_HASH    16u
#define ADRS_SF_WOTS_C_PK      17u
#define ADRS_SF_FXMSS_TREE     18u
#define ADRS_SF_WOTS_C_GRIND   22u

/* ARM SHA-256 kernels. Call only after checking CPU support. */
void shrincs_arm_wots(const uint32_t midstate[8], const uint8_t adrs[22], const uint8_t *indexes,
                      uint32_t count, uint8_t *nodes, const uint32_t k[64]);
void shrincs_arm_fxmss(const uint32_t midstate[8], uint8_t node[16], const uint8_t *auth,
                       uint32_t depth, uint32_t height, uint64_t index, const uint32_t k[64]);

/* Backend verify entrypoints */
typedef int (*shrincs_verify_fn)(
    const uint8_t *message, size_t message_len,
    const uint8_t *signature, size_t signature_len,
    const uint8_t *ctx, size_t ctx_len,
    const uint8_t *pubkey, size_t pubkey_len
);

int shrincs_verify_scalar(
    const uint8_t *message, size_t message_len,
    const uint8_t *signature, size_t signature_len,
    const uint8_t *ctx, size_t ctx_len,
    const uint8_t *pubkey, size_t pubkey_len
);

int shrincs_verify_arm_sha256(
    const uint8_t *message, size_t message_len,
    const uint8_t *signature, size_t signature_len,
    const uint8_t *ctx, size_t ctx_len,
    const uint8_t *pubkey, size_t pubkey_len
);

int shrincs_verify_avx2(
    const uint8_t *message, size_t message_len,
    const uint8_t *signature, size_t signature_len,
    const uint8_t *ctx, size_t ctx_len,
    const uint8_t *pubkey, size_t pubkey_len
);

int shrincs_verify_shani(
    const uint8_t *message, size_t message_len,
    const uint8_t *signature, size_t signature_len,
    const uint8_t *ctx, size_t ctx_len,
    const uint8_t *pubkey, size_t pubkey_len
);

int shrincs_verify_avx512_shani(
    const uint8_t *message, size_t message_len,
    const uint8_t *signature, size_t signature_len,
    const uint8_t *ctx, size_t ctx_len,
    const uint8_t *pubkey, size_t pubkey_len
);

#endif /* SHRINCS_INTERNAL_H */
