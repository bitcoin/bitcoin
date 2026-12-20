/***********************************************************************
 * Copyright (c) 2013, 2014 Pieter Wuille                              *
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 ***********************************************************************/

#ifndef P521_FIELD_IMPL_H
#define P521_FIELD_IMPL_H

#include "field.h"
#include "util.h"

#if defined(SECP256K1_WIDEMUL_INT128)
#include "field_9x58_impl.h"
#elif defined(SECP256K1_WIDEMUL_INT64)
#include "field_21x25_impl.h"
#else
#error "Please select wide multiplication implementation"
#endif

SECP256K1_INLINE static void p521_fe_clear(p521_fe *a) {
    secp256k1_memclear_explicit(a, sizeof(p521_fe));
}

SECP256K1_INLINE static int p521_fe_equal(const p521_fe *a, const p521_fe *b) {
    p521_fe na;
    P521_FE_VERIFY(a);
    P521_FE_VERIFY(b);
    P521_FE_VERIFY_MAGNITUDE(a, 1);
    P521_FE_VERIFY_MAGNITUDE(b, 30);

    p521_fe_negate(&na, a, 1);
    p521_fe_add(&na, b);
    return p521_fe_normalizes_to_zero(&na);
}

static int p521_fe_sqrt(p521_fe * SECP256K1_RESTRICT r, const p521_fe * SECP256K1_RESTRICT a) {
    /* Since p = 2^521 - 1 == 3 (mod 4), (p + 1) / 4 = 2^519.
     * Thus a^((p + 1) / 4) = a^(2^519) requires exactly 519 squarings
     * and zero field multiplications.
     * If a is a quadratic residue, r^2 == a; otherwise r^2 == -a. */
    p521_fe t1;
    int i, ret;

    VERIFY_CHECK(r != a);
    P521_FE_VERIFY(a);
    P521_FE_VERIFY_MAGNITUDE(a, 8);

    p521_fe_sqr(r, a);
    for (i = 1; i < 519; i++) {
        p521_fe_sqr(r, r);
    }

    p521_fe_sqr(&t1, r);
    ret = p521_fe_equal(&t1, a);

#ifdef VERIFY
    if (!ret) {
        p521_fe_negate(&t1, &t1, 1);
        p521_fe_normalize_var(&t1);
        VERIFY_CHECK(p521_fe_equal(&t1, a));
    }
#endif
    return ret;
}

#ifndef VERIFY
static void p521_fe_verify(const p521_fe *a) { (void)a; }
static void p521_fe_verify_magnitude(const p521_fe *a, int m) { (void)a; (void)m; }
#else
static void p521_fe_impl_verify(const p521_fe *a);
static void p521_fe_verify(const p521_fe *a) {
    P521_FE_VERIFY_MAGNITUDE(a, 32);
    VERIFY_CHECK((a->normalized == 0) || (a->normalized == 1));
    if (a->normalized) P521_FE_VERIFY_MAGNITUDE(a, 1);
    p521_fe_impl_verify(a);
}

static void p521_fe_verify_magnitude(const p521_fe *a, int m) {
    VERIFY_CHECK(m >= 0);
    VERIFY_CHECK(m <= 32);
    VERIFY_CHECK(a->magnitude >= 0);
    VERIFY_CHECK(a->magnitude <= m);
}

static void p521_fe_impl_normalize(p521_fe *r);
SECP256K1_INLINE static void p521_fe_normalize(p521_fe *r) {
    P521_FE_VERIFY(r);
    p521_fe_impl_normalize(r);
    r->magnitude = 1;
    r->normalized = 1;
    P521_FE_VERIFY(r);
}

static void p521_fe_impl_normalize_weak(p521_fe *r);
SECP256K1_INLINE static void p521_fe_normalize_weak(p521_fe *r) {
    P521_FE_VERIFY(r);
    p521_fe_impl_normalize_weak(r);
    r->magnitude = 1;
    P521_FE_VERIFY(r);
}

