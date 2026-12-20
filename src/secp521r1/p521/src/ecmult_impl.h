/***********************************************************************
 * Copyright (c) 2013, 2014, 2017 Pieter Wuille, Andrew Poelstra       *
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 ***********************************************************************/

#ifndef P521_ECMULT_IMPL_H
#define P521_ECMULT_IMPL_H

#include <string.h>

#include "group.h"
#include "scalar.h"
#include "ecmult.h"
#include "precomputed_ecmult.h"
#include "util.h"

#ifdef EXHAUSTIVE_TEST_ORDER
#  if EXHAUSTIVE_TEST_ORDER == 61
#    define WINDOW_A 5
#  elif EXHAUSTIVE_TEST_ORDER == 17
#    define WINDOW_A 4
#  else
#    define WINDOW_A 3
#  endif
#else
#  ifndef P521_WINDOW_A
#    define P521_WINDOW_A 6
#  endif
#  if P521_WINDOW_A < 2 || P521_WINDOW_A > 6
#    error "P521_WINDOW_A must be between 2 and 6"
#  endif
#  define WINDOW_A P521_WINDOW_A
#endif

#define ECMULT_TABLE_SIZE_A ECMULT_TABLE_SIZE(WINDOW_A)

/* Build odd multiples table [1*a, 3*a, ..., (2*n - 1)*a] with common denominator globalz.
 * Note: For a = -3 curves, doubling only runs once on the real curve; chord additions
 * in the isomorphic curve are independent of curve parameter a. Under EXHAUSTIVE_TEST_ORDER,
 * small group orders can wrap around and hit doubling inside the loop, so we compute directly
 * in true Jacobian coordinates there. */
static void p521_ecmult_odd_multiples_table(int n, p521_ge *pre_a, p521_fe *zr, p521_fe *z, const p521_gej *a) {
    p521_gej d, ai;
    p521_ge d_ge;
    int i;

    VERIFY_CHECK(!a->infinity);

#ifdef EXHAUSTIVE_TEST_ORDER
    {
        p521_gej *pts = (p521_gej *)checked_malloc(&default_error_callback, (size_t)n * sizeof(p521_gej));
        p521_gej_double_var(&d, a, NULL);
        pts[0] = *a;
        for (i = 1; i < n; i++) {
            p521_gej_add_var(&pts[i], &pts[i - 1], &d, NULL);
        }
        p521_ge_set_all_gej_var(pre_a, pts, (size_t)n);
        for (i = 0; i < n; i++) {
            p521_fe_set_int(&zr[i], 1);
        }
        p521_fe_set_int(z, 1);
        free(pts);
        return;
    }
#endif

    p521_gej_double_var(&d, a, NULL);
    p521_ge_set_xy(&d_ge, &d.x, &d.y);
    p521_ge_set_gej_zinv(&pre_a[0], a, &d.z);
    p521_gej_set_ge(&ai, &pre_a[0]);
    ai.z = a->z;
    zr[0] = d.z;

    for (i = 1; i < n; i++) {
        p521_gej_add_ge_var(&ai, &ai, &d_ge, &zr[i]);
        p521_ge_set_xy(&pre_a[i], &ai.x, &ai.y);
    }
    p521_fe_mul(z, &ai.z, &d.z);
}

/* Convert pre_a[0..n-1] from common-Z representation (with globalz) to true affine (Z = 1)
 * given zinv = 1 / globalz. */
static void p521_ecmult_table_apply_zinv(int n, p521_ge *pre_a, const p521_fe *zinv) {
    p521_fe z2, z3;
    int i;
    p521_fe_sqr(&z2, zinv);
    p521_fe_mul(&z3, &z2, zinv);
    for (i = 0; i < n; i++) {
        if (!pre_a[i].infinity) {
            p521_fe_mul(&pre_a[i].x, &pre_a[i].x, &z2);
            p521_fe_mul(&pre_a[i].y, &pre_a[i].y, &z3);
        }
    }
}

SECP256K1_INLINE static void p521_ecmult_table_get_ge(p521_ge *r, const p521_ge *pre, int n, int w) {
    (void)w;
    VERIFY_CHECK((n & 1) == 1);
    VERIFY_CHECK(n >= -((1 << (w - 1)) - 1) && n <= ((1 << (w - 1)) - 1));
    if (n > 0) {
        *r = pre[(n - 1) >> 1];
    } else {
        *r = pre[(-n - 1) >> 1];
        p521_fe_negate(&r->y, &r->y, 1);
    }
}

