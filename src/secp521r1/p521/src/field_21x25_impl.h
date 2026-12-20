/***********************************************************************
 * Copyright (c) 2013, 2014 Pieter Wuille                              *
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 ***********************************************************************/

#ifndef P521_FIELD_REPR_IMPL_H
#define P521_FIELD_REPR_IMPL_H

#include "checkmem.h"
#include "util.h"
#include "field.h"
#include "modinv32_impl.h"
#include "curves/secp521r1_field_mul.h"

#ifdef VERIFY
static void p521_fe_impl_verify(const p521_fe *a) {
    const uint32_t *d = a->n;
    uint32_t m = (uint32_t)(a->normalized ? 1 : 2 * a->magnitude);
    int i;
    for (i = 0; i < 20; i++) {
        VERIFY_CHECK(d[i] <= P521_FE_M * m);
    }
    VERIFY_CHECK(d[20] <= P521_FE_TOPM * m);
    if (a->normalized) {
        uint32_t all = P521_FE_M;
        for (i = 0; i < 20; i++) all &= d[i];
        VERIFY_CHECK(!((all == P521_FE_M) && (d[20] == P521_FE_TOPM)));
    }
}
#endif

static void p521_fe_impl_get_bounds(p521_fe *r, int m) {
    int i;
    for (i = 0; i < 20; i++) {
        r->n[i] = P521_FE_M * (uint32_t)(2 * m);
    }
    r->n[20] = P521_FE_TOPM * (uint32_t)(2 * m);
}

static void p521_fe_impl_normalize(p521_fe *r) {
    uint32_t t[21], m, x;
    int i;
    for (i = 0; i < 21; i++) t[i] = r->n[i];

    x = t[20] >> 21; t[20] &= P521_FE_TOPM;
    t[0] += x;
    m = P521_FE_M;
    for (i = 0; i < 20; i++) {
        t[i + 1] += t[i] >> 25;
        t[i] &= P521_FE_M;
        m &= t[i];
    }

    VERIFY_CHECK((t[20] >> 22) == 0);
    x = (t[20] >> 21) | (uint32_t)((int)(t[20] == P521_FE_TOPM) & (int)(m == P521_FE_M));

    t[0] += x;
    for (i = 0; i < 20; i++) {
        t[i + 1] += t[i] >> 25;
        t[i] &= P521_FE_M;
    }
    VERIFY_CHECK((t[20] >> 21) == x);
    t[20] &= P521_FE_TOPM;

    for (i = 0; i < 21; i++) r->n[i] = t[i];
    secp256k1_memclear_explicit(t, sizeof(t));
}

static void p521_fe_impl_normalize_weak(p521_fe *r) {
    uint32_t t[21], x;
    int i;
    for (i = 0; i < 21; i++) t[i] = r->n[i];
    x = t[20] >> 21; t[20] &= P521_FE_TOPM;
    t[0] += x;
    for (i = 0; i < 20; i++) {
        t[i + 1] += t[i] >> 25;
        t[i] &= P521_FE_M;
    }
    for (i = 0; i < 21; i++) r->n[i] = t[i];
    secp256k1_memclear_explicit(t, sizeof(t));
}

static void p521_fe_impl_normalize_var(p521_fe *r) {
    uint32_t t[21], m, x;
    int i;
    for (i = 0; i < 21; i++) t[i] = r->n[i];

    x = t[20] >> 21; t[20] &= P521_FE_TOPM;
    t[0] += x;
    m = P521_FE_M;
    for (i = 0; i < 20; i++) {
        t[i + 1] += t[i] >> 25;
        t[i] &= P521_FE_M;
        m &= t[i];
    }
    VERIFY_CHECK((t[20] >> 22) == 0);
    if ((t[20] >> 21) != 0 || ((t[20] == P521_FE_TOPM) && (m == P521_FE_M))) {
        t[0] += 1;
        for (i = 0; i < 20; i++) {
            t[i + 1] += t[i] >> 25;
            t[i] &= P521_FE_M;
        }
        VERIFY_CHECK((t[20] >> 21) == 1);
        t[20] &= P521_FE_TOPM;
    }
    for (i = 0; i < 21; i++) r->n[i] = t[i];
    secp256k1_memclear_explicit(t, sizeof(t));
}