static void p521_fe_impl_normalize_var(p521_fe *r);
SECP256K1_INLINE static void p521_fe_normalize_var(p521_fe *r) {
    P521_FE_VERIFY(r);
    p521_fe_impl_normalize_var(r);
    r->magnitude = 1;
    r->normalized = 1;
    P521_FE_VERIFY(r);
}

static int p521_fe_impl_normalizes_to_zero(const p521_fe *r);
SECP256K1_INLINE static int p521_fe_normalizes_to_zero(const p521_fe *r) {
    P521_FE_VERIFY(r);
    return p521_fe_impl_normalizes_to_zero(r);
}

static int p521_fe_impl_normalizes_to_zero_var(const p521_fe *r);
SECP256K1_INLINE static int p521_fe_normalizes_to_zero_var(const p521_fe *r) {
    P521_FE_VERIFY(r);
    return p521_fe_impl_normalizes_to_zero_var(r);
}

static void p521_fe_impl_set_int(p521_fe *r, int a);
SECP256K1_INLINE static void p521_fe_set_int_unchecked(p521_fe *r, int a) {
    VERIFY_CHECK(0 <= a && a <= 0x7FFF);
    p521_fe_impl_set_int(r, a);
    r->magnitude = (a != 0);
    r->normalized = 1;
    P521_FE_VERIFY(r);
}

static void p521_fe_impl_add_int(p521_fe *r, int a);
SECP256K1_INLINE static void p521_fe_add_int(p521_fe *r, int a) {
    VERIFY_CHECK(0 <= a && a <= 0x7FFF);
    P521_FE_VERIFY(r);
    VERIFY_CHECK(r->magnitude + 1 <= 32);
    p521_fe_impl_add_int(r, a);
    r->magnitude += 1;
    r->normalized = 0;
    P521_FE_VERIFY(r);
}

static int p521_fe_impl_is_zero(const p521_fe *a);
SECP256K1_INLINE static int p521_fe_is_zero(const p521_fe *a) {
    P521_FE_VERIFY(a);
    VERIFY_CHECK(a->normalized);
    return p521_fe_impl_is_zero(a);
}

static int p521_fe_impl_is_odd(const p521_fe *a);
SECP256K1_INLINE static int p521_fe_is_odd(const p521_fe *a) {
    P521_FE_VERIFY(a);
    VERIFY_CHECK(a->normalized);
    return p521_fe_impl_is_odd(a);
}

static int p521_fe_impl_cmp_var(const p521_fe *a, const p521_fe *b);
SECP256K1_INLINE static int p521_fe_cmp_var(const p521_fe *a, const p521_fe *b) {
    P521_FE_VERIFY(a);
    P521_FE_VERIFY(b);
    VERIFY_CHECK(a->normalized);
    VERIFY_CHECK(b->normalized);
    return p521_fe_impl_cmp_var(a, b);
}

static void p521_fe_impl_set_bytes_mod(p521_fe *r, const unsigned char *a);
SECP256K1_INLINE static void p521_fe_set_bytes_mod(p521_fe *r, const unsigned char *a) {
    p521_fe_impl_set_bytes_mod(r, a);
    r->magnitude = 1;
    r->normalized = 0;
    P521_FE_VERIFY(r);
}

static int p521_fe_impl_set_bytes_limit(p521_fe *r, const unsigned char *a);
SECP256K1_INLINE static int p521_fe_set_bytes_limit(p521_fe *r, const unsigned char *a) {
    if (p521_fe_impl_set_bytes_limit(r, a)) {
        r->magnitude = 1;
        r->normalized = 1;
        P521_FE_VERIFY(r);
        return 1;
    } else {
        /* Intentionally poison magnitude so VERIFY builds catch use-after-failure. */
        r->magnitude = -1;
        return 0;
    }
}

static void p521_fe_impl_get_bytes(unsigned char *r, const p521_fe *a);
SECP256K1_INLINE static void p521_fe_get_bytes(unsigned char *r, const p521_fe *a) {
    P521_FE_VERIFY(a);
    VERIFY_CHECK(a->normalized);
    p521_fe_impl_get_bytes(r, a);
}

