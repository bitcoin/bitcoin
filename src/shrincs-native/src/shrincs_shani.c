#include "shrincs_verify.h"
#include "shrincs_internal.h"
#include <string.h>

/* Assembly kernels in src/asm/sha256_shani.S */
extern void sha256_compress_shani(uint32_t state[8], const uint8_t *blocks, size_t nblocks);
extern void sha256_precomp_r4_shani(const uint32_t midstate[8], const uint8_t adrs16[16], uint32_t out_ctx[20]);
extern void sha256_precomp_r4_mid_shani(const uint32_t mid_shani[8], const uint8_t adrs16[16], uint32_t out_ctx[20]);
extern void sha256_wots_chain1_shani(
    const uint32_t r4_ctx[20],
    uint32_t chain_idx,
    uint32_t start_step,
    uint32_t steps,
    uint8_t node[16]
);
extern void sha256_wots_chain2_shani(
    const uint32_t r4_ctx[20],
    uint32_t chain_idx_a, uint32_t start_a,
    uint32_t chain_idx_b, uint32_t start_b,
    uint32_t steps,
    uint8_t node_a[16], uint8_t node_b[16]
);
extern void sha256_1blk_16_shani(const uint32_t midstate[8], const uint8_t block64[64], uint8_t out[16]);
extern void sha256_1blk_16_2x_r4_shani(
    const uint32_t r4_ctx[20],
    const uint8_t blk_a[64],
    const uint8_t blk_b[64],
    uint8_t out_a[16],
    uint8_t out_b[16]
);
extern void sha256_tweak_T_and_fxmss_mid_shani(
    const uint32_t mid_shani[8],
    const uint8_t *t_blocks_9,
    uint32_t height_and_depth,
    uint64_t leaf_index,
    const uint8_t *auth_path,
    uint8_t out_root[16]
);
extern void sha256_tweak_T_and_xmss_mid_shani(
    const uint32_t mid_shani[8],
    const uint8_t *tsl_blocks_10,
    uint32_t leaf_index,
    const uint8_t *xmss_auth,
    uint8_t out_root[16]
);
extern void sha256_2x_iv_1blk_shani(
    const uint8_t blk_a[64],
    const uint8_t blk_b[64],
    uint32_t out_a[8],
    uint32_t out_b[8]
);
extern void sha256_tweak_T_mid_shani(
    const uint32_t mid_shani[8],
    const uint8_t *blocks,
    size_t nblocks,
    uint8_t out16[16]
);
extern void sha256_sf_prologue_shani(
    const uint8_t pk_seed[16],
    const uint8_t *inbuf,
    size_t in_nblocks,
    uint64_t leaf_index,
    uint32_t height_and_cnt,
    uint32_t out_mid[16],
    uint8_t out_hashed[16]
);
extern void sha256_sl_prologue_shani(
    const uint8_t pk_seed[16],
    const uint8_t *inbuf,
    size_t in_nblocks,
    uint32_t out_mid[16],
    uint8_t out_digest[32]
);

static const uint32_t SHA256_IV_SHANI[8] = {
    0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
    0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
};

static inline void store_be32(uint8_t *p, uint32_t v) {
    uint32_t x = __builtin_bswap32(v);
    memcpy(p, &x, 4);
}

static inline void store_be64(uint8_t *p, uint64_t v) {
    uint64_t x = __builtin_bswap64(v);
    memcpy(p, &x, 8);
}

typedef struct {
    uint32_t state[8];
    uint64_t count;
    uint8_t buf[64];
} sha256_shani_ctx_t;

static void shani_update(sha256_shani_ctx_t *ctx, const uint8_t *data, size_t len) {
    size_t idx = (size_t)(ctx->count & 63u);
    ctx->count += len;
    if (idx > 0) {
        size_t take = 64u - idx;
        if (len < take) {
            memcpy(ctx->buf + idx, data, len);
            return;
        }
        memcpy(ctx->buf + idx, data, take);
        sha256_compress_shani(ctx->state, ctx->buf, 1);
        data += take;
        len -= take;
    }
    size_t nblocks = len >> 6;
    if (nblocks > 0) {
        sha256_compress_shani(ctx->state, data, nblocks);
        data += nblocks << 6;
        len &= 63u;
    }
    if (len > 0) memcpy(ctx->buf, data, len);
}

