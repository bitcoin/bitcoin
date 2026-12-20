#include "shrincs_verify.h"
#include "shrincs_internal.h"
#include <string.h>

typedef struct {
    uint32_t mid[8];
    uint32_t r4[8];
    uint32_t w0_3[4];
} avx2_r4_ctx_t;

extern void sha256_f_8x_r4_avx2(const avx2_r4_ctx_t *ctx, uint32_t lanes[6][8], uint32_t steps);
extern void sha256_h_8x_r4_avx2(
    const avx2_r4_ctx_t *ctx,
    const uint32_t w4[8],
    const uint32_t w5hi[8],
    const uint32_t left[4][8],
    const uint32_t right[4][8],
    uint32_t out[4][8]
);

static const uint32_t SHA256_K_AVX2[64] = {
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

static const uint32_t SHA256_IV_AVX2[8] = {
    0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
    0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
};

static inline uint32_t rotr32(uint32_t x, unsigned n) { return (x >> n) | (x << (32u - n)); }
static inline uint32_t load_be32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }
static inline void store_be32(uint8_t *p, uint32_t v) { uint32_t x = __builtin_bswap32(v); memcpy(p, &x, 4); }
static inline void store_be64(uint8_t *p, uint64_t v) { uint64_t x = __builtin_bswap64(v); memcpy(p, &x, 8); }

static void sha256_compress_1x(uint32_t state[8], const uint8_t block[64]) {
    uint32_t w[64];
    for (int i = 0; i < 16; ++i) w[i] = load_be32(block + i * 4);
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
        uint32_t t1 = h + S1 + ch + SHA256_K_AVX2[i] + w[i];
        uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + S0 + maj;
    }
    state[0] += a; state[1] += b; state[2] += c; state[3] += d;
    state[4] += e; state[5] += f; state[6] += g; state[7] += h;
}

typedef struct { uint32_t state[8]; uint64_t count; uint8_t buf[64]; } avx2_stream_t;

static void a2_init(avx2_stream_t *ctx) { memcpy(ctx->state, SHA256_IV_AVX2, 32); ctx->count = 0; }
static void a2_update(avx2_stream_t *ctx, const uint8_t *data, size_t len) {
    size_t idx = (size_t)(ctx->count & 63u);
    ctx->count += len;
    if (idx > 0) {
        size_t take = 64u - idx;
        if (len < take) { memcpy(ctx->buf + idx, data, len); return; }
        memcpy(ctx->buf + idx, data, take);
        sha256_compress_1x(ctx->state, ctx->buf);
        data += take; len -= take;
    }
    while (len >= 64u) { sha256_compress_1x(ctx->state, data); data += 64u; len -= 64u; }
    if (len > 0) memcpy(ctx->buf, data, len);
}
static void a2_final(avx2_stream_t *ctx, uint8_t out[32]) {
    size_t idx = (size_t)(ctx->count & 63u);
    uint64_t bits = ctx->count * 8u;
    ctx->buf[idx++] = 0x80u;
    if (idx > 56u) { memset(ctx->buf + idx, 0, 64u - idx); sha256_compress_1x(ctx->state, ctx->buf); idx = 0; }
    memset(ctx->buf + idx, 0, 56u - idx);
    store_be64(ctx->buf + 56u, bits);
    sha256_compress_1x(ctx->state, ctx->buf);
    for (int i = 0; i < 8; ++i) store_be32(out + i * 4, ctx->state[i]);
}

static void a2_precomp_r4(const uint32_t mid[8], const uint8_t adrs16[16], avx2_r4_ctx_t *ctx) {
    memcpy(ctx->mid, mid, 32);
    for (int i = 0; i < 4; ++i) ctx->w0_3[i] = load_be32(adrs16 + i * 4);
    uint32_t a = mid[0], b = mid[1], c = mid[2], d = mid[3];
    uint32_t e = mid[4], f = mid[5], g = mid[6], h = mid[7];
    for (int i = 0; i < 4; ++i) {
        uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = h + S1 + ch + SHA256_K_AVX2[i] + ctx->w0_3[i];
        uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + S0 + maj;
    }
    ctx->r4[0] = a; ctx->r4[1] = b; ctx->r4[2] = c; ctx->r4[3] = d;
    ctx->r4[4] = e; ctx->r4[5] = f; ctx->r4[6] = g; ctx->r4[7] = h;
}