SECP256K1_INLINE static void p521_ecmult_table_get_ge_storage(p521_ge *r, const p521_ge_storage *pre, int n, int w) {
    (void)w;
    VERIFY_CHECK((n & 1) == 1);
    VERIFY_CHECK(n >= -((1 << (w - 1)) - 1) && n <= ((1 << (w - 1)) - 1));
    if (n > 0) {
        p521_ge_from_storage(r, &pre[(n - 1) >> 1]);
    } else {
        p521_ge_from_storage(r, &pre[(-n - 1) >> 1]);
        p521_fe_negate(&r->y, &r->y, 1);
    }
}

/* Compact signed wNAF digit type for WINDOW_G: int16_t covers 2 <= w <= 16
 * (digits in [-32767, 32767]); wider windows (17 <= w <= 24) widen to int32_t. */
#if WINDOW_G <= 16
typedef int16_t p521_wnaf_g_t;
#define P521_WNAF_G_MAX_W 16
#else
typedef int32_t p521_wnaf_g_t;
#define P521_WNAF_G_MAX_W 24
#endif

/* Convert a scalar a into width-w signed wNAF of length <= len (variable time).
 * If a >= n/2 (is_high), negates a first for full-width scalars (len >= 522);
 * for half-width scalars (a < 2^261, len <= 265), keeps sign = +1 directly. */
#define P521_DEFINE_ECMULT_WNAF(fn_name, elem_t, max_w) \
static int fn_name(elem_t *wnaf, int len, const p521_scalar *a, int w) { \
    p521_scalar s = *a; \
    int last_set_bit = -1; \
    int bit = 0; \
    int sign = 1; \
    int carry = 0; \
    VERIFY_CHECK(wnaf != NULL); \
    VERIFY_CHECK(0 <= len && len <= P521_WNAF_LEN); \
    VERIFY_CHECK(a != NULL); \
    VERIFY_CHECK(2 <= w && w <= (max_w)); \
    memset(wnaf, 0, (size_t)len * sizeof(elem_t)); \
    if (len >= P521_WNAF_LEN && p521_scalar_is_high(&s)) { \
        p521_scalar_negate(&s, &s); \
        sign = -1; \
    } \
    while (bit < len) { \
        int now, word; \
        if (p521_scalar_get_bits_var(&s, (unsigned int)bit, 1) == (unsigned int)carry) { \
            bit++; \
            continue; \
        } \
        now = w; \
        if (now > len - bit) { \
            now = len - bit; \
        } \
        word = (int)p521_scalar_get_bits_var(&s, (unsigned int)bit, (unsigned int)now) + carry; \
        carry = (word >> (w - 1)) & 1; \
        word -= carry << w; \
        wnaf[bit] = (elem_t)(sign * word); \
        last_set_bit = bit; \
        bit += now; \
    } \
    VERIFY_CHECK(carry == 0); \
    return last_set_bit + 1; \
}

/* Compact 8-bit signed wNAF for WINDOW_A (2 <= w <= 6, digits in [-31, 31]). */
P521_DEFINE_ECMULT_WNAF(p521_ecmult_wnaf_i8, signed char, 6)
/* Compact signed wNAF for WINDOW_G (int16_t for w <= 16, int32_t for 17..24). */
P521_DEFINE_ECMULT_WNAF(p521_ecmult_wnaf_g, p521_wnaf_g_t, P521_WNAF_G_MAX_W)