static void shani_final(sha256_shani_ctx_t *ctx, uint8_t out[32]) {
    size_t idx = (size_t)(ctx->count & 63u);
    uint64_t bit_len = ctx->count * 8u;
    ctx->buf[idx++] = 0x80u;
    if (idx > 56u) {
        memset(ctx->buf + idx, 0, 64u - idx);
        sha256_compress_shani(ctx->state, ctx->buf, 1);
        idx = 0;
    }
    memset(ctx->buf + idx, 0, 56u - idx);
    store_be64(ctx->buf + 56u, bit_len);
    sha256_compress_shani(ctx->state, ctx->buf, 1);
    for (int i = 0; i < 8; ++i) store_be32(out + i * 4, ctx->state[i]);
}

static inline void convert_mid_shani(const uint32_t mid[8], uint32_t mid_shani[8]) {
    uint8_t z[16] = {0};
    uint32_t tmp[20];
    sha256_precomp_r4_shani(mid, z, tmp);
    memcpy(mid_shani, tmp, 32);
}

static inline void shani_tweak_T_inplace(
    const uint32_t mid_shani[8],
    uint8_t *t_buf,
    size_t payload_len,
    uint8_t out[16]
) {
    size_t total = 22u + payload_len;
    t_buf[total] = 0x80u;
    size_t padded = (total + 1u + 8u + 63u) & ~(size_t)63u;
    memset(t_buf + total + 1u, 0, padded - (total + 1u) - 8u);
    store_be64(t_buf + padded - 8u, (uint64_t)(64u + total) * 8u);
    sha256_tweak_T_mid_shani(mid_shani, t_buf, padded >> 6, out);
}

static void shani_run_wots_chains(
    const uint32_t r4_ctx[20],
    const uint8_t *sig_chains,
    const uint8_t *indexes,
    uint32_t chain_count,
    uint8_t *wots_pk
) {
    uint8_t active_idx[36];
    uint8_t active_step[36];
    uint8_t active_rem[36];
    uint32_t n_active = 0;

    for (uint32_t i = 0; i < chain_count; ++i) {
        memcpy(wots_pk + i * 16u, sig_chains + i * 16u, 16);
        uint8_t rem = (uint8_t)(15u - indexes[i]);
        if (rem > 0) {
            active_idx[n_active]  = (uint8_t)i;
            active_step[n_active] = indexes[i];
            active_rem[n_active]  = rem;
            n_active++;
        }
    }

    if (n_active == 0) return;
    if (n_active == 1) {
        uint32_t c0 = active_idx[0];
        sha256_wots_chain1_shani(r4_ctx, c0, active_step[0], active_rem[0], wots_pk + c0 * 16u);
        return;
    }

    uint32_t next = 2;
    uint32_t ca = active_idx[0], sa = active_step[0], ra = active_rem[0];
    uint32_t cb = active_idx[1], sb = active_step[1], rb = active_rem[1];

    for (;;) {
        uint32_t steps = (ra < rb) ? ra : rb;
        sha256_wots_chain2_shani(
            r4_ctx, ca, sa, cb, sb, steps,
            wots_pk + ca * 16u, wots_pk + cb * 16u
        );
        sa += steps; ra -= steps;
        sb += steps; rb -= steps;

        if (ra == 0 && next < n_active) {
            ca = active_idx[next]; sa = active_step[next]; ra = active_rem[next];
            next++;
        }
        if (rb == 0 && next < n_active) {
            cb = active_idx[next]; sb = active_step[next]; rb = active_rem[next];
            next++;
        }
        if (ra == 0 || rb == 0) {
            if (ra > 0) sha256_wots_chain1_shani(r4_ctx, ca, sa, ra, wots_pk + ca * 16u);
            else if (rb > 0) sha256_wots_chain1_shani(r4_ctx, cb, sb, rb, wots_pk + cb * 16u);
            break;
        }
    }
}