static void a2_tweak_T(const uint32_t mid[8], const uint8_t adrs[22], const uint8_t *data, size_t len, uint8_t out[16]) {
    uint8_t buf[640];
    memcpy(buf, adrs, 22);
    memcpy(buf + 22, data, len);
    size_t total = 22u + len;
    buf[total] = 0x80u;
    size_t padded = (total + 1u + 8u + 63u) & ~(size_t)63u;
    memset(buf + total + 1u, 0, padded - (total + 1u) - 8u);
    store_be64(buf + padded - 8u, (uint64_t)(64u + total) * 8u);
    uint32_t st[8];
    memcpy(st, mid, 32);
    for (size_t off = 0; off < padded; off += 64u) sha256_compress_1x(st, buf + off);
    for (int i = 0; i < 4; ++i) store_be32(out + i * 4, st[i]);
}

static void a2_tweak_H(
    const uint32_t mid[8], uint8_t h, uint64_t idx, uint8_t ty,
    uint32_t w1, uint32_t w2, uint32_t w3,
    const uint8_t left[16], const uint8_t right[16], uint8_t out[16]
) {
    uint8_t blk[64];
    blk[0] = h; store_be64(blk + 1, idx); blk[9] = ty;
    store_be32(blk + 10, w1); store_be32(blk + 14, w2); store_be32(blk + 18, w3);
    memcpy(blk + 22, left, 16); memcpy(blk + 38, right, 16);
    blk[54] = 0x80u; blk[55] = 0;
    store_be64(blk + 56, (uint64_t)(64 + 54) * 8u);
    uint32_t st[8]; memcpy(st, mid, 32);
    sha256_compress_1x(st, blk);
    for (int i = 0; i < 4; ++i) store_be32(out + i * 4, st[i]);
}

static void avx2_run_wots_chains(
    const uint32_t midstate[8],
    const uint8_t adrs16[16],
    const uint8_t *sig_chains,
    const uint8_t *indexes,
    uint32_t chain_count,
    uint8_t *wots_pk
) {
    uint8_t bucket_cnt[16] = {0};
    uint8_t bucket_ids[16][36];
    for (uint32_t i = 0; i < chain_count; ++i) {
        uint8_t rem = (uint8_t)(15u - indexes[i]);
        if (rem == 0) memcpy(wots_pk + i * 16u, sig_chains + i * 16u, 16);
        else bucket_ids[rem][bucket_cnt[rem]++] = (uint8_t)i;
    }
    uint8_t q_id[36], q_rem[36];
    uint32_t q_len = 0;
    for (int r = 15; r >= 1; --r) {
        for (uint8_t k = 0; k < bucket_cnt[r]; ++k) {
            q_id[q_len] = bucket_ids[r][k];
            q_rem[q_len] = (uint8_t)r;
            q_len++;
        }
    }
    if (q_len == 0) return;

    avx2_r4_ctx_t ctx2;
    a2_precomp_r4(midstate, adrs16, &ctx2);

    uint32_t lanes[6][8] __attribute__((aligned(32)));
    uint8_t lane_id[8], lane_rem[8];
    uint32_t q_pos = 0, n_live = 0;

    for (uint32_t l = 0; l < 8u; ++l) {
        if (q_pos < q_len) {
            uint8_t cid = q_id[q_pos];
            uint8_t rem = q_rem[q_pos++];
            const uint8_t *p = sig_chains + (uint32_t)cid * 16u;
            lanes[0][l] = load_be32(p + 0); lanes[1][l] = load_be32(p + 4);
            lanes[2][l] = load_be32(p + 8); lanes[3][l] = load_be32(p + 12);
            lanes[4][l] = (uint32_t)cid << 16;
            lanes[5][l] = (uint32_t)indexes[cid] << 16;
            lane_id[l] = cid; lane_rem[l] = rem; n_live++;
        } else {
            lanes[0][l] = lanes[1][l] = lanes[2][l] = lanes[3][l] = lanes[4][l] = lanes[5][l] = 0;
            lane_id[l] = 0xffu; lane_rem[l] = 0;
        }
    }

    while (n_live > 0) {
        uint8_t min_rem = 255u;
        for (uint32_t l = 0; l < 8u; ++l) {
            if (lane_rem[l] > 0 && lane_rem[l] < min_rem) min_rem = lane_rem[l];
        }
        sha256_f_8x_r4_avx2(&ctx2, lanes, min_rem);
        for (uint32_t l = 0; l < 8u; ++l) {
            if (lane_rem[l] == 0) continue;
            lane_rem[l] -= min_rem;
            if (lane_rem[l] == 0) {
                uint8_t *dst = wots_pk + (uint32_t)lane_id[l] * 16u;
                store_be32(dst + 0, lanes[0][l]); store_be32(dst + 4, lanes[1][l]);
                store_be32(dst + 8, lanes[2][l]); store_be32(dst + 12, lanes[3][l]);
                if (q_pos < q_len) {
                    uint8_t cid = q_id[q_pos];
                    uint8_t rem = q_rem[q_pos++];
                    const uint8_t *p = sig_chains + (uint32_t)cid * 16u;
                    lanes[0][l] = load_be32(p + 0); lanes[1][l] = load_be32(p + 4);
                    lanes[2][l] = load_be32(p + 8); lanes[3][l] = load_be32(p + 12);
                    lanes[4][l] = (uint32_t)cid << 16;
                    lanes[5][l] = (uint32_t)indexes[cid] << 16;
                    lane_id[l] = cid; lane_rem[l] = rem;
                } else {
                    lane_id[l] = 0xffu; n_live--;
                }
            }
        }
    }
}

