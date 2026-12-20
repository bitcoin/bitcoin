#include "shrincs_verify.h"
#include "shrincs_internal.h"
#include <immintrin.h>
#include <string.h>

/* SHA-NI assembly kernels (src/asm/sha256_shani.S) */
extern void sha256_compress_shani(uint32_t state[8], const uint8_t *blocks, size_t nblocks);
extern void sha256_precomp_r4_both_shani(
    const uint32_t mid_pair[16],
    uint64_t w01,
    uint64_t w23,
    void *ctx512,
    uint32_t *r4_shani_or_null
);
extern void sha256_tail_T_and_fxmss_shani(
    const uint32_t r4_shani[20],
    uint8_t *t_buf,
    uint8_t *tail_sorted,
    uint32_t h_d_ntail,
    uint64_t leaf_index,
    const uint8_t *auth_path,
    uint8_t out_root[16]
);
extern void sha256_tail_T_and_xmss_shani(
    const uint32_t r4_shani[20],
    uint8_t *tsl_buf,
    uint8_t *tail_sorted,
    uint32_t li_and_ntail,
    const uint8_t *xmss_auth,
    uint8_t out_root[16]
);
extern void sha256_precomp_r4_shani(const uint32_t midstate[8], const uint8_t adrs16[16], uint32_t out_ctx[20]);
extern void sha256_1blk_16_shani(const uint32_t midstate[8], const uint8_t block64[64], uint8_t out[16]);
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

/* AVX-512 16-way assembly kernels (src/asm/sha256_avx512.S) */
typedef struct {
    uint32_t mid[8];
    uint32_t r4[8];
    uint32_t w0_3[4];
    uint32_t c16;
    uint32_t c17_f;
    uint32_t c18;
    uint32_t c19_f;
    uint32_t k17_c17_f;
    uint32_t c17_h;
} avx512_r4_ctx_t;

extern uint32_t sha256_wots_lpt_avx512(
    const avx512_r4_ctx_t *ctx,
    const uint8_t *sig_chains,
    const uint8_t *indexes,
    uint32_t chain_count,
    uint8_t *wots_pk,
    uint8_t *tail_out
);

extern void sha256_fors_10x_avx512(
    const avx512_r4_ctx_t *ctx,
    const uint8_t *fors_sig,
    const uint32_t tidx[16],
    uint8_t fors_roots[160]
);

static const uint32_t SHA256_IV_512[8] = {
    0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
    0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
};

static inline uint64_t load_be64(const uint8_t *p) {
    uint64_t v;
    memcpy(&v, p, 8);
    return __builtin_bswap64(v);
}

static inline void store_be32(uint8_t *p, uint32_t v) {
    uint32_t x = __builtin_bswap32(v);
    memcpy(p, &x, 4);
}

static inline void store_be64(uint8_t *p, uint64_t v) {
    uint64_t x = __builtin_bswap64(v);
    memcpy(p, &x, 8);
}

/* Streaming fallback for very long messages (> 512B) */
typedef struct {
    uint32_t state[8];
    uint64_t count;
    uint8_t buf[64];
} shani_stream_t;