static void p521_fe_impl_negate_unchecked(p521_fe *r, const p521_fe *a, int m);
SECP256K1_INLINE static void p521_fe_negate_unchecked(p521_fe *r, const p521_fe *a, int m) {
    P521_FE_VERIFY(a);
    VERIFY_CHECK(m >= 0 && m <= 31);
    P521_FE_VERIFY_MAGNITUDE(a, m);
    p521_fe_impl_negate_unchecked(r, a, m);
    r->magnitude = m + 1;
    r->normalized = 0;
    P521_FE_VERIFY(r);
}

static void p521_fe_impl_sub_unchecked(p521_fe *r, const p521_fe *a, const p521_fe *b, int m);
SECP256K1_INLINE static void p521_fe_sub_unchecked(p521_fe *r, const p521_fe *a, const p521_fe *b, int m) {
    P521_FE_VERIFY(a);
    P521_FE_VERIFY(b);
    VERIFY_CHECK(m >= 0 && m <= 31);
    P521_FE_VERIFY_MAGNITUDE(b, m);
    VERIFY_CHECK(a->magnitude + m + 1 <= 32);
    p521_fe_impl_sub_unchecked(r, a, b, m);
    r->magnitude = a->magnitude + m + 1;
    r->normalized = 0;
    P521_FE_VERIFY(r);
}

static void p521_fe_impl_sub2_unchecked(p521_fe *r, const p521_fe *a, const p521_fe *b, int m);
SECP256K1_INLINE static void p521_fe_sub2_unchecked(p521_fe *r, const p521_fe *a, const p521_fe *b, int m) {
    P521_FE_VERIFY(a);
    P521_FE_VERIFY(b);
    VERIFY_CHECK(m >= 0 && m <= 15);
    P521_FE_VERIFY_MAGNITUDE(b, m);
    VERIFY_CHECK(a->magnitude + 2 * m + 1 <= 32);
    p521_fe_impl_sub2_unchecked(r, a, b, m);
    r->magnitude = a->magnitude + 2 * m + 1;
    r->normalized = 0;
    P521_FE_VERIFY(r);
}

static void p521_fe_impl_mul_int_unchecked(p521_fe *r, int a);
SECP256K1_INLINE static void p521_fe_mul_int_unchecked(p521_fe *r, int a) {
    P521_FE_VERIFY(r);
    VERIFY_CHECK(a >= 0 && a <= 32);
    VERIFY_CHECK(a * r->magnitude <= 32);
    p521_fe_impl_mul_int_unchecked(r, a);
    r->magnitude *= a;
    r->normalized = 0;
    P521_FE_VERIFY(r);
}

static void p521_fe_impl_add(p521_fe *r, const p521_fe *a);
SECP256K1_INLINE static void p521_fe_add(p521_fe *r, const p521_fe *a) {
    P521_FE_VERIFY(r);
    P521_FE_VERIFY(a);
    VERIFY_CHECK(r->magnitude + a->magnitude <= 32);
    p521_fe_impl_add(r, a);
    r->magnitude += a->magnitude;
    r->normalized = 0;
    P521_FE_VERIFY(r);
}

static void p521_fe_impl_mul(p521_fe *r, const p521_fe *a, const p521_fe * SECP256K1_RESTRICT b);
SECP256K1_INLINE static void p521_fe_mul(p521_fe *r, const p521_fe *a, const p521_fe * SECP256K1_RESTRICT b) {
    P521_FE_VERIFY(a);
    P521_FE_VERIFY(b);
    P521_FE_VERIFY_MAGNITUDE(a, 8);
    P521_FE_VERIFY_MAGNITUDE(b, 8);
    VERIFY_CHECK(r != b);
    VERIFY_CHECK(a != b);
    p521_fe_impl_mul(r, a, b);
    r->magnitude = 1;
    r->normalized = 0;
    P521_FE_VERIFY(r);
}