static void p521_ecmult(p521_gej *r, const p521_gej *a, const p521_scalar *na, const p521_scalar *ng) {
    signed char wnaf_na[P521_WNAF_LEN];
    int bits_na = 0;
    /* Shared generator wNAF buffer: holds either two 265-entry split-G halves or one 522-entry full-G wNAF. */
    p521_wnaf_g_t wnaf_ng_buf[2 * P521_WNAF_HALF_LEN];
    p521_wnaf_g_t *wnaf_ng0 = wnaf_ng_buf;
    p521_wnaf_g_t *wnaf_ng1 = wnaf_ng_buf + P521_WNAF_HALF_LEN;
    p521_wnaf_g_t *wnaf_ng = wnaf_ng_buf;
    int bits_ng0 = 0, bits_ng1 = 0, bits_ng = 0;
    int use_split_g = 0;
    int bits = 0, i;
    p521_ge pre_a[ECMULT_TABLE_SIZE_A];
    p521_fe zr[ECMULT_TABLE_SIZE_A];
    p521_fe globalz, zinv;
    p521_ge tmpa;
    int wg = WINDOW_G;

    STATIC_ASSERT(2 * P521_WNAF_HALF_LEN >= P521_WNAF_LEN);
    STATIC_ASSERT(WINDOW_A >= 2 && WINDOW_A <= 6);
    STATIC_ASSERT(WINDOW_G >= 2 && WINDOW_G <= P521_WNAF_G_MAX_W);

#ifdef EXHAUSTIVE_TEST_ORDER
#  if EXHAUSTIVE_TEST_ORDER == 61
    wg = 5;
#  elif EXHAUSTIVE_TEST_ORDER == 17
    wg = 4;
#  else
    wg = 3;
#  endif
#endif

    if (na != NULL && !p521_scalar_is_zero(na) && a != NULL && !a->infinity) {
        bits_na = p521_ecmult_wnaf_i8(wnaf_na, P521_WNAF_LEN, na, WINDOW_A);
        if (bits_na > bits) bits = bits_na;
        p521_ecmult_odd_multiples_table(ECMULT_TABLE_SIZE_A, pre_a, zr, &globalz, a);
        p521_ge_table_set_globalz(ECMULT_TABLE_SIZE_A, pre_a, zr);
        p521_fe_inv_var(&zinv, &globalz);
        p521_ecmult_table_apply_zinv(ECMULT_TABLE_SIZE_A, pre_a, &zinv);
    }

    if (ng != NULL && !p521_scalar_is_zero(ng)) {
#ifndef EXHAUSTIVE_TEST_ORDER
        if (bits_na == 0) {
            /* Generator-only multiply: split into 261-bit halves -> <= 262 doublings! */
            p521_scalar w0, w1;
            p521_scalar_split_g(&w0, &w1, ng);
            bits_ng0 = p521_ecmult_wnaf_g(wnaf_ng0, P521_WNAF_HALF_LEN, &w0, wg);
            bits_ng1 = p521_ecmult_wnaf_g(wnaf_ng1, P521_WNAF_HALF_LEN, &w1, wg);
            if (bits_ng0 > bits) bits = bits_ng0;
            if (bits_ng1 > bits) bits = bits_ng1;
            use_split_g = 1;
        } else
#endif
        {
            bits_ng = p521_ecmult_wnaf_g(wnaf_ng, P521_WNAF_LEN, ng, wg);
            if (bits_ng > bits) bits = bits_ng;
        }
    }

    p521_gej_set_infinity(r);
    for (i = bits - 1; i >= 0; i--) {
        int n;
        p521_gej_double_var(r, r, NULL);
        if (i < bits_na && (n = wnaf_na[i])) {
            p521_ecmult_table_get_ge(&tmpa, pre_a, n, WINDOW_A);
            p521_gej_add_ge_var(r, r, &tmpa, NULL);
        }
        if (use_split_g) {
            if (i < bits_ng0 && (n = wnaf_ng0[i])) {
                p521_ecmult_table_get_ge_storage(&tmpa, p521_pre_g, n, wg);
                p521_gej_add_ge_var(r, r, &tmpa, NULL);
            }
            if (i < bits_ng1 && (n = wnaf_ng1[i])) {
                p521_ecmult_table_get_ge_storage(&tmpa, p521_pre_g_261, n, wg);
                p521_gej_add_ge_var(r, r, &tmpa, NULL);
            }
        } else if (i < bits_ng && (n = wnaf_ng[i])) {
            p521_ecmult_table_get_ge_storage(&tmpa, p521_pre_g, n, wg);
            p521_gej_add_ge_var(r, r, &tmpa, NULL);
        }
    }
}

/* Affine Co-Z doubling-with-update for a = -3 (3M + 3S):
 * Given affine p1 = (x, y, 1), computes dbl_xy = 2*p1 and p1_xy = p1 sharing
 * common Z = z_out = 2*y. All output coordinates have magnitude 1. */