static int verify_stateful_shani(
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
    if (signature_len != expected_len) return 0;

    const uint8_t *R = signature + 1;
    uint64_t leaf_index = 0;
    for (size_t i = 0; i < leaf_index_size; ++i) {
        leaf_index = (leaf_index << 8) | signature[17u + i];
    }
    if (leaf_depth < FXMSS_INDEX_BITS && leaf_index >= (1ULL << leaf_depth)) return 0;

    const uint8_t *fxmss_sig = signature + 17u + leaf_index_size;
    uint16_t counter = (uint16_t)(((uint16_t)fxmss_sig[0] << 8) | fxmss_sig[1]);
    const uint8_t *wots_chains = fxmss_sig + 2u;
    const uint8_t *auth_path = fxmss_sig + 2u + WOTS_C_CHAINS_SIZE;

    uint32_t mid_pair[16] __attribute__((aligned(16)));
    uint8_t hashed[16] __attribute__((aligned(16)));

    if (__builtin_expect(ctx_len + message_len <= 512u, 1)) {
        uint8_t inbuf[640] __attribute__((aligned(64)));
        memcpy(inbuf, R, 16);
        memcpy(inbuf + 16, pk_seed, 16);
        memcpy(inbuf + 32, sf_root, 16);
        inbuf[48] = leaf_height;
        store_be64(inbuf + 49, leaf_index);
        inbuf[57] = 0u;
        inbuf[58] = (uint8_t)ctx_len;
        size_t pos = 59u;
        if (ctx_len > 0) { memcpy(inbuf + pos, ctx, ctx_len); pos += ctx_len; }
        memcpy(inbuf + pos, sl_root, 16); pos += 16u;
        if (message_len > 0) { memcpy(inbuf + pos, message, message_len); pos += message_len; }

        size_t msg_total = pos;
        inbuf[pos++] = 0x80u;
        size_t padded = (pos + 8u + 63u) & ~(size_t)63u;
        memset(inbuf + pos, 0, padded - pos - 8u);
        store_be64(inbuf + padded - 8u, (uint64_t)msg_total * 8u);

        uint32_t h_and_c = (uint32_t)leaf_height | ((uint32_t)counter << 16);
        sha256_sf_prologue_shani(pk_seed, inbuf, padded >> 6, leaf_index, h_and_c, mid_pair, hashed);
    } else {
        uint8_t leaf[9];
        leaf[0] = leaf_height;
        store_be64(leaf + 1, leaf_index);

        uint8_t pk_blk[64] __attribute__((aligned(64)));
        memcpy(pk_blk, pk_seed, 16);
        memset(pk_blk + 16, 0, 48);

        uint8_t hdr[64];
        memcpy(hdr, R, 16);
        memcpy(hdr + 16, pk_seed, 16);
        memcpy(hdr + 32, sf_root, 16);
        memcpy(hdr + 48, leaf, 9);
        hdr[57] = 0u;
        hdr[58] = (uint8_t)ctx_len;

        sha256_shani_ctx_t hctx;
        size_t hdr_fill = 5u;
        if (ctx_len >= hdr_fill) {
            memcpy(hdr + 59, ctx, hdr_fill);
            sha256_2x_iv_1blk_shani(pk_blk, hdr, mid_pair, hctx.state);
            hctx.count = 64u;
            if (ctx_len > hdr_fill) shani_update(&hctx, ctx + hdr_fill, ctx_len - hdr_fill);
            shani_update(&hctx, sl_root, 16);
        } else {
            if (ctx_len > 0) memcpy(hdr + 59, ctx, ctx_len);
            size_t sl_take = hdr_fill - ctx_len;
            memcpy(hdr + 59 + ctx_len, sl_root, sl_take);
            sha256_2x_iv_1blk_shani(pk_blk, hdr, mid_pair, hctx.state);
            hctx.count = 64u;
            shani_update(&hctx, sl_root + sl_take, 16u - sl_take);
        }
        if (message_len > 0) shani_update(&hctx, message, message_len);
        uint8_t inner[32];
        shani_final(&hctx, inner);

        uint8_t outer_blks[128] __attribute__((aligned(64)));
        memcpy(outer_blks, R, 16);
        memcpy(outer_blks + 16, pk_seed, 16);
        memcpy(outer_blks + 32, inner, 32);
        memcpy(outer_blks + 64, leaf, 9);
        outer_blks[73] = 0x80u;
        memset(outer_blks + 74, 0, 46);
        store_be64(outer_blks + 120, 73ULL * 8ULL);
        uint32_t ost[8];
        memcpy(ost, SHA256_IV_SHANI, 32);
        sha256_compress_shani(ost, outer_blks, 2);

        uint8_t gblk[64] __attribute__((aligned(64)));
        gblk[0] = leaf_height;
        store_be64(gblk + 1, leaf_index);
        gblk[9] = ADRS_SF_WOTS_C_GRIND;
        for (int i = 0; i < 8; ++i) store_be32(gblk + 10 + i * 4, ost[i]);
        memset(gblk + 42, 0, 8);
        gblk[50] = (uint8_t)(counter >> 8);
        gblk[51] = (uint8_t)(counter & 0xffu);
        gblk[52] = 0x80u;
        gblk[53] = 0; gblk[54] = 0; gblk[55] = 0;
        store_be64(gblk + 56, (uint64_t)(64 + 52) * 8u);
        sha256_1blk_16_shani(mid_pair, gblk, hashed);
        convert_mid_shani(mid_pair, mid_pair + 8);
    }

    uint8_t indexes[WOTS_C_CHAIN_COUNT];
    uint32_t sum = 0;
    for (uint32_t i = 0; i < 16; ++i) {
        uint8_t hi = hashed[i] >> 4;
        uint8_t lo = hashed[i] & 0x0fu;
        indexes[2 * i] = hi;
        indexes[2 * i + 1] = lo;
        sum += hi + lo;
    }
    if (sum != WOTS_C_CONSTANT_SUM) return 0;

    uint8_t adrs16[16];
    adrs16[0] = leaf_height;
    store_be64(adrs16 + 1, leaf_index);
    adrs16[9] = ADRS_SF_WOTS_C_HASH;
    memset(adrs16 + 10, 0, 6);

    uint32_t r4_ctx[20];
    sha256_precomp_r4_mid_shani(mid_pair + 8, adrs16, r4_ctx);

    uint8_t t_buf[576] __attribute__((aligned(64)));
    t_buf[0] = leaf_height;
    store_be64(t_buf + 1, leaf_index);
    t_buf[9] = ADRS_SF_WOTS_C_PK;
    memset(t_buf + 10, 0, 12);

    shani_run_wots_chains(r4_ctx, wots_chains, indexes, WOTS_C_CHAIN_COUNT, t_buf + 22);

    t_buf[534] = 0x80u;
    memset(t_buf + 535, 0, 33);
    store_be64(t_buf + 568, (uint64_t)(64u + 534u) * 8u);

    uint8_t node[16];
    uint32_t h_and_d = (uint32_t)leaf_height | (leaf_depth << 8);
    sha256_tweak_T_and_fxmss_mid_shani(mid_pair + 8, t_buf, h_and_d, leaf_index, auth_path, node);

    return memcmp(node, sf_root, 16) == 0;
}