static void stream_update(shani_stream_t *ctx, const uint8_t *data, size_t len) {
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

static void stream_final(shani_stream_t *ctx, uint8_t out[32]) {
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

static inline uint64_t pack_adrs_w01(uint8_t layer, uint64_t tree_index) {
    uint32_t w0 = ((uint32_t)layer << 24) | (uint32_t)(tree_index >> 40);
    uint32_t w1 = (uint32_t)(tree_index >> 8);
    return ((uint64_t)w1 << 32) | (uint64_t)w0;
}

/* noclone and optimize() are GCC-only; Clang needs neither. */
#if defined(__clang__)
#define SHRINCS_NOCLONE __attribute__((noinline))
#else
#define SHRINCS_NOCLONE \
    __attribute__((noinline, noclone, optimize("no-tree-loop-distribute-patterns")))
#endif

static inline uint64_t pack_adrs_w23(uint64_t tree_index, uint8_t type, uint32_t keypair) {
    uint32_t w2 = ((uint32_t)(tree_index & 0xffu) << 24) | ((uint32_t)type << 16) | (keypair >> 16);
    uint32_t w3 = keypair << 16;
    return ((uint64_t)w3 << 32) | (uint64_t)w2;
}

/* Sort n <= 7 packed [cid, step, rem, 0] entries by cid (byte 0) ascending */
static inline void sort_tail_by_cid(uint32_t *t, uint32_t n) {
    for (uint32_t i = 1u; i < n; ++i) {
        uint32_t v = t[i];
        uint32_t c = v & 0xffu;
        uint32_t j = i;
        while (j > 0u && (t[j - 1u] & 0xffu) > c) {
            t[j] = t[j - 1u];
            j--;
        }
        t[j] = v;
    }
}

static inline void convert_mid_to_shani(const uint32_t mid[8], uint32_t mid_shani[8]) {
    uint8_t z[16] = {0};
    uint32_t tmp[20];
    sha256_precomp_r4_shani(mid, z, tmp);
    memcpy(mid_shani, tmp, 32);
}

/* Fast SIMD nibble unpack (16 bytes -> 32 nibbles) & sum */
static inline uint32_t unpack_nibbles_and_sum(const uint8_t in[16], uint8_t out[32]) {
    __m128i v = _mm_loadu_si128((const __m128i *)in);
    __m128i mask = _mm_set1_epi8(0x0f);
    __m128i hi = _mm_and_si128(_mm_srli_epi16(v, 4), mask);
    __m128i lo = _mm_and_si128(v, mask);
    __m128i lo_pair = _mm_unpacklo_epi8(hi, lo);
    __m128i hi_pair = _mm_unpackhi_epi8(hi, lo);
    _mm_storeu_si128((__m128i *)out, lo_pair);
    _mm_storeu_si128((__m128i *)(out + 16), hi_pair);

    __m128i sum_bytes = _mm_add_epi8(hi, lo);
    __m128i sad = _mm_sad_epu8(sum_bytes, _mm_setzero_si128());
    return (uint32_t)_mm_cvtsi128_si32(sad) + (uint32_t)_mm_extract_epi16(sad, 4);
}

static __attribute__((noinline, cold)) void sf_prologue_slow_avx512(
    const uint8_t *message, size_t message_len,
    const uint8_t *ctx, size_t ctx_len,
    const uint8_t *R,
    const uint8_t pk_seed[16],
    const uint8_t sl_root[16],
    const uint8_t sf_root[16],
    uint8_t leaf_height,
    uint64_t leaf_index,
    uint16_t counter,
    uint32_t mid_pair[16],
    uint8_t hashed[16]
) {
    if (ctx_len + message_len <= 512u) {
        uint8_t inbuf[704] __attribute__((aligned(16)));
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
        __m128i z = _mm_setzero_si128();
        _mm_storeu_si128((__m128i *)(inbuf + pos), z);
        _mm_storeu_si128((__m128i *)(inbuf + pos + 16), z);
        _mm_storeu_si128((__m128i *)(inbuf + pos + 32), z);
        _mm_storeu_si128((__m128i *)(inbuf + pos + 48), z);
        inbuf[pos] = 0x80u;
        size_t padded = (pos + 9u + 63u) & ~(size_t)63u;
        store_be64(inbuf + padded - 8u, (uint64_t)msg_total * 8u);

        uint32_t h_and_c = (uint32_t)leaf_height | ((uint32_t)counter << 16);
        sha256_sf_prologue_shani(pk_seed, inbuf, padded >> 6, leaf_index, h_and_c, mid_pair, hashed);
        return;
    }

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

    shani_stream_t hctx;
    size_t hdr_fill = 5u;
    if (ctx_len >= hdr_fill) {
        memcpy(hdr + 59, ctx, hdr_fill);
        sha256_2x_iv_1blk_shani(pk_blk, hdr, mid_pair, hctx.state);
        hctx.count = 64u;
        if (ctx_len > hdr_fill) stream_update(&hctx, ctx + hdr_fill, ctx_len - hdr_fill);
        stream_update(&hctx, sl_root, 16);
    } else {
        if (ctx_len > 0) memcpy(hdr + 59, ctx, ctx_len);
        size_t sl_take = hdr_fill - ctx_len;
        memcpy(hdr + 59 + ctx_len, sl_root, sl_take);
        sha256_2x_iv_1blk_shani(pk_blk, hdr, mid_pair, hctx.state);
        hctx.count = 64u;
        stream_update(&hctx, sl_root + sl_take, 16u - sl_take);
    }
    if (message_len > 0) stream_update(&hctx, message, message_len);
    uint8_t inner[32];
    stream_final(&hctx, inner);

    uint8_t outer_blks[128] __attribute__((aligned(64)));
    memcpy(outer_blks, R, 16);
    memcpy(outer_blks + 16, pk_seed, 16);
    memcpy(outer_blks + 32, inner, 32);
    memcpy(outer_blks + 64, leaf, 9);
    outer_blks[73] = 0x80u;
    memset(outer_blks + 74, 0, 46);
    store_be64(outer_blks + 120, 73ULL * 8ULL);
    uint32_t ost[8];
    memcpy(ost, SHA256_IV_512, 32);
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
    convert_mid_to_shani(mid_pair, mid_pair + 8);
}

static __attribute__((noinline, cold)) void sl_prologue_slow_avx512(
    const uint8_t *message, size_t message_len,
    const uint8_t *ctx, size_t ctx_len,
    const uint8_t *R,
    const uint8_t pk_seed[16],
    const uint8_t sl_root[16],
    const uint8_t sf_root[16],
    uint32_t mid_pair[16],
    uint8_t digest[32]
) {
    if (ctx_len + message_len <= 512u) {
        uint8_t inbuf[704] __attribute__((aligned(16)));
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
        __m128i z = _mm_setzero_si128();
        _mm_storeu_si128((__m128i *)(inbuf + pos), z);
        _mm_storeu_si128((__m128i *)(inbuf + pos + 16), z);
        _mm_storeu_si128((__m128i *)(inbuf + pos + 32), z);
        _mm_storeu_si128((__m128i *)(inbuf + pos + 48), z);
        inbuf[pos] = 0x80u;
        size_t padded = (pos + 9u + 63u) & ~(size_t)63u;
        store_be64(inbuf + padded - 8u, (uint64_t)msg_total * 8u);

        sha256_sl_prologue_shani(pk_seed, inbuf, padded >> 6, mid_pair, digest);
        return;
    }

    uint8_t pk_blk[64] __attribute__((aligned(64)));
    memcpy(pk_blk, pk_seed, 16);
    memset(pk_blk + 16, 0, 48);

    uint8_t hdr[64];
    memcpy(hdr, R, 16);
    memcpy(hdr + 16, pk_seed, 16);
    memcpy(hdr + 32, sl_root, 16);
    hdr[48] = 0u;
    hdr[49] = (uint8_t)ctx_len;

    shani_stream_t hctx;
    size_t hdr_fill = 14u;
    if (ctx_len >= hdr_fill) {
        memcpy(hdr + 50, ctx, hdr_fill);
        sha256_2x_iv_1blk_shani(pk_blk, hdr, mid_pair, hctx.state);
        hctx.count = 64u;
        if (ctx_len > hdr_fill) stream_update(&hctx, ctx + hdr_fill, ctx_len - hdr_fill);
        stream_update(&hctx, sf_root, 16);
    } else {
        if (ctx_len > 0) memcpy(hdr + 50, ctx, ctx_len);
        size_t sf_take = hdr_fill - ctx_len;
        memcpy(hdr + 50 + ctx_len, sf_root, sf_take);
        sha256_2x_iv_1blk_shani(pk_blk, hdr, mid_pair, hctx.state);
        hctx.count = 64u;
        stream_update(&hctx, sf_root + sf_take, 16u - sf_take);
    }
    if (message_len > 0) stream_update(&hctx, message, message_len);
    uint8_t inner[32];
    stream_final(&hctx, inner);

    uint8_t outer_blks[128] __attribute__((aligned(64)));
    memcpy(outer_blks, R, 16);
    memcpy(outer_blks + 16, pk_seed, 16);
    memcpy(outer_blks + 32, inner, 32);
    memset(outer_blks + 64, 0, 56);
    outer_blks[68] = 0x80u;
    store_be64(outer_blks + 120, 68ULL * 8ULL);
    uint32_t ost[8];
    memcpy(ost, SHA256_IV_512, 32);
    sha256_compress_shani(ost, outer_blks, 2);
    for (int i = 0; i < 8; ++i) store_be32(digest + i * 4, ost[i]);
    convert_mid_to_shani(mid_pair, mid_pair + 8);
}

static int verify_stateful_avx512(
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

    if (__builtin_expect((ctx_len == 0u) & (message_len == 32u), 1)) {
        /* Hot Bitcoin 32-byte message fast path: fixed 128B (2-block) stack buffer! */
        uint8_t inbuf[128] __attribute__((aligned(16)));
        __m128i z = _mm_setzero_si128();
        memcpy(inbuf, R, 16);
        memcpy(inbuf + 16, pk_seed, 16);
        memcpy(inbuf + 32, sf_root, 16);
        inbuf[48] = leaf_height;
        store_be64(inbuf + 49, leaf_index);
        inbuf[57] = 0u;
        inbuf[58] = 0u;
        memcpy(inbuf + 59, sl_root, 16);
        memcpy(inbuf + 75, message, 32);
        _mm_store_si128((__m128i *)(inbuf + 112), z);
        inbuf[107] = 0x80u;
        inbuf[108] = 0u; inbuf[109] = 0u; inbuf[110] = 0u; inbuf[111] = 0u;
        store_be64(inbuf + 120, 107ULL * 8ULL);

        uint32_t h_and_c = (uint32_t)leaf_height | ((uint32_t)counter << 16);
        sha256_sf_prologue_shani(pk_seed, inbuf, 2u, leaf_index, h_and_c, mid_pair, hashed);
    } else {
        sf_prologue_slow_avx512(message, message_len, ctx, ctx_len, R, pk_seed, sl_root, sf_root,
                                leaf_height, leaf_index, counter, mid_pair, hashed);
    }

    uint8_t indexes[WOTS_C_CHAIN_COUNT] __attribute__((aligned(16)));
    if (unpack_nibbles_and_sum(hashed, indexes) != WOTS_C_CONSTANT_SUM) return 0;

    /* 16-way AVX-512 WOTS+C chains -> write directly into t_buf + 22 (ZERO copy for T_sf!) */
    uint8_t t_buf[576] __attribute__((aligned(16)));
    t_buf[0] = leaf_height;
    store_be64(t_buf + 1, leaf_index);
    t_buf[9] = ADRS_SF_WOTS_C_PK;
    memset(t_buf + 10, 0, 12);

    avx512_r4_ctx_t ctx512;
    uint32_t r4_shani[20];
    sha256_precomp_r4_both_shani(
        mid_pair,
        pack_adrs_w01(leaf_height, leaf_index),
        pack_adrs_w23(leaf_index, ADRS_SF_WOTS_C_HASH, 0u),
        &ctx512, r4_shani
    );

    uint32_t tail_u32[12] __attribute__((aligned(16)));
    uint32_t n_tail = sha256_wots_lpt_avx512(
        &ctx512, wots_chains, indexes, WOTS_C_CHAIN_COUNT, t_buf + 22, (uint8_t *)tail_u32
    );
    if (n_tail > 1u) sort_tail_by_cid(tail_u32, n_tail);

    /* Pad 9-block T_sf (total = 534B) with 3x SSE stores (zero memset/vzeroupper!) */
    __m128i z16 = _mm_setzero_si128();
    _mm_storeu_si128((__m128i *)(t_buf + 534), z16);
    _mm_storeu_si128((__m128i *)(t_buf + 550), z16);
    _mm_storeu_si128((__m128i *)(t_buf + 560), z16);
    t_buf[534] = 0x80u;
    store_be64(t_buf + 568, (uint64_t)(64u + 534u) * 8u);

    /* Single uninterrupted SHA-NI call: ALL tail chains || T_sf prefix -> T_sf rem -> FXMSS path! */
    uint8_t node[16];
    uint32_t h_d_ntail = (uint32_t)leaf_height | (leaf_depth << 8) | (n_tail << 24);
    sha256_tail_T_and_fxmss_shani(
        r4_shani, t_buf, (uint8_t *)tail_u32, h_d_ntail, leaf_index, auth_path, node
    );

    return memcmp(node, sf_root, 16) == 0;
}

static int verify_stateless_avx512(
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

    if (__builtin_expect((ctx_len == 0u) & (message_len == 32u), 1)) {
        uint8_t inbuf[128] __attribute__((aligned(16)));
        __m128i z = _mm_setzero_si128();
        memcpy(inbuf, R, 16);
        memcpy(inbuf + 16, pk_seed, 16);
        memcpy(inbuf + 32, sl_root, 16);
        inbuf[48] = 0u;
        inbuf[49] = 0u;
        memcpy(inbuf + 50, sf_root, 16);
        memcpy(inbuf + 66, message, 32);
        _mm_storeu_si128((__m128i *)(inbuf + 98), z);
        _mm_store_si128((__m128i *)(inbuf + 112), z);
        inbuf[98] = 0x80u;
        store_be64(inbuf + 120, 98ULL * 8ULL);

        sha256_sl_prologue_shani(pk_seed, inbuf, 2u, mid_pair, digest);
    } else {
        sl_prologue_slow_avx512(message, message_len, ctx, ctx_len, R, pk_seed, sl_root, sf_root, mid_pair, digest);
    }

    /* Branchless bswap64 unpack of tree_index (36b), leaf_index (9b), and 10x 13-bit FORS indices! */
    uint64_t tree_index = load_be64(digest + 14) & ((1ULL << SPHX_TREE_INDEX_BITS) - 1ULL);
    uint32_t leaf_index = (((uint32_t)digest[22] << 8) | (uint32_t)digest[23]) & ((1u << SPHX_XMSS_HEIGHT) - 1u);

    uint64_t d_lo = load_be64(digest);
    uint64_t d_hi = load_be64(digest + 8);
    uint32_t tidx[16] __attribute__((aligned(16)));
    tidx[0] = (0u << 13) | (uint32_t)(d_lo >> 51);
    tidx[1] = (1u << 13) | (uint32_t)((d_lo >> 38) & 0x1fffu);
    tidx[2] = (2u << 13) | (uint32_t)((d_lo >> 25) & 0x1fffu);
    tidx[3] = (3u << 13) | (uint32_t)((d_lo >> 12) & 0x1fffu);
    tidx[4] = (4u << 13) | (uint32_t)(((d_lo & 0xfffu) << 1) | (d_hi >> 63));
    tidx[5] = (5u << 13) | (uint32_t)((d_hi >> 50) & 0x1fffu);
    tidx[6] = (6u << 13) | (uint32_t)((d_hi >> 37) & 0x1fffu);
    tidx[7] = (7u << 13) | (uint32_t)((d_hi >> 24) & 0x1fffu);
    tidx[8] = (8u << 13) | (uint32_t)((d_hi >> 11) & 0x1fffu);
    tidx[9] = (9u << 13) | (uint32_t)(((d_hi & 0x7ffu) << 2) | (digest[16] >> 6));
    tidx[10] = tidx[11] = tidx[12] = tidx[13] = tidx[14] = tidx[15] = 0;

    avx512_r4_ctx_t ctx512;
    sha256_precomp_r4_both_shani(
        mid_pair,
        pack_adrs_w01(0u, tree_index),
        pack_adrs_w23(tree_index, ADRS_SL_FORS_TREE, leaf_index),
        &ctx512, NULL
    );

    uint8_t tk_buf[192] __attribute__((aligned(16)));
    tk_buf[0] = 0;
    store_be64(tk_buf + 1, tree_index);
    tk_buf[9] = ADRS_SL_FORS_ROOTS;
    store_be32(tk_buf + 10, leaf_index);
    memset(tk_buf + 14, 0, 8);
    sha256_fors_10x_avx512(&ctx512, fors_sig, tidx, tk_buf + 22);

    /* T_k (3 blocks, total = 182B) */
    tk_buf[182] = 0x80u;
    tk_buf[183] = 0u;
    store_be64(tk_buf + 184, (uint64_t)(64u + 182u) * 8u);
    uint8_t cur_msg[16];
    sha256_tweak_T_mid_shani(mid_pair + 8, tk_buf, 3u, cur_msg);

    uint8_t tsl_buf[640] __attribute__((aligned(16)));
    __m128i z16 = _mm_setzero_si128();
    /* Pad 10-block T_sl tail ONCE outside the 5-layer loop! (bytes 582..639 are invariant!) */
    _mm_storeu_si128((__m128i *)(tsl_buf + 582), z16);
    _mm_storeu_si128((__m128i *)(tsl_buf + 598), z16);
    _mm_storeu_si128((__m128i *)(tsl_buf + 614), z16);
    _mm_storeu_si128((__m128i *)(tsl_buf + 624), z16);
    tsl_buf[582] = 0x80u;
    store_be64(tsl_buf + 632, (uint64_t)(64u + 582u) * 8u);
    memset(tsl_buf + 14, 0, 8);

    for (uint32_t layer = 0; layer < SPHX_LAYER_COUNT; ++layer) {
        const uint8_t *layer_sig = ht_sig + layer * SPHX_XMSS_SIG_SIZE;
        const uint8_t *wots_sig = layer_sig;
        const uint8_t *xmss_auth = layer_sig + WOTS_TW_CHAINS_SIZE;

        uint8_t indexes[40] __attribute__((aligned(16)));
        uint32_t sum = unpack_nibbles_and_sum(cur_msg, indexes);
        uint32_t csum = WOTS_TW_CHECKSUM_MAX - sum;
        indexes[32] = (uint8_t)((csum >> 8) & 0x0fu);
        indexes[33] = (uint8_t)((csum >> 4) & 0x0fu);
        indexes[34] = (uint8_t)(csum & 0x0fu);

        tsl_buf[0] = (uint8_t)layer;
        store_be64(tsl_buf + 1, tree_index);
        tsl_buf[9] = ADRS_SL_WOTS_TW_PK;
        store_be32(tsl_buf + 10, leaf_index);

        uint32_t r4_shani[20];
        sha256_precomp_r4_both_shani(
            mid_pair,
            pack_adrs_w01((uint8_t)layer, tree_index),
            pack_adrs_w23(tree_index, ADRS_SL_WOTS_TW_HASH, leaf_index),
            &ctx512, r4_shani
        );

        uint32_t tail_u32[12] __attribute__((aligned(16)));
        uint32_t n_tail = sha256_wots_lpt_avx512(
            &ctx512, wots_sig, indexes, WOTS_TW_CHAIN_COUNT, tsl_buf + 22, (uint8_t *)tail_u32
        );
        if (n_tail > 1u) sort_tail_by_cid(tail_u32, n_tail);

        /* Single uninterrupted SHA-NI call: ALL tail chains || T_sl prefix -> T_sl rem -> XMSS! */
        sha256_tail_T_and_xmss_shani(
            r4_shani, tsl_buf, (uint8_t *)tail_u32, leaf_index | (n_tail << 16), xmss_auth, cur_msg
        );

        leaf_index = (uint32_t)(tree_index & ((1u << SPHX_XMSS_HEIGHT) - 1u));
        tree_index >>= SPHX_XMSS_HEIGHT;
    }

    return memcmp(cur_msg, sl_root, 16) == 0;
}

int shrincs_verify_avx512_shani(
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
        return verify_stateless_avx512(message, message_len, signature, signature_len, ctx, ctx_len, pk_seed, sl_root, sf_root);
    } else {
        return verify_stateful_avx512(message, message_len, signature, signature_len, ctx, ctx_len, pk_seed, sl_root, sf_root);
    }
}
