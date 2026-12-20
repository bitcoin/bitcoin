/***********************************************************************
 * Copyright (c) 2015 Andrew Poelstra                                  *
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 ***********************************************************************/

#ifndef P521_SCALAR_REPR_IMPL_H
#define P521_SCALAR_REPR_IMPL_H

#include "util.h"
#include "scalar.h"
#include "curves/p521_exhaustive_groups.h"

#include <string.h>

static const p521_scalar p521_scalar_zero = 0;
static const p521_scalar p521_scalar_one = 1;

static void p521_scalar_verify(const p521_scalar *r) {
    VERIFY_CHECK(*r < EXHAUSTIVE_TEST_ORDER);
    (void)r;
}

SECP256K1_INLINE static int p521_scalar_is_even(const p521_scalar *a) {
    P521_SCALAR_VERIFY(a);
    return !(*a & 1);
}

SECP256K1_INLINE static void p521_scalar_clear(p521_scalar *r) {
    *r = 0;
}

SECP256K1_INLINE static void p521_scalar_set_int(p521_scalar *r, unsigned int v) {
    *r = (p521_scalar)(v % EXHAUSTIVE_TEST_ORDER);
    P521_SCALAR_VERIFY(r);
}

SECP256K1_INLINE static uint32_t p521_scalar_get_bits_limb32(const p521_scalar *a, unsigned int offset, unsigned int count) {
    P521_SCALAR_VERIFY(a);
    VERIFY_CHECK(count >= 1 && count <= 32);
    if (offset >= 32) {
        return 0;
    }
    return ((*a) >> offset) & (0xFFFFFFFFUL >> (32 - count));
}

SECP256K1_INLINE static uint32_t p521_scalar_get_bits_var(const p521_scalar *a, unsigned int offset, unsigned int count) {
    return p521_scalar_get_bits_limb32(a, offset, count);
}

SECP256K1_INLINE static int p521_scalar_check_overflow(const p521_scalar *a) {
    return *a >= EXHAUSTIVE_TEST_ORDER;
}

static int p521_scalar_add(p521_scalar *r, const p521_scalar *a, const p521_scalar *b) {
    uint32_t sum;
    P521_SCALAR_VERIFY(a);
    P521_SCALAR_VERIFY(b);
    sum = *a + *b;
    *r = sum % EXHAUSTIVE_TEST_ORDER;
    P521_SCALAR_VERIFY(r);
    return sum >= EXHAUSTIVE_TEST_ORDER;
}

static void p521_scalar_cadd_bit(p521_scalar *r, unsigned int bit, int flag) {
    P521_SCALAR_VERIFY(r);
    VERIFY_CHECK(flag == 0 || flag == 1);
    if (flag && bit < 32) {
        *r = (*r + (1U << bit)) % EXHAUSTIVE_TEST_ORDER;
    }
    P521_SCALAR_VERIFY(r);
}

static void p521_scalar_set_b66(p521_scalar *r, const unsigned char *b, int *overflow) {
    int i;
    int over = 0;
    uint32_t acc = 0;
    for (i = 0; i < 66; i++) {
        acc = (acc * 256U) + b[i];
        if (acc >= EXHAUSTIVE_TEST_ORDER) {
            over = 1;
            acc %= EXHAUSTIVE_TEST_ORDER;
        }
    }
    *r = acc;
    if (overflow) {
        *overflow = over;
    }
    P521_SCALAR_VERIFY(r);
}

static void p521_scalar_set_b66_wide(p521_scalar *r, const unsigned char *b) {
    p521_scalar_set_b66(r, b, NULL);
}

static int p521_scalar_set_b66_seckey(p521_scalar *r, const unsigned char *bin) {
    int overflow;
    p521_scalar_set_b66(r, bin, &overflow);
    return (int)(!overflow) & (int)(!(*r == 0));
}

static void p521_scalar_set_b64_ecdsa(p521_scalar *r, const unsigned char *b) {
    int i;
    uint32_t acc = 0;
    for (i = 0; i < 64; i++) {
        acc = (acc * 256U + b[i]) % EXHAUSTIVE_TEST_ORDER;
    }
    *r = acc;
    P521_SCALAR_VERIFY(r);
}

static void p521_scalar_get_b66(unsigned char *bin, const p521_scalar *a) {
    P521_SCALAR_VERIFY(a);
    memset(bin, 0, 66);
    bin[62] = (unsigned char)((*a) >> 24);
    bin[63] = (unsigned char)((*a) >> 16);
    bin[64] = (unsigned char)((*a) >> 8);
    bin[65] = (unsigned char)(*a);
}