static void p521_coz_dblu_ge(p521_ge *dbl_xy, p521_ge *p1_xy, p521_fe *z_out, const p521_ge *p1) {
    p521_fe x = p1->x, y = p1->y;
    p521_fe gamma, beta, alpha, t1, t2, x3, y3, x1p, y1p;

    p521_fe_normalize_weak(&x);
    p521_fe_normalize_weak(&y);
    p521_fe_sqr(&gamma, &y);
    p521_fe_mul(&beta, &x, &gamma);
    p521_fe_sub(&t1, &x, &p521_fe_one, 1);
    t2 = x;
    p521_fe_add_int(&t2, 1);
    p521_fe_mul(&alpha, &t1, &t2);
    p521_fe_mul_int(&alpha, 3);
    p521_fe_sqr(&x3, &alpha);
    t2 = beta;
    p521_fe_mul_int(&t2, 8);
    p521_fe_sub(&x3, &x3, &t2, 8);
    p521_fe_normalize_weak(&x3);
    *z_out = y;
    p521_fe_mul_int(z_out, 2);
    p521_fe_normalize_weak(z_out);
    x1p = beta;
    p521_fe_mul_int(&x1p, 4);
    p521_fe_normalize_weak(&x1p);
    p521_fe_sub(&t1, &x1p, &x3, 1);
    p521_fe_mul(&y3, &alpha, &t1);
    p521_fe_sqr(&y1p, &gamma);
    p521_fe_mul_int(&y1p, 8);
    p521_fe_normalize_weak(&y1p);
    p521_fe_sub(&y3, &y3, &y1p, 1);
    p521_fe_normalize_weak(&y3);

    p521_ge_set_xy(dbl_xy, &x3, &y3);
    p521_ge_set_xy(p1_xy, &x1p, &y1p);
}

/* Meloni Co-Z addition-with-update (ZADDU, 4M + 2S, curve-a independent):
 * Given p1, p2 sharing Z (magnitude 1), computes sum_xy = p1 + p2 and
 * p1_upd = p1 at new common Z' = Z * h_out. Safe for p1_upd == p1.
 * Returns 0 if p1.X == p2.X (degenerate collision). */
static int p521_coz_zaddu(p521_ge *sum_xy, p521_ge *p1_upd, p521_fe *h_out,
                          const p521_ge *p1, const p521_ge *p2) {
    p521_fe h, a_fe, b_fe, c_fe, d_fe, t1, t2, x3, y3, y1p;

    p521_fe_sub(&h, &p2->x, &p1->x, 1);
    if (EXPECT(p521_fe_normalizes_to_zero_var(&h), 0)) {
        return 0;
    }
    p521_fe_normalize_weak(&h);
    p521_fe_sqr(&a_fe, &h);
    p521_fe_mul(&b_fe, &p1->x, &a_fe);
    p521_fe_mul(&c_fe, &p2->x, &a_fe);
    p521_fe_sub(&t1, &p2->y, &p1->y, 1);
    p521_fe_sqr(&d_fe, &t1);
    t2 = b_fe;
    p521_fe_add(&t2, &c_fe);
    p521_fe_sub(&x3, &d_fe, &t2, 2);
    p521_fe_normalize_weak(&x3);
    p521_fe_sub(&t2, &c_fe, &b_fe, 1);
    p521_fe_mul(&y1p, &p1->y, &t2);
    p521_fe_sub(&t2, &b_fe, &x3, 1);
    p521_fe_mul(&y3, &t1, &t2);
    p521_fe_sub(&y3, &y3, &y1p, 1);
    p521_fe_normalize_weak(&y3);

    p521_ge_set_xy(sum_xy, &x3, &y3);
    p521_ge_set_xy(p1_upd, &b_fe, &y1p);
    *h_out = h;
    return 1;
}

/* Build odd multiples [1*P, 3*P, ..., (2*n - 1)*P] in Co-Z form using
 * 3M+3S initial DBLU + (n-1)*(5M+2S) ZADDU steps. Returns 1 on success,
 * 0 if degenerate collision occurs (only possible on tiny exhaustive curves). */
static int p521_coz_odd_multiples_build(int n, p521_ge *xy_out, p521_fe *h_chain,
                                        p521_fe *z_final, const p521_ge *p) {
    p521_ge d_xy;
    p521_fe z_acc;
    int j;

    VERIFY_CHECK(!p->infinity);
    p521_coz_dblu_ge(&d_xy, &xy_out[0], &z_acc, p);
    if (EXPECT(p521_fe_normalizes_to_zero_var(&z_acc), 0)) {
        return 0;
    }
    for (j = 1; j < n; j++) {
        if (!p521_coz_zaddu(&xy_out[j], &d_xy, &h_chain[j], &d_xy, &xy_out[j - 1])) {
            return 0;
        }
        p521_fe_mul(&z_acc, &z_acc, &h_chain[j]);
    }
    *z_final = z_acc;
    return 1;
}