static int p521_fe_impl_normalizes_to_zero(const p521_fe *r) {
    uint32_t t[21], z0 = 0, z1 = P521_FE_M, x;
    int i;
    for (i = 0; i < 21; i++) t[i] = r->n[i];
    x = t[20] >> 21; t[20] &= P521_FE_TOPM;
    t[0] += x;
    for (i = 0; i < 20; i++) {
        t[i + 1] += t[i] >> 25;
        t[i] &= P521_FE_M;
        z0 |= t[i];
        z1 &= t[i];
    }
    {
        int ret;
        z0 |= t[20];
        ret = (int)(z0 == 0) | ((int)(z1 == P521_FE_M) & (int)(t[20] == P521_FE_TOPM));
        secp256k1_memclear_explicit(t, sizeof(t));
        return ret;
    }
}

static int p521_fe_impl_normalizes_to_zero_var(const p521_fe *r) {
    return p521_fe_impl_normalizes_to_zero(r);
}

SECP256K1_INLINE static void p521_fe_impl_set_int(p521_fe *r, int a) {
    int i;
    r->n[0] = (uint32_t)a;
    for (i = 1; i < 21; i++) r->n[i] = 0;
}

SECP256K1_INLINE static void p521_fe_impl_add_int(p521_fe *r, int a) {
    r->n[0] += (uint32_t)a;
}

SECP256K1_INLINE static int p521_fe_impl_is_zero(const p521_fe *a) {
    uint32_t acc = 0;
    int i;
    for (i = 0; i < 21; i++) acc |= a->n[i];
    return acc == 0;
}

SECP256K1_INLINE static int p521_fe_impl_is_odd(const p521_fe *a) {
    return (int)(a->n[0] & 1);
}

static int p521_fe_impl_cmp_var(const p521_fe *a, const p521_fe *b) {
    int i;
    for (i = 20; i >= 0; i--) {
        if (a->n[i] > b->n[i]) return 1;
        if (a->n[i] < b->n[i]) return -1;
    }
    return 0;
}

static void p521_fe32_unpack_bytes(uint32_t *d, const unsigned char *a) {
    uint64_t acc = 0;
    int bits = 0, byte_idx = 65, i;
    for (i = 0; i < 20; i++) {
        while (bits < 25) {
            acc |= ((uint64_t)a[byte_idx--]) << bits;
            bits += 8;
        }
        d[i] = (uint32_t)(acc & P521_FE_M);
        acc >>= 25;
        bits -= 25;
    }
    while (byte_idx >= 0) {
        acc |= ((uint64_t)a[byte_idx--]) << bits;
        bits += 8;
    }
    d[20] = (uint32_t)(acc & P521_FE_TOPM);
}

static void p521_fe_impl_set_bytes_mod(p521_fe *r, const unsigned char *a) {
    uint32_t hi = (uint32_t)(a[0] >> 1);
    p521_fe32_unpack_bytes(r->n, a);
    r->n[0] += hi;
}

static int p521_fe_impl_set_bytes_limit(p521_fe *r, const unsigned char *a) {
    uint32_t all = P521_FE_M;
    int i, overflow;
    p521_fe32_unpack_bytes(r->n, a);
    for (i = 0; i < 20; i++) all &= r->n[i];
    overflow = (int)((a[0] >> 1) != 0) | ((int)(all == P521_FE_M) & (int)(r->n[20] == P521_FE_TOPM));
    return !overflow;
}

static void p521_fe_impl_get_bytes(unsigned char *r, const p521_fe *a) {
    uint64_t acc = 0;
    int bits = 0, byte_idx = 65, i;
    for (i = 0; i < 20; i++) {
        acc |= ((uint64_t)a->n[i]) << bits;
        bits += 25;
        while (bits >= 8) {
            r[byte_idx--] = (unsigned char)(acc & 0xffU);
            acc >>= 8;
            bits -= 8;
        }
    }
    acc |= ((uint64_t)a->n[20]) << bits;
    while (byte_idx >= 0) {
        r[byte_idx--] = (unsigned char)(acc & 0xffU);
        acc >>= 8;
    }
}

