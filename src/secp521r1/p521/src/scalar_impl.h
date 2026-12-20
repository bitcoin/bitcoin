/***********************************************************************
 * Copyright (c) 2014 Pieter Wuille                                    *
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 ***********************************************************************/

#ifndef P521_SCALAR_IMPL_H
#define P521_SCALAR_IMPL_H

#include "scalar.h"
#include "util.h"

#if defined(EXHAUSTIVE_TEST_ORDER)
#include "scalar_low_impl.h"
#else

#if defined(SECP256K1_WIDEMUL_INT128)
#include "int128_impl.h"
#include "modinv64_impl.h"
#else
#include "modinv32_impl.h"
#endif

static const uint64_t p521_sc_n[9] = P521_SC_N;
static const uint64_t p521_sc_nc[5] = P521_SC_NC; /* 2^521 - n */
static const uint64_t p521_sc_half_n[9] = P521_SC_HALF_N;

/* Constant-time 64-bit add with carry-in (0 or 1): *sum = a + b + cin, *cout in {0, 1}.
 * Uses 32-bit halves when native 128-bit integers are unavailable so 32-bit compilers
 * (e.g. i686-gcc) never lower 64-bit '<' carry tests into secret-dependent branches. */
static SECP256K1_INLINE void p521_u64_addc(uint64_t *sum, uint64_t *cout, uint64_t a, uint64_t b, uint64_t cin) {
#if defined(SECP256K1_WIDEMUL_INT128) && defined(SECP256K1_INT128_NATIVE)
    secp256k1_uint128 t = (secp256k1_uint128)a + b + cin;
    *sum = (uint64_t)t;
    *cout = (uint64_t)(t >> 64);
#else
    uint64_t lo = (a & 0xffffffffULL) + (b & 0xffffffffULL) + cin;
    uint64_t hi = (a >> 32) + (b >> 32) + (lo >> 32);
    *sum = (lo & 0xffffffffULL) | (hi << 32);
    *cout = hi >> 32;
#endif
}

/* Constant-time 64-bit 3-way add: *sum = a + b + c (arbitrary c), *cout in {0, 1, 2}. */
static SECP256K1_INLINE void p521_u64_add3(uint64_t *sum, uint64_t *cout, uint64_t a, uint64_t b, uint64_t c) {
#if defined(SECP256K1_WIDEMUL_INT128) && defined(SECP256K1_INT128_NATIVE)
    secp256k1_uint128 t = (secp256k1_uint128)a + b + c;
    *sum = (uint64_t)t;
    *cout = (uint64_t)(t >> 64);
#else
    uint64_t lo = (a & 0xffffffffULL) + (b & 0xffffffffULL) + (c & 0xffffffffULL);
    uint64_t hi = (a >> 32) + (b >> 32) + (c >> 32) + (lo >> 32);
    *sum = (lo & 0xffffffffULL) | (hi << 32);
    *cout = hi >> 32;
#endif
}

/* Constant-time 64-bit subtract with borrow-in (0 or 1): *diff = a - b - bin, *bout in {0, 1}. */
static SECP256K1_INLINE void p521_u64_subb(uint64_t *diff, uint64_t *bout, uint64_t a, uint64_t b, uint64_t bin) {
#if defined(SECP256K1_WIDEMUL_INT128) && defined(SECP256K1_INT128_NATIVE)
    secp256k1_uint128 t = (secp256k1_uint128)a - b - bin;
    *diff = (uint64_t)t;
    *bout = (uint64_t)(t >> 127);
#else
    uint64_t lo = (a & 0xffffffffULL) - (b & 0xffffffffULL) - bin;
    uint64_t hi = (a >> 32) - (b >> 32) - (lo >> 63);
    *diff = (lo & 0xffffffffULL) | (hi << 32);
    *bout = hi >> 63;
#endif
}

/* Constant-time check: returns 1 iff a >= n (9 x 64-bit words). */
static int p521_sc_gte_n(const uint64_t *a) {
    uint64_t borrow = 0;
    int i;
    for (i = 0; i < 9; i++) {
        uint64_t dummy;
        p521_u64_subb(&dummy, &borrow, a[i], p521_sc_n[i], borrow);
    }
    return (int)(1 - borrow);
}

#ifdef VERIFY
static void p521_scalar_verify(const p521_scalar *r) {
    VERIFY_CHECK(!p521_sc_gte_n(r->d));
}
#endif

/* Constant-time conditional subtraction of n: if cond == 1, r = a - n; else r = a. */
static void p521_sc_csub_n(uint64_t *r, const uint64_t *a, int cond) {
    volatile int vcond = cond;
    uint64_t mask = -(uint64_t)vcond;
    uint64_t borrow = 0;
    int i;
    VERIFY_CHECK(cond == 0 || cond == 1);
    for (i = 0; i < 9; i++) {
        uint64_t ai = a[i];
        uint64_t diff;
        p521_u64_subb(&diff, &borrow, ai, p521_sc_n[i], borrow);
        r[i] = (ai & ~mask) | (diff & mask);
    }
}

