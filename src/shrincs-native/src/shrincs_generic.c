#include "shrincs_verify.h"
#include "shrincs_internal.h"
#include <string.h>

/* Portable big-endian helpers */
static inline void store_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)(v);
}

static inline void store_be64(uint8_t *p, uint64_t v) {
    p[0] = (uint8_t)(v >> 56);
    p[1] = (uint8_t)(v >> 48);
    p[2] = (uint8_t)(v >> 40);
    p[3] = (uint8_t)(v >> 32);
    p[4] = (uint8_t)(v >> 24);
    p[5] = (uint8_t)(v >> 16);
    p[6] = (uint8_t)(v >> 8);
    p[7] = (uint8_t)(v);
}

/* Standard SHA-256 constants */
static const uint32_t SHA256_K[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
    0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
    0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
    0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
    0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
    0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

static const uint32_t SHA256_IV[8] = {
    0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
    0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
};

typedef struct {
    uint32_t state[8];
    uint64_t count; /* total bytes */
    uint8_t buf[64];
} sha256_ctx_t;

/* Build the same verifier twice on Arm so only the accelerated object
 * requires SHA-256 instructions and both compression functions can inline. */
#ifdef SHRINCS_ARM_SHA256
#include "sha256_arm.h"
#define VERIFY_ENTRY shrincs_verify_arm_sha256
#else
#define VERIFY_ENTRY shrincs_verify_scalar

static inline uint32_t load_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) |
           ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  |
           ((uint32_t)p[3]);
}

static inline uint32_t rotr32(uint32_t x, unsigned int n) {
    return (x >> n) | (x << (32u - n));
}