static void p521_fe_impl_sqr(p521_fe *r, const p521_fe *a);
SECP256K1_INLINE static void p521_fe_sqr(p521_fe *r, const p521_fe *a) {
    P521_FE_VERIFY(a);
    P521_FE_VERIFY_MAGNITUDE(a, 8);
    p521_fe_impl_sqr(r, a);
    r->magnitude = 1;
    r->normalized = 0;
    P521_FE_VERIFY(r);
}

static void p521_fe_impl_cmov(p521_fe *r, const p521_fe *a, int flag);
SECP256K1_INLINE static void p521_fe_cmov(p521_fe *r, const p521_fe *a, int flag) {
    VERIFY_CHECK(flag == 0 || flag == 1);
    P521_FE_VERIFY(a);
    P521_FE_VERIFY(r);
    p521_fe_impl_cmov(r, a, flag);
    if (a->magnitude > r->magnitude) r->magnitude = a->magnitude;
    if (!a->normalized) r->normalized = 0;
    P521_FE_VERIFY(r);
}

static void p521_fe_impl_to_storage(p521_fe_storage *r, const p521_fe *a);
SECP256K1_INLINE static void p521_fe_to_storage(p521_fe_storage *r, const p521_fe *a) {
    P521_FE_VERIFY(a);
    VERIFY_CHECK(a->normalized);
    p521_fe_impl_to_storage(r, a);
}

static void p521_fe_impl_from_storage(p521_fe *r, const p521_fe_storage *a);
SECP256K1_INLINE static void p521_fe_from_storage(p521_fe *r, const p521_fe_storage *a) {
    p521_fe_impl_from_storage(r, a);
    r->magnitude = 1;
    r->normalized = 1;
    P521_FE_VERIFY(r);
}

static void p521_fe_impl_inv(p521_fe *r, const p521_fe *x);
SECP256K1_INLINE static void p521_fe_inv(p521_fe *r, const p521_fe *x) {
    int input_is_zero = p521_fe_normalizes_to_zero(x);
    P521_FE_VERIFY(x);
    p521_fe_impl_inv(r, x);
    r->magnitude = x->magnitude > 0;
    r->normalized = 1;
    VERIFY_CHECK(p521_fe_normalizes_to_zero(r) == input_is_zero);
    P521_FE_VERIFY(r);
}

static void p521_fe_impl_inv_var(p521_fe *r, const p521_fe *x);
SECP256K1_INLINE static void p521_fe_inv_var(p521_fe *r, const p521_fe *x) {
    int input_is_zero = p521_fe_normalizes_to_zero(x);
    P521_FE_VERIFY(x);
    p521_fe_impl_inv_var(r, x);
    r->magnitude = x->magnitude > 0;
    r->normalized = 1;
    VERIFY_CHECK(p521_fe_normalizes_to_zero(r) == input_is_zero);
    P521_FE_VERIFY(r);
}

static int p521_fe_impl_is_square_var(const p521_fe *x);
SECP256K1_INLINE static int p521_fe_is_square_var(const p521_fe *x) {
    int ret;
    P521_FE_VERIFY(x);
    ret = p521_fe_impl_is_square_var(x);
    VERIFY_CHECK(ret == 0 || ret == 1);
    return ret;
}

static void p521_fe_impl_get_bounds(p521_fe *r, int m);
SECP256K1_INLINE static void p521_fe_get_bounds(p521_fe *r, int m) {
    VERIFY_CHECK(m >= 0);
    VERIFY_CHECK(m <= 32);
    p521_fe_impl_get_bounds(r, m);
    r->magnitude = m;
    r->normalized = (m == 0);
    P521_FE_VERIFY(r);
}

static void p521_fe_impl_half(p521_fe *r);
SECP256K1_INLINE static void p521_fe_half(p521_fe *r) {
    P521_FE_VERIFY(r);
    P521_FE_VERIFY_MAGNITUDE(r, 16);
    p521_fe_impl_half(r);
    r->magnitude = (r->magnitude >> 1) + 1;
    r->normalized = 0;
    P521_FE_VERIFY(r);
}
#endif /* defined(VERIFY) */

#endif /* P521_FIELD_IMPL_H */