/* Portable 64x64 -> 128 bit multiply helper (works under INT128 native/struct and INT64). */
static SECP256K1_INLINE void p521_mul64(uint64_t *hi, uint64_t *lo, uint64_t a, uint64_t b) {
#if defined(SECP256K1_WIDEMUL_INT128) && defined(SECP256K1_INT128_NATIVE)
    secp256k1_uint128 p = (secp256k1_uint128)a * b;
    *lo = (uint64_t)p;
    *hi = (uint64_t)(p >> 64);
#elif defined(SECP256K1_WIDEMUL_INT128)
    secp256k1_uint128 p;
    secp256k1_u128_mul(&p, a, b);
    *lo = secp256k1_u128_to_u64(&p);
    *hi = secp256k1_u128_hi_u64(&p);
#else
    uint32_t a0 = (uint32_t)a, a1 = (uint32_t)(a >> 32);
    uint32_t b0 = (uint32_t)b, b1 = (uint32_t)(b >> 32);
    uint64_t p00 = (uint64_t)a0 * b0;
    uint64_t p01 = (uint64_t)a0 * b1;
    uint64_t p10 = (uint64_t)a1 * b0;
    uint64_t p11 = (uint64_t)a1 * b1;
    uint64_t mid = (p00 >> 32) + (p01 & 0xffffffffULL) + (p10 & 0xffffffffULL);
    *lo = (p00 & 0xffffffffULL) | (mid << 32);
    *hi = p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32);
#endif
}

/* Constant-time schoolbook multiply-accumulate: acc[0..an+bn-1] += a[0..an-1] * b[0..bn-1].
 * Caller must zero acc before calling (or preload it with an addend). */
static void p521_mul_acc(uint64_t *acc, int acc_len, const uint64_t *a, int an, const uint64_t *b, int bn) {
    int i, j;
    for (i = 0; i < an; i++) {
        uint64_t carry = 0;
        for (j = 0; j < bn; j++) {
            uint64_t hi, lo, sum, cout;
            p521_mul64(&hi, &lo, a[i], b[j]);
            p521_u64_add3(&sum, &cout, acc[i + j], lo, carry);
            acc[i + j] = sum;
            carry = hi + cout;
        }
        for (j = i + bn; j < acc_len; j++) {
            uint64_t sum, cout;
            p521_u64_add3(&sum, &cout, acc[j], carry, 0);
            acc[j] = sum;
            carry = cout;
        }
        VERIFY_CHECK(carry == 0);
    }
}

static void p521_scalar_clear(p521_scalar *r) {
    secp256k1_memclear_explicit(r, sizeof(*r));
}

static unsigned int p521_scalar_get_bits_limb32(const p521_scalar *a, unsigned int offset, unsigned int count) {
    unsigned int w = offset >> 6;
    unsigned int b = offset & 63U;
    uint64_t val;
    P521_SCALAR_VERIFY(a);
    VERIFY_CHECK(count > 0 && count <= 32);
    VERIFY_CHECK(offset + count <= 576);
    if (w >= 9) {
        return 0;
    }
    val = a->d[w] >> b;
    if (b + count > 64 && w + 1 < 9) {
        val |= a->d[w + 1] << (64U - b);
    }
    return (unsigned int)(val & ((1ULL << count) - 1ULL));
}

static unsigned int p521_scalar_get_bits_var(const p521_scalar *a, unsigned int offset, unsigned int count) {
    return p521_scalar_get_bits_limb32(a, offset, count);
}

static void p521_scalar_set_b66_wide(p521_scalar *r, const unsigned char *bin) {
    uint64_t w[9];
    uint64_t hi, carry = 0;
    int i, ge;
    for (i = 0; i < 8; i++) {
        w[i] = secp256k1_read_be64(bin + 2 + 8 * (7 - i));
    }
    w[8] = ((uint64_t)bin[0] << 8) | (uint64_t)bin[1];
    hi = w[8] >> 9; /* top 7 bits in [0, 127] */
    w[8] &= 0x1ffULL;

    /* Fold hi * 2^521 == hi * NC (mod n). Since hi < 128 and NC < 2^259,
     * w + hi * NC < 2^521 + 2^266 < 2*n. */
    for (i = 0; i < 5; i++) {
        uint64_t p_hi, p_lo, sum, cout;
        p521_mul64(&p_hi, &p_lo, hi, p521_sc_nc[i]);
        p521_u64_add3(&sum, &cout, w[i], p_lo, carry);
        w[i] = sum;
        carry = p_hi + cout;
    }
    for (i = 5; i < 9; i++) {
        uint64_t sum, cout;
        p521_u64_add3(&sum, &cout, w[i], carry, 0);
        w[i] = sum;
        carry = cout;
    }
    VERIFY_CHECK(carry == 0);
    ge = p521_sc_gte_n(w);
    p521_sc_csub_n(r->d, w, ge);
    secp256k1_memclear_explicit(w, sizeof(w));
    P521_SCALAR_VERIFY(r);
}