static int verify_stateful_avx2(
    const uint8_t *message, size_t message_len,
    const uint8_t *signature, size_t signature_len,
    const uint8_t *ctx, size_t ctx_len,
    const uint8_t pk_seed[16], const uint8_t sl_root[16], const uint8_t sf_root[16]
) {
    uint8_t leaf_height = signature[0];
    uint32_t leaf_depth = FXMSS_HEIGHT - leaf_height;
    uint32_t idx_bits = (leaf_depth < FXMSS_INDEX_BITS) ? leaf_depth : FXMSS_INDEX_BITS;
    size_t leaf_index_size = (idx_bits + 7u) / 8u;
    if (signature_len != 1u + 16u + leaf_index_size + 2u + WOTS_C_CHAINS_SIZE + (size_t)leaf_depth * 16u) return 0;

    const uint8_t *R = signature + 1;
    uint64_t leaf_index = 0;
    for (size_t i = 0; i < leaf_index_size; ++i) leaf_index = (leaf_index << 8) | signature[17u + i];
    if (leaf_depth < FXMSS_INDEX_BITS && leaf_index >= (1ULL << leaf_depth)) return 0;

    const uint8_t *fxmss_sig = signature + 17u + leaf_index_size;
    uint16_t counter = (uint16_t)(((uint16_t)fxmss_sig[0] << 8) | fxmss_sig[1]);
    const uint8_t *wots_chains = fxmss_sig + 2u;
    const uint8_t *auth_path = fxmss_sig + 2u + WOTS_C_CHAINS_SIZE;

    uint8_t leaf[9]; leaf[0] = leaf_height; store_be64(leaf + 1, leaf_index);
    uint8_t ctx_hdr[2] = { 0u, (uint8_t)ctx_len };
    uint8_t inner[32], msg_digest[32];
    avx2_stream_t hctx;
    a2_init(&hctx);
    a2_update(&hctx, R, 16); a2_update(&hctx, pk_seed, 16); a2_update(&hctx, sf_root, 16);
    a2_update(&hctx, leaf, 9); a2_update(&hctx, ctx_hdr, 2);
    if (ctx_len) a2_update(&hctx, ctx, ctx_len);
    a2_update(&hctx, sl_root, 16);
    if (message_len) a2_update(&hctx, message, message_len);
    a2_final(&hctx, inner);

    a2_init(&hctx);
    a2_update(&hctx, R, 16); a2_update(&hctx, pk_seed, 16);
    a2_update(&hctx, inner, 32); a2_update(&hctx, leaf, 9);
    a2_final(&hctx, msg_digest);

    uint8_t pblk[64]; memcpy(pblk, pk_seed, 16); memset(pblk + 16, 0, 48);
    uint32_t midstate[8]; memcpy(midstate, SHA256_IV_AVX2, 32);
    sha256_compress_1x(midstate, pblk);

    uint8_t gblk[64];
    gblk[0] = leaf_height; store_be64(gblk + 1, leaf_index); gblk[9] = ADRS_SF_WOTS_C_GRIND;
    memcpy(gblk + 10, msg_digest, 32); memset(gblk + 42, 0, 8);
    gblk[50] = (uint8_t)(counter >> 8); gblk[51] = (uint8_t)(counter & 0xffu);
    gblk[52] = 0x80u; gblk[53] = gblk[54] = gblk[55] = 0;
    store_be64(gblk + 56, (uint64_t)(64 + 52) * 8u);
    uint32_t gst[8]; memcpy(gst, midstate, 32); sha256_compress_1x(gst, gblk);
    uint8_t hashed[16]; for (int i = 0; i < 4; ++i) store_be32(hashed + i * 4, gst[i]);

    uint8_t indexes[WOTS_C_CHAIN_COUNT];
    uint32_t sum = 0;
    for (uint32_t i = 0; i < 16; ++i) {
        uint8_t hi = hashed[i] >> 4, lo = hashed[i] & 0x0fu;
        indexes[2 * i] = hi; indexes[2 * i + 1] = lo; sum += hi + lo;
    }
    if (sum != WOTS_C_CONSTANT_SUM) return 0;

    uint8_t adrs16[16]; adrs16[0] = leaf_height; store_be64(adrs16 + 1, leaf_index);
    adrs16[9] = ADRS_SF_WOTS_C_HASH; memset(adrs16 + 10, 0, 6);
    uint8_t wots_pk[WOTS_C_CHAINS_SIZE];
    avx2_run_wots_chains(midstate, adrs16, wots_chains, indexes, WOTS_C_CHAIN_COUNT, wots_pk);

    uint8_t adrs22[22]; adrs22[0] = leaf_height; store_be64(adrs22 + 1, leaf_index);
    adrs22[9] = ADRS_SF_WOTS_C_PK; memset(adrs22 + 10, 0, 12);
    uint8_t node[16];
    a2_tweak_T(midstate, adrs22, wots_pk, WOTS_C_CHAINS_SIZE, node);

    for (uint32_t level = 0; level < leaf_depth; ++level) {
        uint64_t anc = (level < 64u) ? (leaf_index >> level) : 0ULL;
        const uint8_t *sib = auth_path + level * 16u;
        if ((anc & 1ULL) == 0ULL) a2_tweak_H(midstate, (uint8_t)(leaf_height + level + 1u), anc >> 1, ADRS_SF_FXMSS_TREE, 0, 0, 0, node, sib, node);
        else a2_tweak_H(midstate, (uint8_t)(leaf_height + level + 1u), anc >> 1, ADRS_SF_FXMSS_TREE, 0, 0, 0, sib, node, node);
    }
    return memcmp(node, sf_root, 16) == 0;
}