SECP256K1_INLINE static void p521_fe_impl_negate_unchecked(p521_fe *r, const p521_fe *a, int m) {
    uint32_t k = (uint32_t)(2 * (m + 1));
    uint32_t c = P521_FE_M * k;
    int i;
    for (i = 0; i < 20; i++) r->n[i] = c - a->n[i];
    r->n[20] = P521_FE_TOPM * k - a->n[20];
}

SECP256K1_INLINE static void p521_fe_impl_sub_unchecked(p521_fe *r, const p521_fe *a, const p521_fe *b, int m) {
    uint32_t k = (uint32_t)(2 * (m + 1));
    uint32_t c = P521_FE_M * k;
    int i;
    for (i = 0; i < 20; i++) r->n[i] = a->n[i] + c - b->n[i];
    r->n[20] = a->n[20] + P521_FE_TOPM * k - b->n[20];
}

SECP256K1_INLINE static void p521_fe_impl_sub2_unchecked(p521_fe *r, const p521_fe *a, const p521_fe *b, int m) {
    uint32_t k = (uint32_t)(2 * (2 * m + 1));
    uint32_t c = P521_FE_M * k;
    int i;
    for (i = 0; i < 20; i++) r->n[i] = a->n[i] + c - (b->n[i] << 1);
    r->n[20] = a->n[20] + P521_FE_TOPM * k - (b->n[20] << 1);
}

SECP256K1_INLINE static void p521_fe_impl_mul_int_unchecked(p521_fe *r, int a) {
    uint32_t f = (uint32_t)a;
    int i;
    for (i = 0; i < 21; i++) r->n[i] *= f;
}

SECP256K1_INLINE static void p521_fe_impl_add(p521_fe *r, const p521_fe *a) {
    int i;
    for (i = 0; i < 21; i++) r->n[i] += a->n[i];
}

SECP256K1_INLINE static void p521_fe_impl_mul(p521_fe *r, const p521_fe *a, const p521_fe * SECP256K1_RESTRICT b) {
    p521_fe_mul_inner(r->n, a->n, b->n);
}

SECP256K1_INLINE static void p521_fe_impl_sqr(p521_fe *r, const p521_fe *a) {
    p521_fe_sqr_inner(r->n, a->n);
}

static SECP256K1_INLINE void p521_fe_impl_cmov(p521_fe *r, const p521_fe *a, int flag) {
    uint32_t mask0, mask1;
    volatile int vflag = flag;
    int i;
    SECP256K1_CHECKMEM_CHECK_VERIFY(r->n, sizeof(r->n));
    mask0 = (uint32_t)vflag + ~((uint32_t)0);
    mask1 = ~mask0;
    for (i = 0; i < 21; i++) {
        r->n[i] = (r->n[i] & mask0) | (a->n[i] & mask1);
    }
}

static void p521_fe_impl_to_storage(p521_fe_storage *r, const p521_fe *a) {
    uint64_t acc = 0;
    int bits = 0, w = 0, i;
    for (i = 0; i < 20; i++) {
        acc |= ((uint64_t)a->n[i]) << bits;
        bits += 25;
        if (bits >= 32) {
            r->n[w++] = (uint32_t)acc;
            acc >>= 32;
            bits -= 32;
        }
    }
    acc |= ((uint64_t)a->n[20]) << bits;
    bits += 21;
    while (w < 17) {
        r->n[w++] = (uint32_t)acc;
        acc >>= 32;
    }
}

static void p521_fe_impl_from_storage(p521_fe *r, const p521_fe_storage *a) {
    uint64_t acc = 0;
    int bits = 0, w = 0, i;
    for (i = 0; i < 20; i++) {
        if (bits < 25) {
            acc |= ((uint64_t)a->n[w++]) << bits;
            bits += 32;
        }
        r->n[i] = (uint32_t)(acc & P521_FE_M);
        acc >>= 25;
        bits -= 25;
    }
    if (w < 17) {
        acc |= ((uint64_t)a->n[w++]) << bits;
    }
    r->n[20] = (uint32_t)(acc & P521_FE_TOPM);
}