static void p521_scalar_set_b66(p521_scalar *r, const unsigned char *bin, int *overflow) {
    uint64_t w[9];
    uint64_t hi;
    int ov, i;
    for (i = 0; i < 8; i++) {
        w[i] = secp256k1_read_be64(bin + 2 + 8 * (7 - i));
    }
    w[8] = ((uint64_t)bin[0] << 8) | (uint64_t)bin[1];
    hi = w[8] >> 9;
    ov = (int)(hi != 0) | p521_sc_gte_n(w);
    if (overflow != NULL) {
        *overflow = ov;
    }
    p521_scalar_set_b66_wide(r, bin);
    secp256k1_memclear_explicit(w, sizeof(w));
}

static int p521_scalar_set_b66_seckey(p521_scalar *r, const unsigned char *bin) {
    int overflow = 0;
    int valid;
    p521_scalar_set_b66(r, bin, &overflow);
    valid = (int)(!overflow) & (int)(!p521_scalar_is_zero(r));
    p521_scalar_cmov(r, &p521_scalar_zero, !valid);
    return valid;
}

static void p521_scalar_set_int(p521_scalar *r, unsigned int v) {
    int i;
    r->d[0] = (uint64_t)v;
    for (i = 1; i < 9; i++) r->d[i] = 0;
    P521_SCALAR_VERIFY(r);
}

static void p521_scalar_get_b66(unsigned char *bin, const p521_scalar *a) {
    int i;
    P521_SCALAR_VERIFY(a);
    bin[0] = (unsigned char)((a->d[8] >> 8) & 0xffU);
    bin[1] = (unsigned char)(a->d[8] & 0xffU);
    for (i = 0; i < 8; i++) {
        secp256k1_write_be64(bin + 2 + 8 * (7 - i), a->d[i]);
    }
}

static int p521_scalar_add(p521_scalar *r, const p521_scalar *a, const p521_scalar *b) {
    uint64_t t[9];
    uint64_t carry = 0;
    int i, overflow;
    P521_SCALAR_VERIFY(a);
    P521_SCALAR_VERIFY(b);
    for (i = 0; i < 9; i++) {
        p521_u64_addc(&t[i], &carry, a->d[i], b->d[i], carry);
    }
    VERIFY_CHECK(carry == 0);
    overflow = p521_sc_gte_n(t);
    p521_sc_csub_n(r->d, t, overflow);
    secp256k1_memclear_explicit(t, sizeof(t));
    P521_SCALAR_VERIFY(r);
    return overflow;
}

static void p521_scalar_cadd_bit(p521_scalar *r, unsigned int bit, int flag) {
    uint64_t carry = 0;
    unsigned int w = bit >> 6;
    uint64_t addend;
    int i, overflow;
    P521_SCALAR_VERIFY(r);
    VERIFY_CHECK(bit < 521);
    VERIFY_CHECK(flag == 0 || flag == 1);
    addend = ((uint64_t)flag) << (bit & 63U);
    for (i = (int)w; i < 9; i++) {
        uint64_t add_i = (i == (int)w) ? addend : 0;
        p521_u64_addc(&r->d[i], &carry, r->d[i], add_i, carry);
    }
    VERIFY_CHECK(carry == 0);
    overflow = p521_sc_gte_n(r->d);
    p521_sc_csub_n(r->d, r->d, overflow);
    P521_SCALAR_VERIFY(r);
}

static void p521_scalar_mul(p521_scalar *r, const p521_scalar *a, const p521_scalar *b) {
    uint64_t prod[18];
    uint64_t h0[9], m1[14], h1[5], m2[10];
    int i, ge;
    P521_SCALAR_VERIFY(a);
    P521_SCALAR_VERIFY(b);

    memset(prod, 0, sizeof(prod));
    p521_mul_acc(prod, 18, a->d, 9, b->d, 9);

    /* Split prod = L0 + 2^521 * H0. */
    memset(m1, 0, sizeof(m1));
    for (i = 0; i < 8; i++) m1[i] = prod[i];
    m1[8] = prod[8] & 0x1ffULL;
    for (i = 0; i < 8; i++) {
        h0[i] = (prod[i + 8] >> 9) | (prod[i + 9] << 55);
    }
    h0[8] = prod[16] >> 9;

    /* m1 = L0 + H0 * NC (< 2^780). */
    p521_mul_acc(m1, 14, h0, 9, p521_sc_nc, 5);

    /* Split m1 = L1 + 2^521 * H1 (H1 < 2^259, fits in 5 words). */
    memset(m2, 0, sizeof(m2));
    for (i = 0; i < 8; i++) m2[i] = m1[i];
    m2[8] = m1[8] & 0x1ffULL;
    for (i = 0; i < 4; i++) {
        h1[i] = (m1[i + 8] >> 9) | (m1[i + 9] << 55);
    }
    h1[4] = m1[12] >> 9;

    /* m2 = L1 + H1 * NC (< 2^521 + 2^518 < 2*n). */
    p521_mul_acc(m2, 10, h1, 5, p521_sc_nc, 5);
    VERIFY_CHECK(m2[9] == 0);

    ge = p521_sc_gte_n(m2);
    p521_sc_csub_n(r->d, m2, ge);

    secp256k1_memclear_explicit(prod, sizeof(prod));
    secp256k1_memclear_explicit(h0, sizeof(h0));
    secp256k1_memclear_explicit(m1, sizeof(m1));
    secp256k1_memclear_explicit(h1, sizeof(h1));
    secp256k1_memclear_explicit(m2, sizeof(m2));
    P521_SCALAR_VERIFY(r);
}