SECP256K1_INLINE static int p521_scalar_is_zero(const p521_scalar *a) {
    P521_SCALAR_VERIFY(a);
    return *a == 0;
}

static void p521_scalar_negate(p521_scalar *r, const p521_scalar *a) {
    P521_SCALAR_VERIFY(a);
    *r = (*a == 0) ? 0 : (EXHAUSTIVE_TEST_ORDER - *a);
    P521_SCALAR_VERIFY(r);
}

SECP256K1_INLINE static int p521_scalar_is_one(const p521_scalar *a) {
    P521_SCALAR_VERIFY(a);
    return *a == 1;
}

static int p521_scalar_is_high(const p521_scalar *a) {
    P521_SCALAR_VERIFY(a);
    return *a > EXHAUSTIVE_TEST_ORDER / 2;
}

static int p521_scalar_cond_negate(p521_scalar *r, int flag) {
    P521_SCALAR_VERIFY(r);
    VERIFY_CHECK(flag == 0 || flag == 1);
    if (flag) {
        p521_scalar_negate(r, r);
    }
    return flag ? -1 : 1;
}

static void p521_scalar_mul(p521_scalar *r, const p521_scalar *a, const p521_scalar *b) {
    P521_SCALAR_VERIFY(a);
    P521_SCALAR_VERIFY(b);
    *r = (p521_scalar)(((uint64_t)(*a) * (*b)) % EXHAUSTIVE_TEST_ORDER);
    P521_SCALAR_VERIFY(r);
}

static int p521_scalar_shr_int(p521_scalar *r, int n) {
    int ret;
    P521_SCALAR_VERIFY(r);
    VERIFY_CHECK(n > 0 && n < 16);
    ret = (int)(*r & ((1U << n) - 1U));
    *r >>= n;
    P521_SCALAR_VERIFY(r);
    return ret;
}

static void p521_scalar_inverse(p521_scalar *r, const p521_scalar *x) {
    uint32_t i;
    P521_SCALAR_VERIFY(x);
    *r = 0;
    for (i = 1; i < EXHAUSTIVE_TEST_ORDER; i++) {
        if ((i * (*x)) % EXHAUSTIVE_TEST_ORDER == 1) {
            *r = i;
            break;
        }
    }
    VERIFY_CHECK(*x == 0 || *r != 0);
    P521_SCALAR_VERIFY(r);
}

static void p521_scalar_inverse_var(p521_scalar *r, const p521_scalar *x) {
    p521_scalar_inverse(r, x);
}

static void p521_scalar_half(p521_scalar *r, const p521_scalar *a) {
    P521_SCALAR_VERIFY(a);
    *r = (*a + ((-(uint32_t)(*a & 1)) & EXHAUSTIVE_TEST_ORDER)) >> 1;
    P521_SCALAR_VERIFY(r);
}

SECP256K1_INLINE static int p521_scalar_eq(const p521_scalar *a, const p521_scalar *b) {
    P521_SCALAR_VERIFY(a);
    P521_SCALAR_VERIFY(b);
    return *a == *b;
}

static SECP256K1_INLINE void p521_scalar_cmov(p521_scalar *r, const p521_scalar *a, int flag) {
    uint32_t mask0, mask1;
    volatile int vflag = flag;
    VERIFY_CHECK(flag == 0 || flag == 1);
    P521_SCALAR_VERIFY(a);
    SECP256K1_CHECKMEM_CHECK_VERIFY(r, sizeof(*r));
    mask0 = vflag + ~((uint32_t)0);
    mask1 = ~mask0;
    *r = (*r & mask0) | (*a & mask1);
    P521_SCALAR_VERIFY(r);
}

static void p521_scalar_split_g(p521_scalar *w0, p521_scalar *w1, const p521_scalar *k) {
    P521_SCALAR_VERIFY(k);
    *w0 = *k;
    *w1 = 0;
}

static int p521_scalar_half_gcd(p521_scalar *u, int *u_neg, p521_scalar *v, const p521_scalar *e) {
    P521_SCALAR_VERIFY(e);
    if (*e == 0) {
        return 0;
    }
    *v = 1;
    *u = *e;
    *u_neg = 0;
    return 1;
}

#endif /* P521_SCALAR_REPR_IMPL_H */