/* Unwind z_final_inv through h_chain to convert all Co-Z entries to true affine
 * coordinates (Z = 1). Entry 0 copies orig_p directly (saving 3M+1S). */
static void p521_coz_odd_multiples_finish(int n, p521_ge *aff_out, const p521_ge *xy_in,
                                          const p521_fe *h_chain, const p521_fe *z_final_inv,
                                          const p521_ge *orig_p) {
    p521_fe zi = *z_final_inv;
    int j;
    for (j = n - 1; j >= 1; j--) {
        p521_fe zi2, zi3;
        p521_fe_sqr(&zi2, &zi);
        p521_fe_mul(&zi3, &zi2, &zi);
        p521_fe_mul(&aff_out[j].x, &xy_in[j].x, &zi2);
        p521_fe_mul(&aff_out[j].y, &xy_in[j].y, &zi3);
        aff_out[j].infinity = 0;
        if (j > 1) {
            p521_fe_mul(&zi, &zi, &h_chain[j]);
        }
    }
    aff_out[0] = *orig_p;
    p521_fe_normalize_weak(&aff_out[0].x);
    p521_fe_normalize_weak(&aff_out[0].y);
}

/* Fast 2D Antipa Schnorr verification multiply:
 * Computes r = v * R + (u_neg ? -u : +u) * P + w * G in <= 262 doublings
 * using in-place Meloni Co-Z odd-multiples tables (4M+2S per entry), a SINGLE
 * batched field inversion for pre_R and pre_P, madd-2007-bl (7M+4S), and two
 * 261-bit precomputed generator tables (p521_pre_g, p521_pre_g_261). */