static int p521_scalar_shr_int(p521_scalar *r, int n) {
    int ret, i;
    P521_SCALAR_VERIFY(r);
    VERIFY_CHECK(n > 0);
    VERIFY_CHECK(n < 16);
    ret = (int)(r->d[0] & ((1ULL << n) - 1ULL));
    for (i = 0; i < 8; i++) {
        r->d[i] = (r->d[i] >> n) | (r->d[i + 1] << (64 - n));
    }
    r->d[8] >>= n;
    P521_SCALAR_VERIFY(r);
    return ret;
}

#if defined(SECP256K1_WIDEMUL_INT128)
static const p521_modinv64_modinfo p521_const_modinfo_scalar = {
    {P521_MODINV64_N},
    P521_MODINV64_N_INV62
};

static void p521_scalar_to_signed62(p521_modinv64_signed62 *r, const p521_scalar *a) {
    const uint64_t M62 = UINT64_MAX >> 2;
    const uint64_t *d = a->d;
    r->v[0] = (int64_t)( d[0] & M62);
    r->v[1] = (int64_t)(((d[0] >> 62) | (d[1] <<  2)) & M62);
    r->v[2] = (int64_t)(((d[1] >> 60) | (d[2] <<  4)) & M62);
    r->v[3] = (int64_t)(((d[2] >> 58) | (d[3] <<  6)) & M62);
    r->v[4] = (int64_t)(((d[3] >> 56) | (d[4] <<  8)) & M62);
    r->v[5] = (int64_t)(((d[4] >> 54) | (d[5] << 10)) & M62);
    r->v[6] = (int64_t)(((d[5] >> 52) | (d[6] << 12)) & M62);
    r->v[7] = (int64_t)(((d[6] >> 50) | (d[7] << 14)) & M62);
    r->v[8] = (int64_t)( (d[7] >> 48) | (d[8] << 16));
}

static void p521_scalar_from_signed62(p521_scalar *r, const p521_modinv64_signed62 *a) {
    uint64_t v0 = (uint64_t)a->v[0], v1 = (uint64_t)a->v[1], v2 = (uint64_t)a->v[2];
    uint64_t v3 = (uint64_t)a->v[3], v4 = (uint64_t)a->v[4], v5 = (uint64_t)a->v[5];
    uint64_t v6 = (uint64_t)a->v[6], v7 = (uint64_t)a->v[7], v8 = (uint64_t)a->v[8];
    r->d[0] =  v0        | (v1 << 62);
    r->d[1] = (v1 >>  2) | (v2 << 60);
    r->d[2] = (v2 >>  4) | (v3 << 58);
    r->d[3] = (v3 >>  6) | (v4 << 56);
    r->d[4] = (v4 >>  8) | (v5 << 54);
    r->d[5] = (v5 >> 10) | (v6 << 52);
    r->d[6] = (v6 >> 12) | (v7 << 50);
    r->d[7] = (v7 >> 14) | (v8 << 48);
    r->d[8] =  v8 >> 16;
}

static void p521_scalar_inverse(p521_scalar *r, const p521_scalar *x) {
    p521_modinv64_signed62 s;
    P521_SCALAR_VERIFY(x);
    p521_scalar_to_signed62(&s, x);
    p521_modinv64(&s, &p521_const_modinfo_scalar);
    p521_scalar_from_signed62(r, &s);
    secp256k1_memclear_explicit(&s, sizeof(s));
    P521_SCALAR_VERIFY(r);
}

static void p521_scalar_inverse_var(p521_scalar *r, const p521_scalar *x) {
    p521_modinv64_signed62 s;
    P521_SCALAR_VERIFY(x);
    p521_scalar_to_signed62(&s, x);
    p521_modinv64_var(&s, &p521_const_modinfo_scalar);
    p521_scalar_from_signed62(r, &s);
    P521_SCALAR_VERIFY(r);
}
#else
static const p521_modinv32_modinfo p521_const_modinfo_scalar = {
    {P521_MODINV32_N},
    P521_MODINV32_N_INV30
};

