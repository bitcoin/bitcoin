/***********************************************************************
 * Copyright (c) 2014 Pieter Wuille                                    *
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 ***********************************************************************/

#ifndef P521_SCALAR_H
#define P521_SCALAR_H

#include "util.h"
#include "curves/secp521r1.h"

#if defined(EXHAUSTIVE_TEST_ORDER)
#include "scalar_low.h"
#else

/* A scalar modulo the secp521r1 group order n (521 bits, 9 x 64-bit words). */
typedef struct {
    uint64_t d[P521_SC_WORDS];
} p521_scalar;

static const p521_scalar p521_scalar_one = {{1, 0, 0, 0, 0, 0, 0, 0, 0}};
static const p521_scalar p521_scalar_zero = {{0, 0, 0, 0, 0, 0, 0, 0, 0}};

#endif

static void p521_scalar_clear(p521_scalar *r);
static unsigned int p521_scalar_get_bits_limb32(const p521_scalar *a, unsigned int offset, unsigned int count);
static unsigned int p521_scalar_get_bits_var(const p521_scalar *a, unsigned int offset, unsigned int count);
static void p521_scalar_set_b66(p521_scalar *r, const unsigned char *bin, int *overflow);
static void p521_scalar_set_b66_wide(p521_scalar *r, const unsigned char *bin);
static int p521_scalar_set_b66_seckey(p521_scalar *r, const unsigned char *bin);
static void p521_scalar_set_int(p521_scalar *r, unsigned int v);
static void p521_scalar_get_b66(unsigned char *bin, const p521_scalar *a);
static int p521_scalar_add(p521_scalar *r, const p521_scalar *a, const p521_scalar *b);
static void p521_scalar_cadd_bit(p521_scalar *r, unsigned int bit, int flag);
static void p521_scalar_mul(p521_scalar *r, const p521_scalar *a, const p521_scalar *b);
static int p521_scalar_shr_int(p521_scalar *r, int n);
static void p521_scalar_inverse(p521_scalar *r, const p521_scalar *a);
static void p521_scalar_inverse_var(p521_scalar *r, const p521_scalar *a);
static void p521_scalar_negate(p521_scalar *r, const p521_scalar *a);
static int p521_scalar_is_zero(const p521_scalar *a);
static int p521_scalar_is_one(const p521_scalar *a);
static int p521_scalar_is_even(const p521_scalar *a);
static int p521_scalar_is_high(const p521_scalar *a);
static int p521_scalar_cond_negate(p521_scalar *a, int flag);
static int p521_scalar_eq(const p521_scalar *a, const p521_scalar *b);
static void p521_scalar_cmov(p521_scalar *r, const p521_scalar *a, int flag);
static void p521_scalar_half(p521_scalar *r, const p521_scalar *a);

/* 2D Antipa Half-GCD for fast P-521 Schnorr verification (variable time, public e).
 * Given nonzero e in [1, n-1], finds (u, u_neg, v) such that:
 *   0 < v < 2^261, 0 <= u < 2^261, and v * e == (u_neg ? -u : +u) (mod n).
 * Returns 1 on verified success, 0 to fall back to full-width verification. */
static int p521_scalar_half_gcd(p521_scalar *u, int *u_neg, p521_scalar *v, const p521_scalar *e);

/* Split 521-bit scalar w into w = w0 + w1 * 2^261 with 0 <= w0 < 2^261, 0 <= w1 < 2^260. */
static void p521_scalar_split_g(p521_scalar *w0, p521_scalar *w1, const p521_scalar *w);

#ifdef VERIFY
static void p521_scalar_verify(const p521_scalar *r);
#define P521_SCALAR_VERIFY(r) p521_scalar_verify(r)
#else
#define P521_SCALAR_VERIFY(r) do { (void)(r); } while (0)
#endif

#endif /* P521_SCALAR_H */