static SECP256K1_INLINE void p521_fe_storage_cmov(p521_fe_storage *r, const p521_fe_storage *a, int flag) {
    uint32_t mask0, mask1;
    volatile int vflag = flag;
    int i;
    VERIFY_CHECK(flag == 0 || flag == 1);
    SECP256K1_CHECKMEM_CHECK_VERIFY(r->n, sizeof(r->n));
    mask0 = (uint32_t)vflag + ~((uint32_t)0);
    mask1 = ~mask0;
    for (i = 0; i < 17; i++) {
        r->n[i] = (r->n[i] & mask0) | (a->n[i] & mask1);
    }
}

static void p521_fe_to_signed30(p521_modinv32_signed30 *r, const p521_fe *a) {
    const uint64_t M30 = 0x3fffffffULL;
    uint64_t acc = 0;
    int bits = 0, out = 0, i;
    for (i = 0; i < 20; i++) {
        acc |= ((uint64_t)a->n[i]) << bits;
        bits += 25;
        while (bits >= 30) {
            r->v[out++] = (int32_t)(acc & M30);
            acc >>= 30;
            bits -= 30;
        }
    }
    acc |= ((uint64_t)a->n[20]) << bits;
    while (out < 18) {
        r->v[out++] = (int32_t)(acc & M30);
        acc >>= 30;
    }
}

static void p521_fe_from_signed30(p521_fe *r, const p521_modinv32_signed30 *a) {
    uint64_t acc = 0;
    int bits = 0, in = 0, i;
    for (i = 0; i < 20; i++) {
        if (bits < 25) {
            acc |= ((uint64_t)(uint32_t)a->v[in++]) << bits;
            bits += 30;
        }
        r->n[i] = (uint32_t)(acc & P521_FE_M);
        acc >>= 25;
        bits -= 25;
    }
    while (in < 18) {
        acc |= ((uint64_t)(uint32_t)a->v[in++]) << bits;
        bits += 30;
    }
    r->n[20] = (uint32_t)(acc & P521_FE_TOPM);
}

static const p521_modinv32_modinfo p521_const_modinfo_fe = {
    {P521_MODINV32_P},
    P521_MODINV32_P_INV30
};

static void p521_fe_impl_inv(p521_fe *r, const p521_fe *x) {
    p521_fe tmp = *x;
    p521_modinv32_signed30 s;
    p521_fe_normalize(&tmp);
    p521_fe_to_signed30(&s, &tmp);
    p521_modinv32(&s, &p521_const_modinfo_fe);
    p521_fe_from_signed30(r, &s);
    secp256k1_memclear_explicit(&s, sizeof(s));
    secp256k1_memclear_explicit(&tmp, sizeof(tmp));
}

static void p521_fe_impl_inv_var(p521_fe *r, const p521_fe *x) {
    p521_fe tmp = *x;
    p521_modinv32_signed30 s;
    p521_fe_normalize_var(&tmp);
    p521_fe_to_signed30(&s, &tmp);
    p521_modinv32_var(&s, &p521_const_modinfo_fe);
    p521_fe_from_signed30(r, &s);
}

static int p521_fe_impl_is_square_var(const p521_fe *x) {
    p521_fe tmp = *x;
    p521_modinv32_signed30 s;
    int ret;
    p521_fe_normalize_var(&tmp);
    if (p521_fe_is_zero(&tmp)) {
        return 1;
    }
    p521_fe_to_signed30(&s, &tmp);
    ret = p521_jacobi32_maybe_var(&s, &p521_const_modinfo_fe);
    if (ret == 0) {
        p521_fe dummy;
        return p521_fe_sqrt(&dummy, &tmp);
    }
    return ret == 1;
}

static void p521_fe_impl_half(p521_fe *r) {
    uint32_t t[21];
    uint32_t mask = -(r->n[0] & 1);
    uint32_t one = P521_FE_M & mask;
    int i;
    for (i = 0; i < 20; i++) t[i] = r->n[i] + one;
    t[20] = r->n[20] + (P521_FE_TOPM & mask);
    VERIFY_CHECK((t[0] & 1) == 0);
    for (i = 0; i < 20; i++) {
        r->n[i] = (t[i] >> 1) + ((t[i + 1] & 1) << 24);
    }
    r->n[20] = t[20] >> 1;
    secp256k1_memclear_explicit(t, sizeof(t));
}

#endif /* P521_FIELD_REPR_IMPL_H */