static void p521_scalar_to_signed30(p521_modinv32_signed30 *r, const p521_scalar *a) {
    const uint64_t M30 = 0x3fffffffULL;
    uint64_t acc = 0;
    int bits = 0, out = 0, i;
    for (i = 0; i < 8; i++) {
        uint64_t w = a->d[i];
        int left = 64;
        while (left > 0) {
            int need = 30 - bits;
            if (left >= need) {
                acc |= (w & ((1ULL << need) - 1ULL)) << bits;
                r->v[out++] = (int32_t)(acc & M30);
                w >>= need;
                left -= need;
                acc = 0;
                bits = 0;
            } else {
                acc |= w << bits;
                bits += left;
                left = 0;
            }
        }
    }
    acc |= a->d[8] << bits;
    while (out < 18) {
        r->v[out++] = (int32_t)(acc & M30);
        acc >>= 30;
    }
}

static void p521_scalar_from_signed30(p521_scalar *r, const p521_modinv32_signed30 *a) {
    uint64_t acc = 0;
    int bits = 0, w = 0, i;
    for (i = 0; i < 18; i++) {
        uint64_t v = (uint64_t)(uint32_t)a->v[i];
        int left = 30;
        while (left > 0 && w < 8) {
            int need = 64 - bits;
            if (left >= need) {
                acc |= (v & ((1ULL << need) - 1ULL)) << bits;
                r->d[w++] = acc;
                v >>= need;
                left -= need;
                acc = 0;
                bits = 0;
            } else {
                acc |= v << bits;
                bits += left;
                left = 0;
            }
        }
        if (w == 8 && left > 0) {
            acc |= v << bits;
            bits += left;
        }
    }
    r->d[8] = acc & 0x1ffULL;
}

static void p521_scalar_inverse(p521_scalar *r, const p521_scalar *x) {
    p521_modinv32_signed30 s;
    P521_SCALAR_VERIFY(x);
    p521_scalar_to_signed30(&s, x);
    p521_modinv32(&s, &p521_const_modinfo_scalar);
    p521_scalar_from_signed30(r, &s);
    secp256k1_memclear_explicit(&s, sizeof(s));
    P521_SCALAR_VERIFY(r);
}

static void p521_scalar_inverse_var(p521_scalar *r, const p521_scalar *x) {
    p521_modinv32_signed30 s;
    P521_SCALAR_VERIFY(x);
    p521_scalar_to_signed30(&s, x);
    p521_modinv32_var(&s, &p521_const_modinfo_scalar);
    p521_scalar_from_signed30(r, &s);
    P521_SCALAR_VERIFY(r);
}
#endif

static int p521_scalar_is_zero(const p521_scalar *a) {
    uint64_t acc = 0;
    uint32_t acc32;
    int i;
    P521_SCALAR_VERIFY(a);
    for (i = 0; i < 9; i++) acc |= a->d[i];
    acc32 = (uint32_t)acc | (uint32_t)(acc >> 32);
    return acc32 == 0;
}

static int p521_scalar_is_one(const p521_scalar *a) {
    uint64_t acc;
    int i;
    P521_SCALAR_VERIFY(a);
    acc = a->d[0] ^ 1ULL;
    for (i = 1; i < 9; i++) acc |= a->d[i];
    return acc == 0;
}

static int p521_scalar_is_even(const p521_scalar *a) {
    P521_SCALAR_VERIFY(a);
    return (int)((a->d[0] & 1ULL) == 0);
}

static int p521_scalar_is_high(const p521_scalar *a) {
    /* Return 1 iff a > HALF_N = (n - 1) / 2 (constant time). */
    uint64_t borrow = 0;
    int i;
    P521_SCALAR_VERIFY(a);
    /* Compute HALF_N - a: borrow == 1 iff a > HALF_N. */
    for (i = 0; i < 9; i++) {
        uint64_t dummy;
        p521_u64_subb(&dummy, &borrow, p521_sc_half_n[i], a->d[i], borrow);
    }
    return (int)borrow;
}

static void p521_scalar_negate(p521_scalar *r, const p521_scalar *a) {
    volatile int vnonzero = !p521_scalar_is_zero(a);
    uint64_t mask = -(uint64_t)vnonzero;
    uint64_t borrow = 0;
    int i;
    P521_SCALAR_VERIFY(a);
    for (i = 0; i < 9; i++) {
        uint64_t diff;
        p521_u64_subb(&diff, &borrow, p521_sc_n[i], a->d[i], borrow);
        r->d[i] = diff & mask;
    }
    P521_SCALAR_VERIFY(r);
}

static int p521_scalar_cond_negate(p521_scalar *r, int flag) {
    p521_scalar neg;
    VERIFY_CHECK(flag == 0 || flag == 1);
    p521_scalar_negate(&neg, r);
    p521_scalar_cmov(r, &neg, flag);
    p521_scalar_clear(&neg);
    return 2 * (flag == 0) - 1;
}