static void sha256_compress(uint32_t state[8], const uint8_t block[64]) {
    uint32_t w[64];
    for (int i = 0; i < 16; ++i) {
        w[i] = load_be32(block + i * 4);
    }
    for (int i = 16; i < 64; ++i) {
        uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
    uint32_t e = state[4], f = state[5], g = state[6], h = state[7];

    for (int i = 0; i < 64; ++i) {
        uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t temp1 = h + S1 + ch + SHA256_K[i] + w[i];
        uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t temp2 = S0 + maj;

        h = g; g = f; f = e; e = d + temp1;
        d = c; c = b; b = a; a = temp1 + temp2;
    }

    state[0] += a; state[1] += b; state[2] += c; state[3] += d;
    state[4] += e; state[5] += f; state[6] += g; state[7] += h;
}

#endif

static void sha256_init(sha256_ctx_t *ctx) {
    memcpy(ctx->state, SHA256_IV, sizeof(SHA256_IV));
    ctx->count = 0;
}

static void sha256_update(sha256_ctx_t *ctx, const uint8_t *data, size_t len) {
    size_t idx = (size_t)(ctx->count & 63u);
    ctx->count += len;

    if (idx > 0) {
        size_t take = 64u - idx;
        if (len < take) {
            memcpy(ctx->buf + idx, data, len);
            return;
        }
        memcpy(ctx->buf + idx, data, take);
        sha256_compress(ctx->state, ctx->buf);
        data += take;
        len -= take;
    }

    while (len >= 64u) {
        sha256_compress(ctx->state, data);
        data += 64u;
        len -= 64u;
    }

    if (len > 0) {
        memcpy(ctx->buf, data, len);
    }
}

static void sha256_final(sha256_ctx_t *ctx, uint8_t out[32]) {
    size_t idx = (size_t)(ctx->count & 63u);
    uint64_t bit_len = ctx->count * 8u;

    ctx->buf[idx++] = 0x80u;
    if (idx > 56u) {
        memset(ctx->buf + idx, 0, 64u - idx);
        sha256_compress(ctx->state, ctx->buf);
        idx = 0;
    }
    memset(ctx->buf + idx, 0, 56u - idx);
    store_be64(ctx->buf + 56u, bit_len);
    sha256_compress(ctx->state, ctx->buf);

    for (int i = 0; i < 8; ++i) {
        store_be32(out + i * 4, ctx->state[i]);
    }
}

static void sha256_init_midstate(sha256_ctx_t *ctx, const uint32_t midstate[8]) {
    memcpy(ctx->state, midstate, 32);
    ctx->count = 64;
}

static void compute_pk_seed_midstate(uint32_t midstate[8], const uint8_t pk_seed[16]) {
    uint8_t block[64];
    memcpy(block, pk_seed, 16);
    memset(block + 16, 0, 48);
    memcpy(midstate, SHA256_IV, 32);
    sha256_compress(midstate, block);
}

static void pack_adrs(
    uint8_t adrs[22],
    uint8_t height,
    uint64_t index,
    uint8_t addr_type,
    uint32_t word1,
    uint32_t word2,
    uint32_t word3
) {
    adrs[0] = height;
    store_be64(adrs + 1, index);
    adrs[9] = addr_type;
    store_be32(adrs + 10, word1);
    store_be32(adrs + 14, word2);
    store_be32(adrs + 18, word3);
}

/* F(pk_seed, adrs, M1[16]) -> out[16] */
static void tweak_F(const uint32_t midstate[8], const uint8_t adrs[22], const uint8_t m1[16], uint8_t out[16]) {
    uint8_t block[64];
    memcpy(block, adrs, 22);
    memcpy(block + 22, m1, 16);
    block[38] = 0x80u;
    memset(block + 39, 0, 17);
    store_be64(block + 56, (uint64_t)(64 + 38) * 8u);

    uint32_t st[8];
    memcpy(st, midstate, 32);
    sha256_compress(st, block);
    for (int i = 0; i < 4; ++i) store_be32(out + i * 4, st[i]);
}

/* H(pk_seed, adrs, left[16] || right[16]) -> out[16] */
static void tweak_H(
    const uint32_t midstate[8],
    const uint8_t adrs[22],
    const uint8_t left[16],
    const uint8_t right[16],
    uint8_t out[16]
) {
    uint8_t block[64];
    memcpy(block, adrs, 22);
    memcpy(block + 22, left, 16);
    memcpy(block + 38, right, 16);
    block[54] = 0x80u;
    block[55] = 0x00u;
    store_be64(block + 56, (uint64_t)(64 + 54) * 8u);

    uint32_t st[8];
    memcpy(st, midstate, 32);
    sha256_compress(st, block);
    for (int i = 0; i < 4; ++i) store_be32(out + i * 4, st[i]);
}

/* T(pk_seed, adrs, data[len]) -> out[16] */
static void tweak_T(
    const uint32_t midstate[8],
    const uint8_t adrs[22],
    const uint8_t *data,
    size_t len,
    uint8_t out[16]
) {
    sha256_ctx_t ctx;
    uint8_t digest[32];
    sha256_init_midstate(&ctx, midstate);
    sha256_update(&ctx, adrs, 22);
    sha256_update(&ctx, data, len);
    sha256_final(&ctx, digest);
    memcpy(out, digest, 16);
}

/* H_grind(pk_seed, WotsCGrind(h, idx), digest[32], counter) -> out[16] */
static void tweak_H_grind(
    const uint32_t midstate[8],
    uint8_t leaf_height,
    uint64_t leaf_index,
    const uint8_t digest[32],
    uint16_t counter,
    uint8_t out[16]
) {
    uint8_t block[64];
    block[0] = leaf_height;
    store_be64(block + 1, leaf_index);
    block[9] = ADRS_SF_WOTS_C_GRIND;
    memcpy(block + 10, digest, 32);
    memset(block + 42, 0, 8);
    block[50] = (uint8_t)(counter >> 8);
    block[51] = (uint8_t)(counter & 0xffu);
    block[52] = 0x80u;
    memset(block + 53, 0, 3);
    store_be64(block + 56, (uint64_t)(64 + 52) * 8u);

    uint32_t st[8];
    memcpy(st, midstate, 32);
    sha256_compress(st, block);
    for (int i = 0; i < 4; ++i) store_be32(out + i * 4, st[i]);
}

/* Advance all independent chains at a given step before reusing their
 * outputs. Chains that start at the final step need only the initial copy. */
static void wots_chains_finish(
    const uint32_t midstate[8], uint8_t height, uint64_t tree, uint8_t type, uint32_t leaf,
    const uint8_t *indexes, uint32_t count, const uint8_t *sig, uint8_t *pk
) {
    uint8_t adrs[22];
    _Static_assert(WOTS_C_CHAIN_LEN == WOTS_TW_CHAIN_LEN, "WOTS chain lengths must match");
    memcpy(pk, sig, count * 16u);
#ifdef SHRINCS_ARM_SHA256
    _Static_assert(WOTS_C_CHAIN_LEN == 16 && WOTS_TW_CHAIN_COUNT <= 256 &&
                   WOTS_C_CHAIN_COUNT <= 256, "Arm WOTS address encoding");
    pack_adrs(adrs, height, tree, type, leaf, 0, 0);
    shrincs_arm_wots(midstate, adrs, indexes, count, pk, SHA256_K);
#else
    for (uint32_t j = 0; j < WOTS_C_CHAIN_LEN - 1u; ++j) {
        for (uint32_t i = 0; i < count; ++i) {
            if (indexes[i] > j) continue;
            pack_adrs(adrs, height, tree, type, leaf, i, j);
            tweak_F(midstate, adrs, pk + i * 16u, pk + i * 16u);
        }
    }
#endif
}

static void fxmss_root(
    const uint32_t midstate[8], uint8_t node[16], const uint8_t *auth_path,
    uint32_t leaf_depth, uint8_t leaf_height, uint64_t leaf_index
) {
#ifdef SHRINCS_ARM_SHA256
    _Static_assert(ADRS_SF_FXMSS_TREE == 18, "Arm FXMSS address type");
    shrincs_arm_fxmss(midstate, node, auth_path, leaf_depth, leaf_height, leaf_index, SHA256_K);
#else
    uint8_t adrs[22];
    for (uint32_t level = 0; level < leaf_depth; ++level) {
        uint64_t ancestor_index = (level < 64u) ? (leaf_index >> level) : 0ULL;
        uint64_t parent_index = ancestor_index >> 1;
        pack_adrs(adrs, (uint8_t)(leaf_height + level + 1u), parent_index, ADRS_SF_FXMSS_TREE, 0, 0, 0);
        const uint8_t *sibling = auth_path + level * 16u;
        if ((ancestor_index & 1ULL) == 0ULL) {
            tweak_H(midstate, adrs, node, sibling, node);
        } else {
            tweak_H(midstate, adrs, sibling, node, node);
        }
    }
#endif
}

/* Stateful path verification */
static int verify_stateful(
    const uint8_t *message, size_t message_len,
    const uint8_t *signature, size_t signature_len,
    const uint8_t *ctx, size_t ctx_len,
    const uint8_t pk_seed[16],
    const uint8_t sl_root[16],
    const uint8_t sf_root[16]
) {
    uint8_t leaf_height = signature[0];
    uint32_t leaf_depth = FXMSS_HEIGHT - leaf_height;
    uint32_t idx_bits = (leaf_depth < FXMSS_INDEX_BITS) ? leaf_depth : FXMSS_INDEX_BITS;
    size_t leaf_index_size = (idx_bits + 7u) / 8u;

    size_t expected_len = 1u + 16u + leaf_index_size + 2u + WOTS_C_CHAINS_SIZE + (size_t)leaf_depth * 16u;
    if (signature_len != expected_len) {
        return 0;
    }

    const uint8_t *R = signature + 1;
    uint64_t leaf_index = 0;
    for (size_t i = 0; i < leaf_index_size; ++i) {
        leaf_index = (leaf_index << 8) | signature[17u + i];
    }
    if (leaf_depth < FXMSS_INDEX_BITS && leaf_index >= (1ULL << leaf_depth)) {
        return 0;
    }

    const uint8_t *fxmss_sig = signature + 17u + leaf_index_size;
    uint16_t counter = (uint16_t)(((uint16_t)fxmss_sig[0] << 8) | fxmss_sig[1]);
    const uint8_t *wots_chains = fxmss_sig + 2u;
    const uint8_t *auth_path = fxmss_sig + 2u + WOTS_C_CHAINS_SIZE;

    /* H_msg_sf:
     * leaf = leaf_height(1) || be64(leaf_index)
     * bound_message = 0x00 || len(ctx) || ctx || sl_root || message
     * inner = sha256(R || pk_seed || sf_root || leaf || bound_message)
     * digest = sha256(R || pk_seed || inner || leaf)
     */
    uint8_t leaf[9];
    leaf[0] = leaf_height;
    store_be64(leaf + 1, leaf_index);

    uint8_t ctx_hdr[2] = { 0u, (uint8_t)ctx_len };
    uint8_t inner[32], msg_digest[32];
    sha256_ctx_t hctx;

    sha256_init(&hctx);
    sha256_update(&hctx, R, 16);
    sha256_update(&hctx, pk_seed, 16);
    sha256_update(&hctx, sf_root, 16);
    sha256_update(&hctx, leaf, 9);
    sha256_update(&hctx, ctx_hdr, 2);
    if (ctx_len > 0) sha256_update(&hctx, ctx, ctx_len);
    sha256_update(&hctx, sl_root, 16);
    if (message_len > 0) sha256_update(&hctx, message, message_len);
    sha256_final(&hctx, inner);

    sha256_init(&hctx);
    sha256_update(&hctx, R, 16);
    sha256_update(&hctx, pk_seed, 16);
    sha256_update(&hctx, inner, 32);
    sha256_update(&hctx, leaf, 9);
    sha256_final(&hctx, msg_digest);

    /* pk_seed midstate */
    uint32_t midstate[8];
    compute_pk_seed_midstate(midstate, pk_seed);

    /* WOTS+C grind check */
    uint8_t hashed[16];
    tweak_H_grind(midstate, leaf_height, leaf_index, msg_digest, counter, hashed);

    uint8_t indexes[WOTS_C_CHAIN_COUNT];
    uint32_t sum = 0;
    for (uint32_t i = 0; i < 16; ++i) {
        uint8_t hi = hashed[i] >> 4;
        uint8_t lo = hashed[i] & 0x0fu;
        indexes[2 * i] = hi;
        indexes[2 * i + 1] = lo;
        sum += hi + lo;
    }
    if (sum != WOTS_C_CONSTANT_SUM) {
        return 0;
    }

    /* WOTS+C chains */
    uint8_t wots_pk[WOTS_C_CHAINS_SIZE];
    uint8_t adrs[22];
    wots_chains_finish(midstate, leaf_height, leaf_index, ADRS_SF_WOTS_C_HASH, 0,
                       indexes, WOTS_C_CHAIN_COUNT, wots_chains, wots_pk);

    /* T_sf */
    uint8_t node[16];
    pack_adrs(adrs, leaf_height, leaf_index, ADRS_SF_WOTS_C_PK, 0, 0, 0);
    tweak_T(midstate, adrs, wots_pk, WOTS_C_CHAINS_SIZE, node);

    fxmss_root(midstate, node, auth_path, leaf_depth, leaf_height, leaf_index);
    return memcmp(node, sf_root, 16) == 0;
}

/* Stateless SLH-DSA fallback verification */
static int verify_stateless(
    const uint8_t *message, size_t message_len,
    const uint8_t *signature, size_t signature_len,
    const uint8_t *ctx, size_t ctx_len,
    const uint8_t pk_seed[16],
    const uint8_t sl_root[16],
    const uint8_t sf_root[16]
) {
    if (signature_len != SHRINCS_SL_SIGNATURE_SIZE) {
        return 0;
    }

    const uint8_t *sl_sig = signature + 1;
    const uint8_t *R = sl_sig;
    const uint8_t *fors_sig = sl_sig + 16u;
    const uint8_t *ht_sig = sl_sig + 16u + SPHX_FORS_SIG_SIZE;

    /* H_msg_sl:
     * contextualized_msg = 0x00 || len(ctx) || ctx || sf_root || message
     * inner = sha256(R || pk_seed || sl_root || contextualized_msg)
     * digest = sha256(R || pk_seed || inner || 0x00000000)
     */
    uint8_t ctx_hdr[2] = { 0u, (uint8_t)ctx_len };
    uint8_t zeros4[4] = { 0, 0, 0, 0 };
    uint8_t inner[32], digest[32];
    sha256_ctx_t hctx;

    sha256_init(&hctx);
    sha256_update(&hctx, R, 16);
    sha256_update(&hctx, pk_seed, 16);
    sha256_update(&hctx, sl_root, 16);
    sha256_update(&hctx, ctx_hdr, 2);
    if (ctx_len > 0) sha256_update(&hctx, ctx, ctx_len);
    sha256_update(&hctx, sf_root, 16);
    if (message_len > 0) sha256_update(&hctx, message, message_len);
    sha256_final(&hctx, inner);

    sha256_init(&hctx);
    sha256_update(&hctx, R, 16);
    sha256_update(&hctx, pk_seed, 16);
    sha256_update(&hctx, inner, 32);
    sha256_update(&hctx, zeros4, 4);
    sha256_final(&hctx, digest);

    /* Parse fors_digest (17 B), tree_index (5 B -> mod 2^36), leaf_index (2 B -> mod 2^9) */
    uint64_t tree_index = 0;
    for (int i = 0; i < 5; ++i) {
        tree_index = (tree_index << 8) | digest[SPHX_FORS_DIGEST_SIZE + i];
    }
    tree_index &= (1ULL << SPHX_TREE_INDEX_BITS) - 1ULL;

    uint32_t leaf_index = ((uint32_t)digest[22] << 8) | (uint32_t)digest[23];
    leaf_index &= (1u << SPHX_XMSS_HEIGHT) - 1u;

    /* Parse 10 13-bit FORS indices from digest[0..16] */
    uint32_t fors_indices[SPHX_FORS_COUNT];
    {
        uint32_t acc = 0;
        int bits = 0;
        int j = 0;
        for (uint32_t i = 0; i < SPHX_FORS_COUNT; ++i) {
            while (bits < (int)SPHX_FORS_HEIGHT) {
                acc = (acc << 8) | digest[j++];
                bits += 8;
            }
            bits -= (int)SPHX_FORS_HEIGHT;
            fors_indices[i] = acc >> bits;
            acc &= (1u << bits) - 1u;
        }
    }

    uint32_t midstate[8];
    compute_pk_seed_midstate(midstate, pk_seed);

    /* Process FORS one level at a time to overlap independent tree hashes. */
    uint8_t fors_roots[SPHX_FORS_COUNT * 16u];
    uint8_t adrs[22];
    for (uint32_t i = 0; i < SPHX_FORS_COUNT; ++i) {
        const uint8_t *tree_sig = fors_sig + i * 16u * (SPHX_FORS_HEIGHT + 1u);
        fors_indices[i] += i << SPHX_FORS_HEIGHT; /* global leaf index */
        pack_adrs(adrs, 0, tree_index, ADRS_SL_FORS_TREE, leaf_index, 0, fors_indices[i]);
        tweak_F(midstate, adrs, tree_sig, fors_roots + i * 16u);
    }
    for (uint32_t h = 0; h < SPHX_FORS_HEIGHT; ++h) {
        for (uint32_t i = 0; i < SPHX_FORS_COUNT; ++i) {
            uint8_t *node = fors_roots + i * 16u;
            const uint8_t *tree_sig = fors_sig + i * 16u * (SPHX_FORS_HEIGHT + 1u);
            const uint8_t *sibling = tree_sig + (h + 1u) * 16u;
            uint32_t tidx = fors_indices[i] >> h;
            pack_adrs(adrs, 0, tree_index, ADRS_SL_FORS_TREE, leaf_index, h + 1u, tidx >> 1);
            if (tidx & 1u) {
                tweak_H(midstate, adrs, sibling, node, node);
            } else {
                tweak_H(midstate, adrs, node, sibling, node);
            }
        }
    }

    uint8_t cur_msg[16];
    pack_adrs(adrs, 0, tree_index, ADRS_SL_FORS_ROOTS, leaf_index, 0, 0);
    tweak_T(midstate, adrs, fors_roots, SPHX_FORS_COUNT * 16u, cur_msg);

    /* Hypertree verification (5 XMSS layers) */
    for (uint32_t layer = 0; layer < SPHX_LAYER_COUNT; ++layer) {
        const uint8_t *layer_sig = ht_sig + layer * SPHX_XMSS_SIG_SIZE;
        const uint8_t *wots_sig = layer_sig;
        const uint8_t *xmss_auth = layer_sig + WOTS_TW_CHAINS_SIZE;

        /* wots_tw_message_to_indexes */
        uint8_t indexes[WOTS_TW_CHAIN_COUNT];
        uint32_t sum = 0;
        for (uint32_t i = 0; i < 16; ++i) {
            uint8_t hi = cur_msg[i] >> 4;
            uint8_t lo = cur_msg[i] & 0x0fu;
            indexes[2 * i] = hi;
            indexes[2 * i + 1] = lo;
            sum += hi + lo;
        }
        uint32_t csum = WOTS_TW_CHECKSUM_MAX - sum;
        indexes[32] = (uint8_t)((csum >> 8) & 0x0fu);
        indexes[33] = (uint8_t)((csum >> 4) & 0x0fu);
        indexes[34] = (uint8_t)(csum & 0x0fu);

        /* 35 WOTS-TW chains */
        uint8_t wots_pk[WOTS_TW_CHAINS_SIZE];
        wots_chains_finish(midstate, (uint8_t)layer, tree_index, ADRS_SL_WOTS_TW_HASH, leaf_index,
                           indexes, WOTS_TW_CHAIN_COUNT, wots_sig, wots_pk);

        /* T_sl */
        uint8_t node[16];
        pack_adrs(adrs, (uint8_t)layer, tree_index, ADRS_SL_WOTS_TW_PK, leaf_index, 0, 0);
        tweak_T(midstate, adrs, wots_pk, WOTS_TW_CHAINS_SIZE, node);

        /* XMSS Merkle path (height 9) */
        for (uint32_t k = 0; k < SPHX_XMSS_HEIGHT; ++k) {
            const uint8_t *sibling = xmss_auth + k * 16u;
            pack_adrs(adrs, (uint8_t)layer, tree_index, ADRS_SL_XMSS_TREE, 0, k + 1u, leaf_index >> (k + 1u));
            if (((leaf_index >> k) & 1u) == 1u) {
                tweak_H(midstate, adrs, sibling, node, node);
            } else {
                tweak_H(midstate, adrs, node, sibling, node);
            }
        }

        memcpy(cur_msg, node, 16);
        leaf_index = (uint32_t)(tree_index & ((1u << SPHX_XMSS_HEIGHT) - 1u));
        tree_index >>= SPHX_XMSS_HEIGHT;
    }

    return memcmp(cur_msg, sl_root, 16) == 0;
}

int VERIFY_ENTRY(
    const uint8_t *message, size_t message_len,
    const uint8_t *signature, size_t signature_len,
    const uint8_t *ctx, size_t ctx_len,
    const uint8_t *pubkey, size_t pubkey_len
) {
    if (ctx_len > SHRINCS_MAX_CTX_SIZE) return 0;
    if (pubkey_len != SHRINCS_PUBKEY_SIZE) return 0;
    if (signature_len == 0 || signature == NULL || pubkey == NULL) return 0;
    if (message_len > 0 && message == NULL) return 0;
    if (ctx_len > 0 && ctx == NULL) return 0;

    const uint8_t *pk_seed = pubkey;
    const uint8_t *sl_root = pubkey + 16;
    const uint8_t *sf_root = pubkey + 32;

    if (signature[0] == FXMSS_HEIGHT) {
        return verify_stateless(message, message_len, signature, signature_len, ctx, ctx_len, pk_seed, sl_root, sf_root);
    } else {
        return verify_stateful(message, message_len, signature, signature_len, ctx, ctx_len, pk_seed, sl_root, sf_root);
    }
}