static void p521_ecmult_verify_antipa(p521_gej *r,
                                      const p521_ge *R, const p521_scalar *v,
                                      const p521_ge *P, const p521_scalar *u, int u_neg,
                                      const p521_scalar *w) {
    signed char wnaf_v[P521_WNAF_HALF_LEN];
    signed char wnaf_u[P521_WNAF_HALF_LEN];
    p521_wnaf_g_t wnaf_w0[P521_WNAF_HALF_LEN];
    p521_wnaf_g_t wnaf_w1[P521_WNAF_HALF_LEN];
    int bits_v = 0, bits_u = 0, bits_w0 = 0, bits_w1 = 0, bits = 0, i;
    p521_ge pre_R[ECMULT_TABLE_SIZE_A];
    p521_ge pre_P[ECMULT_TABLE_SIZE_A];
    p521_fe h_R[ECMULT_TABLE_SIZE_A], h_P[ECMULT_TABLE_SIZE_A];
    p521_fe zR, zP, zinv_R, zinv_P;
    p521_ge Peff, tmpa;
    p521_scalar w0, w1;
    int have_R = (!R->infinity && !p521_scalar_is_zero(v));
    int have_P = (!P->infinity && !p521_scalar_is_zero(u));
    int coz_ok_R = 0, coz_ok_P = 0;

    if (have_R) {
        bits_v = p521_ecmult_wnaf_i8(wnaf_v, P521_WNAF_HALF_LEN, v, WINDOW_A);
        if (bits_v > bits) bits = bits_v;
        coz_ok_R = p521_coz_odd_multiples_build(ECMULT_TABLE_SIZE_A, pre_R, h_R, &zR, R);
    }

    if (have_P) {
        bits_u = p521_ecmult_wnaf_i8(wnaf_u, P521_WNAF_HALF_LEN, u, WINDOW_A);
        if (bits_u > bits) bits = bits_u;
        if (u_neg) {
            p521_ge_neg(&Peff, P);
        } else {
            Peff = *P;
        }
        coz_ok_P = p521_coz_odd_multiples_build(ECMULT_TABLE_SIZE_A, pre_P, h_P, &zP, &Peff);
    }

    /* Batch-invert zR and zP using Montgomery's trick (1 field inversion total),
     * unwinding Co-Z tables in-place directly inside pre_R / pre_P. */
    if (have_R && have_P && coz_ok_R && coz_ok_P) {
        p521_fe prod, prod_inv;
        p521_fe_mul(&prod, &zR, &zP);
        p521_fe_inv_var(&prod_inv, &prod);
        p521_fe_mul(&zinv_R, &prod_inv, &zP);
        p521_fe_mul(&zinv_P, &prod_inv, &zR);
        p521_coz_odd_multiples_finish(ECMULT_TABLE_SIZE_A, pre_R, pre_R, h_R, &zinv_R, R);
        p521_coz_odd_multiples_finish(ECMULT_TABLE_SIZE_A, pre_P, pre_P, h_P, &zinv_P, &Peff);
    } else {
        if (have_R) {
            if (coz_ok_R) {
                p521_fe_inv_var(&zinv_R, &zR);
                p521_coz_odd_multiples_finish(ECMULT_TABLE_SIZE_A, pre_R, pre_R, h_R, &zinv_R, R);
            } else {
                p521_gej Rj;
                p521_gej_set_ge(&Rj, R);
                p521_ecmult_odd_multiples_table(ECMULT_TABLE_SIZE_A, pre_R, h_R, &zR, &Rj);
                p521_ge_table_set_globalz(ECMULT_TABLE_SIZE_A, pre_R, h_R);
                p521_fe_inv_var(&zinv_R, &zR);
                p521_ecmult_table_apply_zinv(ECMULT_TABLE_SIZE_A, pre_R, &zinv_R);
            }
        }
        if (have_P) {
            if (coz_ok_P) {
                p521_fe_inv_var(&zinv_P, &zP);
                p521_coz_odd_multiples_finish(ECMULT_TABLE_SIZE_A, pre_P, pre_P, h_P, &zinv_P, &Peff);
            } else {
                p521_gej Pj;
                p521_gej_set_ge(&Pj, &Peff);
                p521_ecmult_odd_multiples_table(ECMULT_TABLE_SIZE_A, pre_P, h_P, &zP, &Pj);
                p521_ge_table_set_globalz(ECMULT_TABLE_SIZE_A, pre_P, h_P);
                p521_fe_inv_var(&zinv_P, &zP);
                p521_ecmult_table_apply_zinv(ECMULT_TABLE_SIZE_A, pre_P, &zinv_P);
            }
        }
    }

    if (!p521_scalar_is_zero(w)) {
        p521_scalar_split_g(&w0, &w1, w);
        bits_w0 = p521_ecmult_wnaf_g(wnaf_w0, P521_WNAF_HALF_LEN, &w0, WINDOW_G);
        bits_w1 = p521_ecmult_wnaf_g(wnaf_w1, P521_WNAF_HALF_LEN, &w1, WINDOW_G);
        if (bits_w0 > bits) bits = bits_w0;
        if (bits_w1 > bits) bits = bits_w1;
    }

    p521_gej_set_infinity(r);
    for (i = bits - 1; i >= 0; i--) {
        int n;
        p521_gej_double_var(r, r, NULL);
        if (i < bits_v && (n = wnaf_v[i])) {
            p521_ecmult_table_get_ge(&tmpa, pre_R, n, WINDOW_A);
            p521_gej_add_ge_var(r, r, &tmpa, NULL);
        }
        if (i < bits_u && (n = wnaf_u[i])) {
            p521_ecmult_table_get_ge(&tmpa, pre_P, n, WINDOW_A);
            p521_gej_add_ge_var(r, r, &tmpa, NULL);
        }
        if (i < bits_w0 && (n = wnaf_w0[i])) {
            p521_ecmult_table_get_ge_storage(&tmpa, p521_pre_g, n, WINDOW_G);
            p521_gej_add_ge_var(r, r, &tmpa, NULL);
        }
        if (i < bits_w1 && (n = wnaf_w1[i])) {
            p521_ecmult_table_get_ge_storage(&tmpa, p521_pre_g_261, n, WINDOW_G);
            p521_gej_add_ge_var(r, r, &tmpa, NULL);
        }
    }
}

/* Zero-scratch embedded-friendly fallback for multi-scalar multiplication
 * (matches upstream secp256k1_ecmult_multi_simple_var; folds inp_g_sc into the
 * first active point's p521_ecmult call to avoid a separate generator pass). */
static int p521_ecmult_multi_simple_var(p521_gej *r, const p521_scalar *inp_g_sc, p521_ecmult_multi_callback cb, void *cbdata, size_t n) {
    size_t i;
    p521_gej acc;
    const p521_scalar *g_sc = (inp_g_sc != NULL && !p521_scalar_is_zero(inp_g_sc)) ? inp_g_sc : NULL;

    p521_gej_set_infinity(&acc);

    for (i = 0; i < n; i++) {
        p521_scalar sc;
        p521_ge pt;
        if (!cb(&sc, &pt, i, cbdata)) {
            return 0;
        }
        if (!p521_scalar_is_zero(&sc) && !pt.infinity) {
            p521_gej ptj, prod;
            p521_gej_set_ge(&ptj, &pt);
            p521_ecmult(&prod, &ptj, &sc, g_sc);
            g_sc = NULL;
            p521_gej_add_var(&acc, &acc, &prod, NULL);
        }
    }

    if (g_sc != NULL) {
        p521_ecmult(&acc, NULL, NULL, g_sc);
    }

    *r = acc;
    return 1;
}