static int p521_scalar_eq(const p521_scalar *a, const p521_scalar *b) {
    uint64_t diff = 0;
    int i;
    P521_SCALAR_VERIFY(a);
    P521_SCALAR_VERIFY(b);
    for (i = 0; i < 9; i++) diff |= (a->d[i] ^ b->d[i]);
    return diff == 0;
}

static void p521_scalar_cmov(p521_scalar *r, const p521_scalar *a, int flag) {
    uint64_t mask0, mask1;
    volatile int vflag = flag;
    int i;
    VERIFY_CHECK(flag == 0 || flag == 1);
    P521_SCALAR_VERIFY(a);
    mask0 = (uint64_t)vflag + ~((uint64_t)0);
    mask1 = ~mask0;
    for (i = 0; i < 9; i++) {
        r->d[i] = (r->d[i] & mask0) | (a->d[i] & mask1);
    }
}

static void p521_scalar_half(p521_scalar *r, const p521_scalar *a) {
    volatile int vodd = (int)(a->d[0] & 1ULL);
    uint64_t mask = -(uint64_t)vodd;
    uint64_t t[9];
    uint64_t carry = 0;
    int i;
    P521_SCALAR_VERIFY(a);
    for (i = 0; i < 9; i++) {
        uint64_t add = p521_sc_n[i] & mask;
        p521_u64_addc(&t[i], &carry, a->d[i], add, carry);
    }
    VERIFY_CHECK(carry == 0);
    VERIFY_CHECK((t[0] & 1ULL) == 0);
    for (i = 0; i < 8; i++) {
        r->d[i] = (t[i] >> 1) | (t[i + 1] << 63);
    }
    r->d[8] = t[8] >> 1;
    secp256k1_memclear_explicit(t, sizeof(t));
    P521_SCALAR_VERIFY(r);
}

static void p521_scalar_split_g(p521_scalar *w0, p521_scalar *w1, const p521_scalar *w) {
    p521_scalar in = *w;
    int i;
    P521_SCALAR_VERIFY(&in);
    /* w0 = w mod 2^261 (low 4 words + low 5 bits of word 4). */
    w0->d[0] = in.d[0];
    w0->d[1] = in.d[1];
    w0->d[2] = in.d[2];
    w0->d[3] = in.d[3];
    w0->d[4] = in.d[4] & 0x1fULL;
    for (i = 5; i < 9; i++) w0->d[i] = 0;

    /* w1 = w >> 261 (bits 261..520 -> 260 bits). */
    w1->d[0] = (in.d[4] >> 5) | (in.d[5] << 59);
    w1->d[1] = (in.d[5] >> 5) | (in.d[6] << 59);
    w1->d[2] = (in.d[6] >> 5) | (in.d[7] << 59);
    w1->d[3] = (in.d[7] >> 5) | (in.d[8] << 59);
    w1->d[4] = (in.d[8] >> 5);
    for (i = 5; i < 9; i++) w1->d[i] = 0;

    p521_scalar_clear(&in);
    P521_SCALAR_VERIFY(w0);
    P521_SCALAR_VERIFY(w1);
}

/* ==== Pure-integer 64-bit Lehmer 2D Antipa Half-GCD ====
 * Operates exclusively on uint32_t / uint64_t (zero floating-point instructions). */

static int p521_hgcd_bitlen(const uint32_t *a, int n) {
    int i;
    for (i = n - 1; i >= 0; i--) {
        if (a[i] != 0) {
            uint32_t v = a[i];
            int b = 0;
            while (v != 0) {
                v >>= 1;
                b++;
            }
            return i * 32 + b;
        }
    }
    return 0;
}

static uint64_t p521_hgcd_rshift64(const uint32_t *a, int n, int shift) {
    int w = shift >> 5;
    int b = shift & 31;
    uint64_t lo = (w < n) ? (uint64_t)a[w] : 0;
    uint64_t mid = (w + 1 < n) ? (uint64_t)a[w + 1] : 0;
    uint64_t hi = (w + 2 < n) ? (uint64_t)a[w + 2] : 0;
    uint64_t res = (lo >> b) | (mid << (32 - b));
    if (b != 0) {
        res |= (hi << (64 - b));
    }
    return res;
}

static int p521_hgcd_cmp(const uint32_t *a, const uint32_t *b, int n) {
    int i;
    for (i = n - 1; i >= 0; i--) {
        if (a[i] != b[i]) return (a[i] > b[i]) ? 1 : -1;
    }
    return 0;
}