static int verify_stateless_avx2(
    const uint8_t *message, size_t message_len,
    const uint8_t *signature, size_t signature_len,
    const uint8_t *ctx, size_t ctx_len,
    const uint8_t pk_seed[16], const uint8_t sl_root[16], const uint8_t sf_root[16]
) {
    if (signature_len != SHRINCS_SL_SIGNATURE_SIZE) return 0;
    const uint8_t *sl_sig = signature + 1;
    const uint8_t *R = sl_sig;
    const uint8_t *fors_sig = sl_sig + 16u;
    const uint8_t *ht_sig = sl_sig + 16u + SPHX_FORS_SIG_SIZE;

    uint8_t ctx_hdr[2] = { 0u, (uint8_t)ctx_len };
    uint8_t zeros4[4] = {0};
    uint8_t inner[32], digest[32];
    avx2_stream_t hctx;
    a2_init(&hctx);
    a2_update(&hctx, R, 16); a2_update(&hctx, pk_seed, 16); a2_update(&hctx, sl_root, 16);
    a2_update(&hctx, ctx_hdr, 2);
    if (ctx_len) a2_update(&hctx, ctx, ctx_len);
    a2_update(&hctx, sf_root, 16);
    if (message_len) a2_update(&hctx, message, message_len);
    a2_final(&hctx, inner);

    a2_init(&hctx);
    a2_update(&hctx, R, 16); a2_update(&hctx, pk_seed, 16);
    a2_update(&hctx, inner, 32); a2_update(&hctx, zeros4, 4);
    a2_final(&hctx, digest);

    uint64_t tree_index = 0;
    for (int i = 0; i < 5; ++i) tree_index = (tree_index << 8) | digest[SPHX_FORS_DIGEST_SIZE + i];
    tree_index &= (1ULL << SPHX_TREE_INDEX_BITS) - 1ULL;
    uint32_t leaf_index = (((uint32_t)digest[22] << 8) | (uint32_t)digest[23]) & ((1u << SPHX_XMSS_HEIGHT) - 1u);

    uint32_t fors_indices[SPHX_FORS_COUNT];
    {
        uint32_t acc = 0; int bits = 0, j = 0;
        for (uint32_t i = 0; i < SPHX_FORS_COUNT; ++i) {
            while (bits < (int)SPHX_FORS_HEIGHT) { acc = (acc << 8) | digest[j++]; bits += 8; }
            bits -= (int)SPHX_FORS_HEIGHT;
            fors_indices[i] = acc >> bits;
            acc &= (1u << bits) - 1u;
        }
    }

    uint8_t pblk[64]; memcpy(pblk, pk_seed, 16); memset(pblk + 16, 0, 48);
    uint32_t midstate[8]; memcpy(midstate, SHA256_IV_AVX2, 32);
    sha256_compress_1x(midstate, pblk);

    /* FORS: 8 trees in AVX2 batch 0 (0..7) + 2 trees in AVX2 batch 1 (8..9) */
    uint8_t adrs16[16]; adrs16[0] = 0; store_be64(adrs16 + 1, tree_index);
    adrs16[9] = ADRS_SL_FORS_TREE; store_be32(adrs16 + 10, leaf_index);
    adrs16[14] = 0; adrs16[15] = 0;
    avx2_r4_ctx_t ctx2; a2_precomp_r4(midstate, adrs16, &ctx2);

    uint8_t fors_roots[SPHX_FORS_COUNT * 16u];
    for (uint32_t base = 0; base < SPHX_FORS_COUNT; base += 8u) {
        uint32_t cnt = (SPHX_FORS_COUNT - base > 8u) ? 8u : (SPHX_FORS_COUNT - base);
        uint32_t flanes[6][8] __attribute__((aligned(32)));
        uint32_t left[4][8]   __attribute__((aligned(32)));
        uint32_t right[4][8]  __attribute__((aligned(32)));
        uint32_t w4[8]        __attribute__((aligned(32)));
        uint32_t w5hi[8]      __attribute__((aligned(32)));
        uint32_t tidx[8] = {0};
        memset(flanes, 0, sizeof(flanes));
        memset(left, 0, sizeof(left)); memset(right, 0, sizeof(right));
        memset(w4, 0, sizeof(w4)); memset(w5hi, 0, sizeof(w5hi));

        for (uint32_t i = 0; i < cnt; ++i) {
            uint32_t t = base + i;
            const uint8_t *p = fors_sig + t * 16u * (SPHX_FORS_HEIGHT + 1u);
            uint32_t ti = (t << SPHX_FORS_HEIGHT) + fors_indices[t];
            tidx[i] = ti;
            flanes[0][i] = load_be32(p + 0); flanes[1][i] = load_be32(p + 4);
            flanes[2][i] = load_be32(p + 8); flanes[3][i] = load_be32(p + 12);
            flanes[4][i] = ti >> 16; flanes[5][i] = ti << 16;
        }
        sha256_f_8x_r4_avx2(&ctx2, flanes, 1);

        for (uint32_t h = 0; h < SPHX_FORS_HEIGHT; ++h) {
            uint32_t h1 = h + 1u;
            for (uint32_t i = 0; i < cnt; ++i) {
                uint32_t t = base + i;
                const uint8_t *sib = fors_sig + t * 16u * (SPHX_FORS_HEIGHT + 1u) + h1 * 16u;
                uint32_t s0 = load_be32(sib + 0), s1 = load_be32(sib + 4), s2 = load_be32(sib + 8), s3 = load_be32(sib + 12);
                uint32_t parent = tidx[i] >> h1;
                w4[i] = (h1 << 16) | (parent >> 16); w5hi[i] = parent << 16;
                if (((tidx[i] >> h) & 1u) == 1u) {
                    left[0][i] = s0; right[0][i] = flanes[0][i];
                    left[1][i] = s1; right[1][i] = flanes[1][i];
                    left[2][i] = s2; right[2][i] = flanes[2][i];
                    left[3][i] = s3; right[3][i] = flanes[3][i];
                } else {
                    left[0][i] = flanes[0][i]; right[0][i] = s0;
                    left[1][i] = flanes[1][i]; right[1][i] = s1;
                    left[2][i] = flanes[2][i]; right[2][i] = s2;
                    left[3][i] = flanes[3][i]; right[3][i] = s3;
                }
            }
            sha256_h_8x_r4_avx2(&ctx2, w4, w5hi, left, right, flanes);
        }
        for (uint32_t i = 0; i < cnt; ++i) {
            uint8_t *dst = fors_roots + (base + i) * 16u;
            store_be32(dst + 0, flanes[0][i]); store_be32(dst + 4, flanes[1][i]);
            store_be32(dst + 8, flanes[2][i]); store_be32(dst + 12, flanes[3][i]);
        }
    }

    uint8_t cur_msg[16], adrs22[22];
    adrs22[0] = 0; store_be64(adrs22 + 1, tree_index); adrs22[9] = ADRS_SL_FORS_ROOTS;
    store_be32(adrs22 + 10, leaf_index); memset(adrs22 + 14, 0, 8);
    a2_tweak_T(midstate, adrs22, fors_roots, SPHX_FORS_COUNT * 16u, cur_msg);

    for (uint32_t layer = 0; layer < SPHX_LAYER_COUNT; ++layer) {
        const uint8_t *layer_sig = ht_sig + layer * SPHX_XMSS_SIG_SIZE;
        const uint8_t *wots_sig = layer_sig;
        const uint8_t *xmss_auth = layer_sig + WOTS_TW_CHAINS_SIZE;

        uint8_t indexes[WOTS_TW_CHAIN_COUNT];
        uint32_t sum = 0;
        for (uint32_t i = 0; i < 16; ++i) {
            uint8_t hi = cur_msg[i] >> 4, lo = cur_msg[i] & 0x0fu;
            indexes[2 * i] = hi; indexes[2 * i + 1] = lo; sum += hi + lo;
        }
        uint32_t csum = WOTS_TW_CHECKSUM_MAX - sum;
        indexes[32] = (uint8_t)((csum >> 8) & 0x0fu);
        indexes[33] = (uint8_t)((csum >> 4) & 0x0fu);
        indexes[34] = (uint8_t)(csum & 0x0fu);

        adrs16[0] = (uint8_t)layer; store_be64(adrs16 + 1, tree_index);
        adrs16[9] = ADRS_SL_WOTS_TW_HASH; store_be32(adrs16 + 10, leaf_index);
        adrs16[14] = 0; adrs16[15] = 0;

        uint8_t wots_pk[WOTS_TW_CHAINS_SIZE];
        avx2_run_wots_chains(midstate, adrs16, wots_sig, indexes, WOTS_TW_CHAIN_COUNT, wots_pk);

        adrs22[0] = (uint8_t)layer; store_be64(adrs22 + 1, tree_index);
        adrs22[9] = ADRS_SL_WOTS_TW_PK; store_be32(adrs22 + 10, leaf_index);
        memset(adrs22 + 14, 0, 8);
        uint8_t node[16];
        a2_tweak_T(midstate, adrs22, wots_pk, WOTS_TW_CHAINS_SIZE, node);

        for (uint32_t k = 0; k < SPHX_XMSS_HEIGHT; ++k) {
            const uint8_t *sib = xmss_auth + k * 16u;
            if (((leaf_index >> k) & 1u) == 1u) a2_tweak_H(midstate, (uint8_t)layer, tree_index, ADRS_SL_XMSS_TREE, 0, k + 1u, leaf_index >> (k + 1u), sib, node, node);
            else a2_tweak_H(midstate, (uint8_t)layer, tree_index, ADRS_SL_XMSS_TREE, 0, k + 1u, leaf_index >> (k + 1u), node, sib, node);
        }
        memcpy(cur_msg, node, 16);
        leaf_index = (uint32_t)(tree_index & ((1u << SPHX_XMSS_HEIGHT) - 1u));
        tree_index >>= SPHX_XMSS_HEIGHT;
    }
    return memcmp(cur_msg, sl_root, 16) == 0;
}

int shrincs_verify_avx2(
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
        return verify_stateless_avx2(message, message_len, signature, signature_len, ctx, ctx_len, pk_seed, sl_root, sf_root);
    } else {
        return verify_stateful_avx2(message, message_len, signature, signature_len, ctx, ctx_len, pk_seed, sl_root, sf_root);
    }
}