/* Number of distinct scratch allocations in p521_ecmult_strauss_batch and
 * upstream-compatible per-batch point cap. */
#define P521_STRAUSS_SCRATCH_OBJECTS 8
#define P521_ECMULT_MAX_POINTS_PER_BATCH 5000000UL

static size_t p521_strauss_per_point_bytes(void) {
    return (size_t)ECMULT_TABLE_SIZE_A * sizeof(p521_ge)
        + (size_t)P521_WNAF_LEN * sizeof(signed char)
        + 3 * sizeof(p521_fe)      /* zs, zinvs, prefix */
        + sizeof(int)              /* wbits */
        + sizeof(size_t);          /* active_idx */
}

static size_t p521_strauss_max_points(const secp256k1_callback *error_callback, secp256k1_scratch *scratch) {
    size_t fixed = (size_t)ECMULT_TABLE_SIZE_A * sizeof(p521_fe); /* zr */
    size_t avail, max_pts;
    if (scratch == NULL) {
        return 0;
    }
    avail = secp256k1_scratch_max_allocation(error_callback, scratch, P521_STRAUSS_SCRATCH_OBJECTS);
    if (avail <= fixed) {
        return 0;
    }
    max_pts = (avail - fixed) / p521_strauss_per_point_bytes();
    if (max_pts > (size_t)P521_ECMULT_MAX_POINTS_PER_BATCH) {
        max_pts = (size_t)P521_ECMULT_MAX_POINTS_PER_BATCH;
    }
    return max_pts;
}

/* Scratch-allocated batch Strauss multi-scalar multiplication (< 1 KB own frame).
 * Evaluates a single chunk of `chunk` points starting at callback index `offset`. */