/* Compute out = a - (b << s), returns 1 if underflow (should never happen when called properly). */
static void p521_hgcd_sub_shl(uint32_t *a, const uint32_t *b, int n, int s) {
    int ws = s >> 5;
    int bs = s & 31;
    uint64_t borrow = 0;
    int i;
    for (i = ws; i < n; i++) {
        uint64_t bval = ((uint64_t)b[i - ws]) << bs;
        if (bs != 0 && i > ws) {
            bval |= ((uint64_t)b[i - ws - 1]) >> (32 - bs);
        }
        bval &= 0xffffffffULL;
        {
            uint64_t ai = a[i];
            uint64_t sub = ai - bval - borrow;
            a[i] = (uint32_t)sub;
            borrow = (sub >> 63) & 1ULL;
        }
    }
    VERIFY_CHECK(borrow == 0);
}

static void p521_hgcd_add_shl(uint32_t *a, const uint32_t *b, int n, int s) {
    int ws = s >> 5;
    int bs = s & 31;
    uint64_t carry = 0;
    int i;
    for (i = ws; i < n; i++) {
        uint64_t bval = ((uint64_t)b[i - ws]) << bs;
        if (bs != 0 && i > ws) {
            bval |= ((uint64_t)b[i - ws - 1]) >> (32 - bs);
        }
        bval &= 0xffffffffULL;
        {
            uint64_t sum = (uint64_t)a[i] + bval + carry;
            a[i] = (uint32_t)sum;
            carry = sum >> 32;
        }
    }
    VERIFY_CHECK(carry == 0);
}

/* Compare a against (b << s). Returns >= 0 iff a >= (b << s). */
static int p521_hgcd_cmp_shl(const uint32_t *a, const uint32_t *b, int n, int s) {
    int ws = s >> 5;
    int bs = s & 31;
    int i;
    for (i = n - 1; i >= 0; i--) {
        uint32_t bv = 0;
        if (i >= ws) {
            bv = (uint32_t)(((uint64_t)b[i - ws]) << bs);
            if (bs != 0 && i > ws) {
                bv |= (uint32_t)(((uint64_t)b[i - ws - 1]) >> (32 - bs));
            }
        }
        if (a[i] != bv) return (a[i] > bv) ? 1 : -1;
    }
    return 0;
}

/* Compute out = u*x - v*y (guaranteed >= 0; u, v < 2^30). */
static void p521_hgcd_lincomb_sub(uint32_t *out, const uint32_t *x, uint64_t u, const uint32_t *y, uint64_t v, int n) {
    int64_t carry = 0;
    int i;
    for (i = 0; i < n; i++) {
        /* |u*x[i] - v*y[i]| < 2^62; carry fits easily in int64_t. */
        int64_t prod = (int64_t)(u * (uint64_t)x[i]) - (int64_t)(v * (uint64_t)y[i]) + carry;
        out[i] = (uint32_t)((uint64_t)prod & 0xffffffffULL);
        carry = (prod - (int64_t)out[i]) / ((int64_t)1 << 32);
    }
    VERIFY_CHECK(carry == 0);
}

/* Compute out = u*x + v*y (u, v < 2^30). */
static void p521_hgcd_lincomb_add(uint32_t *out, const uint32_t *x, uint64_t u, const uint32_t *y, uint64_t v, int n) {
    uint64_t carry = 0;
    int i;
    for (i = 0; i < n; i++) {
        uint64_t prod = u * (uint64_t)x[i] + v * (uint64_t)y[i] + carry;
        out[i] = (uint32_t)(prod & 0xffffffffULL);
        carry = prod >> 32;
    }
    VERIFY_CHECK(carry == 0);
}

static void p521_u32_to_scalar(p521_scalar *r, const uint32_t *a, int n) {
    int i;
    for (i = 0; i < 9; i++) r->d[i] = 0;
    for (i = 0; i < n && i < 17; i++) {
        r->d[i >> 1] |= ((uint64_t)a[i]) << ((i & 1) ? 32 : 0);
    }
}