static int verify_stateless_shani(
    const uint8_t *message, size_t message_len,
    const uint8_t *signature, size_t signature_len,
    const uint8_t *ctx, size_t ctx_len,
    const uint8_t pk_seed[16],
    const uint8_t sl_root[16],
    const uint8_t sf_root[16]
) {
    if (signature_len != SHRINCS_SL_SIGNATURE_SIZE) return 0;

    const uint8_t *sl_sig = signature + 1;
    const uint8_t *R = sl_sig;
    const uint8_t *fors_sig = sl_sig + 16u;
    const uint8_t *ht_sig = sl_sig + 16u + SPHX_FORS_SIG_SIZE;

    uint32_t mid_pair[16] __attribute__((aligned(16)));
    uint8_t digest[32] __attribute__((aligned(16)));

    if (__builtin_expect(ctx_len + message_len <= 512u, 1)) {
        uint8_t inbuf[640] __attribute__((aligned(64)));
        memcpy(inbuf, R, 16);
        memcpy(inbuf + 16, pk_seed, 16);
        memcpy(inbuf + 32, sl_root, 16);
        inbuf[48] = 0u;
        inbuf[49] = (uint8_t)ctx_len;
        size_t pos = 50u;
        if (ctx_len > 0) { memcpy(inbuf + pos, ctx, ctx_len); pos += ctx_len; }
        memcpy(inbuf + pos, sf_root, 16); pos += 16u;
        if (message_len > 0) { memcpy(inbuf + pos, message, message_len); pos += message_len; }

        size_t msg_total = pos;
        inbuf[pos++] = 0x80u;
        size_t padded = (pos + 8u + 63u) & ~(size_t)63u;
        memset(inbuf + pos, 0, padded - pos - 8u);
        store_be64(inbuf + padded - 8u, (uint64_t)msg_total * 8u);

        sha256_sl_prologue_shani(pk_seed, inbuf, padded >> 6, mid_pair, digest);
    } else {
        uint8_t pk_blk[64] __attribute__((aligned(64)));
        memcpy(pk_blk, pk_seed, 16);
        memset(pk_blk + 16, 0, 48);

        uint8_t hdr[64];
        memcpy(hdr, R, 16);
        memcpy(hdr + 16, pk_seed, 16);
        memcpy(hdr + 32, sl_root, 16);
        hdr[48] = 0u;
        hdr[49] = (uint8_t)ctx_len;

        sha256_shani_ctx_t hctx;
        size_t hdr_fill = 14u;
        if (ctx_len >= hdr_fill) {
            memcpy(hdr + 50, ctx, hdr_fill);
            sha256_2x_iv_1blk_shani(pk_blk, hdr, mid_pair, hctx.state);
            hctx.count = 64u;
            if (ctx_len > hdr_fill) shani_update(&hctx, ctx + hdr_fill, ctx_len - hdr_fill);
            shani_update(&hctx, sf_root, 16);
        } else {
            if (ctx_len > 0) memcpy(hdr + 50, ctx, ctx_len);
            size_t sf_take = hdr_fill - ctx_len;
            memcpy(hdr + 50 + ctx_len, sf_root, sf_take);
            sha256_2x_iv_1blk_shani(pk_blk, hdr, mid_pair, hctx.state);
            hctx.count = 64u;
            shani_update(&hctx, sf_root + sf_take, 16u - sf_take);
        }
        if (message_len > 0) shani_update(&hctx, message, message_len);
        uint8_t inner[32];
        shani_final(&hctx, inner);

        uint8_t outer_blks[128] __attribute__((aligned(64)));
        memcpy(outer_blks, R, 16);
        memcpy(outer_blks + 16, pk_seed, 16);
        memcpy(outer_blks + 32, inner, 32);
        memset(outer_blks + 64, 0, 56);
        outer_blks[68] = 0x80u;
        store_be64(outer_blks + 120, 68ULL * 8ULL);
        uint32_t ost[8];
        memcpy(ost, SHA256_IV_SHANI, 32);
        sha256_compress_shani(ost, outer_blks, 2);
        for (int i = 0; i < 8; ++i) store_be32(digest + i * 4, ost[i]);
        convert_mid_shani(mid_pair, mid_pair + 8);
    }

    uint64_t tree_index = 0;
    for (int i = 0; i < 5; ++i) {
        tree_index = (tree_index << 8) | digest[SPHX_FORS_DIGEST_SIZE + i];
    }
    tree_index &= (1ULL << SPHX_TREE_INDEX_BITS) - 1ULL;
    uint32_t leaf_index = (((uint32_t)digest[22] << 8) | (uint32_t)digest[23]) & ((1u << SPHX_XMSS_HEIGHT) - 1u);

    uint32_t fors_indices[SPHX_FORS_COUNT];
    {
        uint32_t acc = 0;
        int bits = 0, j = 0;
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

    uint8_t adrs16[16];
    adrs16[0] = 0;
    store_be64(adrs16 + 1, tree_index);
    adrs16[9] = ADRS_SL_FORS_TREE;
    store_be32(adrs16 + 10, leaf_index);
    adrs16[14] = 0; adrs16[15] = 0;

    uint32_t r4_ctx[20];
    sha256_precomp_r4_mid_shani(mid_pair + 8, adrs16, r4_ctx);

    uint8_t tk_buf[192] __attribute__((aligned(64)));
    tk_buf[0] = 0;
    store_be64(tk_buf + 1, tree_index);
    tk_buf[9] = ADRS_SL_FORS_ROOTS;
    store_be32(tk_buf + 10, leaf_index);
    memset(tk_buf + 14, 0, 8);

    uint8_t blk_a[64], blk_b[64];
    for (uint32_t p = 0; p < SPHX_FORS_COUNT; p += 2) {
        const uint8_t *sig_a = fors_sig + p * 16u * (SPHX_FORS_HEIGHT + 1u);
        const uint8_t *sig_b = fors_sig + (p + 1u) * 16u * (SPHX_FORS_HEIGHT + 1u);
        uint32_t tidx_a = (p << SPHX_FORS_HEIGHT) + fors_indices[p];
        uint32_t tidx_b = ((p + 1u) << SPHX_FORS_HEIGHT) + fors_indices[p + 1u];

        memset(blk_a + 16, 0, 48);
        memset(blk_b + 16, 0, 48);
        store_be32(blk_a + 18, tidx_a);
        memcpy(blk_a + 22, sig_a, 16);
        blk_a[38] = 0x80u;
        store_be64(blk_a + 56, (uint64_t)(64 + 38) * 8u);

        store_be32(blk_b + 18, tidx_b);
        memcpy(blk_b + 22, sig_b, 16);
        blk_b[38] = 0x80u;
        store_be64(blk_b + 56, (uint64_t)(64 + 38) * 8u);

        uint8_t node_a[16], node_b[16];
        sha256_1blk_16_2x_r4_shani(r4_ctx, blk_a, blk_b, node_a, node_b);

        blk_a[54] = 0x80u; blk_a[55] = 0;
        store_be64(blk_a + 56, (uint64_t)(64 + 54) * 8u);
        blk_b[54] = 0x80u; blk_b[55] = 0;
        store_be64(blk_b + 56, (uint64_t)(64 + 54) * 8u);

        for (uint32_t h = 0; h < SPHX_FORS_HEIGHT; ++h) {
            uint32_t parent_a = tidx_a >> (h + 1u);
            uint32_t parent_b = tidx_b >> (h + 1u);
            blk_a[16] = 0; blk_a[17] = (uint8_t)(h + 1u);
            store_be32(blk_a + 18, parent_a);
            const uint8_t *sib_a = sig_a + (h + 1u) * 16u;
            if (((tidx_a >> h) & 1u) == 1u) { memcpy(blk_a + 22, sib_a, 16); memcpy(blk_a + 38, node_a, 16); }
            else { memcpy(blk_a + 22, node_a, 16); memcpy(blk_a + 38, sib_a, 16); }

            blk_b[16] = 0; blk_b[17] = (uint8_t)(h + 1u);
            store_be32(blk_b + 18, parent_b);
            const uint8_t *sib_b = sig_b + (h + 1u) * 16u;
            if (((tidx_b >> h) & 1u) == 1u) { memcpy(blk_b + 22, sib_b, 16); memcpy(blk_b + 38, node_b, 16); }
            else { memcpy(blk_b + 22, node_b, 16); memcpy(blk_b + 38, sib_b, 16); }

            sha256_1blk_16_2x_r4_shani(r4_ctx, blk_a, blk_b, node_a, node_b);
        }
        memcpy(tk_buf + 22 + p * 16u, node_a, 16);
        memcpy(tk_buf + 22 + (p + 1u) * 16u, node_b, 16);
    }

    uint8_t cur_msg[16];
    shani_tweak_T_inplace(mid_pair + 8, tk_buf, SPHX_FORS_COUNT * 16u, cur_msg);

    uint8_t tsl_buf[640] __attribute__((aligned(64)));
    tsl_buf[582] = 0x80u;
    memset(tsl_buf + 583, 0, 49);
    store_be64(tsl_buf + 632, (uint64_t)(64u + 582u) * 8u);
    memset(tsl_buf + 14, 0, 8);

    for (uint32_t layer = 0; layer < SPHX_LAYER_COUNT; ++layer) {
        const uint8_t *layer_sig = ht_sig + layer * SPHX_XMSS_SIG_SIZE;
        const uint8_t *wots_sig = layer_sig;
        const uint8_t *xmss_auth = layer_sig + WOTS_TW_CHAINS_SIZE;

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

        adrs16[0] = (uint8_t)layer;
        store_be64(adrs16 + 1, tree_index);
        adrs16[9] = ADRS_SL_WOTS_TW_HASH;
        store_be32(adrs16 + 10, leaf_index);
        adrs16[14] = 0; adrs16[15] = 0;
        sha256_precomp_r4_mid_shani(mid_pair + 8, adrs16, r4_ctx);

        tsl_buf[0] = (uint8_t)layer;
        store_be64(tsl_buf + 1, tree_index);
        tsl_buf[9] = ADRS_SL_WOTS_TW_PK;
        store_be32(tsl_buf + 10, leaf_index);

        shani_run_wots_chains(r4_ctx, wots_sig, indexes, WOTS_TW_CHAIN_COUNT, tsl_buf + 22);

        sha256_tweak_T_and_xmss_mid_shani(mid_pair + 8, tsl_buf, leaf_index, xmss_auth, cur_msg);

        leaf_index = (uint32_t)(tree_index & ((1u << SPHX_XMSS_HEIGHT) - 1u));
        tree_index >>= SPHX_XMSS_HEIGHT;
    }

    return memcmp(cur_msg, sl_root, 16) == 0;
}

int shrincs_verify_shani(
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
        return verify_stateless_shani(message, message_len, signature, signature_len, ctx, ctx_len, pk_seed, sl_root, sf_root);
    } else {
        return verify_stateful_shani(message, message_len, signature, signature_len, ctx, ctx_len, pk_seed, sl_root, sf_root);
    }
}