static int p521_ecmult_strauss_batch(const secp256k1_callback *error_callback, secp256k1_scratch *scratch,
                                     p521_gej *r, p521_ecmult_multi_callback cb, void *cbdata,
                                     size_t offset, size_t chunk) {
    size_t cp;
    p521_ge *pre;
    p521_fe *zr, *zs, *zinvs, *prefix;
    signed char *wnafs;
    int *wbits;
    size_t *active_idx;
    size_t k, count = 0;
    int max_bits = 0, bit;

    if (scratch == NULL) {
        return 0;
    }
    if (chunk == 0 || chunk > (size_t)P521_ECMULT_MAX_POINTS_PER_BATCH) {
        return 0;
    }
    cp = secp256k1_scratch_checkpoint(error_callback, scratch);

    pre = (p521_ge *)secp256k1_scratch_alloc(error_callback, scratch, chunk * (size_t)ECMULT_TABLE_SIZE_A * sizeof(p521_ge));
    zr = (p521_fe *)secp256k1_scratch_alloc(error_callback, scratch, (size_t)ECMULT_TABLE_SIZE_A * sizeof(p521_fe));
    zs = (p521_fe *)secp256k1_scratch_alloc(error_callback, scratch, chunk * sizeof(p521_fe));
    zinvs = (p521_fe *)secp256k1_scratch_alloc(error_callback, scratch, chunk * sizeof(p521_fe));
    prefix = (p521_fe *)secp256k1_scratch_alloc(error_callback, scratch, chunk * sizeof(p521_fe));
    wnafs = (signed char *)secp256k1_scratch_alloc(error_callback, scratch, chunk * (size_t)P521_WNAF_LEN * sizeof(signed char));
    wbits = (int *)secp256k1_scratch_alloc(error_callback, scratch, chunk * sizeof(int));
    active_idx = (size_t *)secp256k1_scratch_alloc(error_callback, scratch, chunk * sizeof(size_t));

    if (pre == NULL || zr == NULL || zs == NULL || zinvs == NULL ||
        prefix == NULL || wnafs == NULL || wbits == NULL || active_idx == NULL) {
        secp256k1_scratch_apply_checkpoint(error_callback, scratch, cp);
        return 0;
    }

    for (k = 0; k < chunk; k++) {
        p521_scalar sc;
        p521_ge pt;
        wbits[k] = 0;
        if (!cb(&sc, &pt, offset + k, cbdata)) {
            secp256k1_scratch_apply_checkpoint(error_callback, scratch, cp);
            return 0;
        }
        if (!p521_scalar_is_zero(&sc) && !pt.infinity) {
            p521_gej pj;
            p521_ge *pre_k = pre + k * (size_t)ECMULT_TABLE_SIZE_A;
            signed char *wnaf_k = wnafs + k * (size_t)P521_WNAF_LEN;
            wbits[k] = p521_ecmult_wnaf_i8(wnaf_k, P521_WNAF_LEN, &sc, WINDOW_A);
            if (wbits[k] > max_bits) max_bits = wbits[k];
            p521_gej_set_ge(&pj, &pt);
            p521_ecmult_odd_multiples_table(ECMULT_TABLE_SIZE_A, pre_k, zr, &zs[k], &pj);
            p521_ge_table_set_globalz(ECMULT_TABLE_SIZE_A, pre_k, zr);
            active_idx[count] = k;
            if (count == 0) {
                prefix[0] = zs[k];
            } else {
                p521_fe_mul(&prefix[count], &prefix[count - 1], &zs[k]);
            }
            count++;
        }
    }

    /* Batch invert all active zs[k] with Montgomery's trick (1 fe_inv_var per chunk). */
    if (count > 0) {
        p521_fe u;
        size_t m;
        p521_fe_inv_var(&u, &prefix[count - 1]);
        for (m = count - 1; m > 0; m--) {
            size_t idx = active_idx[m];
            p521_fe_mul(&zinvs[idx], &prefix[m - 1], &u);
            p521_fe_mul(&u, &u, &zs[idx]);
        }
        zinvs[active_idx[0]] = u;
        for (m = 0; m < count; m++) {
            size_t idx = active_idx[m];
            p521_ecmult_table_apply_zinv(ECMULT_TABLE_SIZE_A, pre + idx * (size_t)ECMULT_TABLE_SIZE_A, &zinvs[idx]);
        }
    }

    p521_gej_set_infinity(r);
    if (max_bits > 0) {
        p521_ge tmpa;
        for (bit = max_bits - 1; bit >= 0; bit--) {
            size_t m;
            p521_gej_double_var(r, r, NULL);
            for (m = 0; m < count; m++) {
                size_t idx = active_idx[m];
                if (bit < wbits[idx]) {
                    int w = (int)wnafs[idx * (size_t)P521_WNAF_LEN + (size_t)bit];
                    if (w != 0) {
                        p521_ecmult_table_get_ge(&tmpa, pre + idx * (size_t)ECMULT_TABLE_SIZE_A, w, WINDOW_A);
                        p521_gej_add_ge_var(r, r, &tmpa, NULL);
                    }
                }
            }
        }
    }

    secp256k1_scratch_apply_checkpoint(error_callback, scratch, cp);
    return 1;
}

/* Multi-scalar multiplication: uses caller-supplied scratch space for batched
 * Strauss when available (matching upstream libsecp256k1), and falls back to
 * low-stack p521_ecmult_multi_simple_var when scratch == NULL or too small. */
static int p521_ecmult_multi_var(const secp256k1_callback *error_callback, secp256k1_scratch *scratch, p521_gej *r, const p521_scalar *inp_g_sc, p521_ecmult_multi_callback cb, void *cbdata, size_t n) {
    size_t max_chunk, i;
    p521_gej acc;

    if (scratch == NULL || n <= 1) {
        return p521_ecmult_multi_simple_var(r, inp_g_sc, cb, cbdata, n);
    }

    max_chunk = p521_strauss_max_points(error_callback, scratch);
    if (max_chunk < 2) {
        return p521_ecmult_multi_simple_var(r, inp_g_sc, cb, cbdata, n);
    }

    if (inp_g_sc != NULL && !p521_scalar_is_zero(inp_g_sc)) {
        p521_ecmult(&acc, NULL, NULL, inp_g_sc);
    } else {
        p521_gej_set_infinity(&acc);
    }

    i = 0;
    while (i < n) {
        p521_gej chunk_acc;
        size_t chunk = (n - i > max_chunk) ? max_chunk : (n - i);
        if (!p521_ecmult_strauss_batch(error_callback, scratch, &chunk_acc, cb, cbdata, i, chunk)) {
            return 0;
        }
        p521_gej_add_var(&acc, &acc, &chunk_acc, NULL);
        i += chunk;
    }

    *r = acc;
    return 1;
}

#endif /* P521_ECMULT_IMPL_H */