static int p521_scalar_half_gcd(p521_scalar *u, int *u_neg, p521_scalar *v, const p521_scalar *e) {
    uint32_t a[17], b[17], na[17], nb[17];
    uint32_t ta[9], tb[9], nta[9], ntb[9];
    int sign_b = 0; /* invariant: b == (-1)^sign_b * tb * e (mod n) */
    int i, iter;
    p521_scalar lhs, rhs;

    P521_SCALAR_VERIFY(e);
    if (p521_scalar_is_zero(e)) {
        return 0;
    }

    for (i = 0; i < 8; i++) {
        a[2 * i] = (uint32_t)(p521_sc_n[i] & 0xffffffffULL);
        a[2 * i + 1] = (uint32_t)(p521_sc_n[i] >> 32);
        b[2 * i] = (uint32_t)(e->d[i] & 0xffffffffULL);
        b[2 * i + 1] = (uint32_t)(e->d[i] >> 32);
    }
    a[16] = (uint32_t)p521_sc_n[8];
    b[16] = (uint32_t)e->d[8];

    memset(ta, 0, sizeof(ta));
    memset(tb, 0, sizeof(tb));
    tb[0] = 1;

    /* Loop until bitlen(b) <= 261 (i.e. b < 2^261). */
    for (iter = 0; iter < 600; iter++) {
        int ba, bb, shift, steps = 0, even = 0;
        uint64_t x, y, u00 = 1, u01 = 0, u10 = 0, u11 = 1;

        bb = p521_hgcd_bitlen(b, 17);
        if (bb <= 261) {
            break;
        }
        ba = p521_hgcd_bitlen(a, 17);
        VERIFY_CHECK(ba >= bb);

        /* Choose shift >= 261 so ah, bh fit in <= 61 bits and every committed
         * Lehmer step operates on numbers >= 2^261. */
        shift = (ba > 322) ? (ba - 61) : 261;
        x = p521_hgcd_rshift64(a, 17, shift);
        y = p521_hgcd_rshift64(b, 17, shift);

        while (1) {
            uint64_t q_lo, q_hi, nu00, nu01, nx;
            if (even == 0) {
                if (y <= u10 || x < u01) break;
                q_lo = (x - u01) / (y + u11);
                q_hi = (x + u00) / (y - u10);
            } else {
                if (y <= u11 || x < u00) break;
                q_lo = (x - u00) / (y + u10);
                q_hi = (x + u01) / (y - u11);
            }
            if (q_lo == 0 || q_lo != q_hi || q_lo >= (1ULL << 30)) break;
            nu00 = u00 + q_lo * u10;
            nu01 = u01 + q_lo * u11;
            if (nu00 >= (1ULL << 30) || nu01 >= (1ULL << 30)) break;
            nx = x - q_lo * y;
            if (even == 0 && nx < nu01) break;
            if (even == 1 && nx < nu00) break;

            u00 = u10; u01 = u11;
            u10 = nu00; u11 = nu01;
            x = y; y = nx;
            even ^= 1;
            steps++;
            /* Stop immediately if new y could already be < 2^261 (guarantees a_prev >= 2^261). */
            if (even == 0 && y <= u10) break;
            if (even == 1 && y <= u11) break;
        }

        if (steps > 0) {
            if (even == 0) {
                p521_hgcd_lincomb_sub(na, a, u00, b, u01, 17);
                p521_hgcd_lincomb_sub(nb, b, u11, a, u10, 17);
            } else {
                p521_hgcd_lincomb_sub(na, b, u01, a, u00, 17);
                p521_hgcd_lincomb_sub(nb, a, u10, b, u11, 17);
            }
            p521_hgcd_lincomb_add(nta, ta, u00, tb, u01, 9);
            p521_hgcd_lincomb_add(ntb, ta, u10, tb, u11, 9);
            memcpy(a, na, sizeof(a));
            memcpy(b, nb, sizeof(b));
            memcpy(ta, nta, sizeof(ta));
            memcpy(tb, ntb, sizeof(tb));
            sign_b ^= even;
        } else {
            /* Single exact Euclid step via binary shift-subtract. */
            while (p521_hgcd_cmp(a, b, 17) >= 0) {
                int s = p521_hgcd_bitlen(a, 17) - bb;
                if (s > 0 && p521_hgcd_cmp_shl(a, b, 17, s) < 0) {
                    s--;
                }
                p521_hgcd_sub_shl(a, b, 17, s);
                p521_hgcd_add_shl(ta, tb, 9, s);
            }
            /* Swap (a, b) and (ta, tb), flip sign_b. */
            memcpy(na, a, sizeof(a));
            memcpy(a, b, sizeof(a));
            memcpy(b, na, sizeof(b));
            memcpy(nta, ta, sizeof(ta));
            memcpy(ta, tb, sizeof(ta));
            memcpy(tb, nta, sizeof(tb));
            sign_b ^= 1;
        }
    }

    /* Check strict half-width bounds: 0 < v < 2^261 and 0 <= u < 2^261.
     * Compute into local temporaries first so aliasing u/v with e cannot corrupt the post-check. */
    {
        p521_scalar u_cand, v_cand;
        if (p521_hgcd_bitlen(b, 17) > 261 || p521_hgcd_bitlen(tb, 9) > 261) {
            return 0;
        }
        p521_u32_to_scalar(&u_cand, b, 9);
        p521_u32_to_scalar(&v_cand, tb, 9);
        if (p521_scalar_is_zero(&v_cand)) {
            return 0;
        }
        /* Exact runtime algebraic post-check: v * e == (sign_b ? -u : +u) (mod n). */
        p521_scalar_mul(&lhs, &v_cand, e);
        rhs = u_cand;
        if (sign_b) {
            p521_scalar_negate(&rhs, &rhs);
        }
        if (!p521_scalar_eq(&lhs, &rhs)) {
            return 0;
        }
        *u = u_cand;
        *v = v_cand;
        *u_neg = sign_b;
    }
    return 1;
}

#endif /* !defined(EXHAUSTIVE_TEST_ORDER) */

#endif /* P521_SCALAR_IMPL_H */
