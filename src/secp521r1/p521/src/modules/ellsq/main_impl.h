/***********************************************************************
 * Copyright (c) 2026 libsecp521r1 contributors                        *
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 ***********************************************************************/

#ifndef P521_MODULE_ELLSQ_MAIN_H
#define P521_MODULE_ELLSQ_MAIN_H

#include "../../../include/secp521r1_ellsq.h"

/* Precomputed constant 1/3 mod (2^521 - 1) for NIST P-521 Simplified SWU
 * (RFC 9380 Section 8.4 / Section 6.6.2, a = -3, Z = -4):
 *   2^521 - 1 == 1 (mod 3), so 1/3 mod p = (2*p + 1)/3 = (2^522 - 1)/3
 *   = 0x1555555...555555 (521 bits, all 58-bit limbs equal 0x155555555555555). */
#if defined(SECP256K1_WIDEMUL_INT64)
#define P521_ELLSQ_INV3_LIMBS { \
    0x1555555UL, 0x0aaaaaaUL, 0x1555555UL, 0x0aaaaaaUL, 0x1555555UL, \
    0x0aaaaaaUL, 0x1555555UL, 0x0aaaaaaUL, 0x1555555UL, 0x0aaaaaaUL, \
    0x1555555UL, 0x0aaaaaaUL, 0x1555555UL, 0x0aaaaaaUL, 0x1555555UL, \
    0x0aaaaaaUL, 0x1555555UL, 0x0aaaaaaUL, 0x1555555UL, 0x0aaaaaaUL, \
    0x0155555UL \
}
#else
#define P521_ELLSQ_INV3_LIMBS { \
    0x155555555555555ULL, 0x155555555555555ULL, 0x155555555555555ULL, \
    0x155555555555555ULL, 0x155555555555555ULL, 0x155555555555555ULL, \
    0x155555555555555ULL, 0x155555555555555ULL, 0x155555555555555ULL \
}
#endif
static const p521_fe p521_ellsq_const_inv3 = P521_FE_CONST(P521_ELLSQ_INV3_LIMBS);

/* Evaluate g(x) = x^3 - 3*x + b (mod p). */
static void p521_ellsq_eval_g(p521_fe *gx, const p521_fe *x) {
    p521_fe x2, x3, t;
    p521_fe_sqr(&x2, x);
    p521_fe_mul(&x3, &x2, x);
    t = *x;
    p521_fe_mul_int(&t, 3);
    p521_fe_negate(&t, &t, 3);
    *gx = x3;
    p521_fe_add(gx, &t);
    p521_fe_add(gx, &p521_const_b);
    p521_fe_normalize_weak(gx);
}

/* RFC 9380 Section 6.6.2 Simplified SWU map for NIST P-521 (a = -3, Z = -4).
 * Variable time (public input u). Always outputs a valid non-infinity point on P-521. */
static void p521_ellsq_sswu_var(p521_ge *out, const p521_fe *u_in) {
    p521_fe u = *u_in;
    p521_fe tv1, tv2, x1, x2, gx1, gx2, x, y;
    int is_sq, ok;

    p521_fe_normalize_var(&u);

    /* tv1 = Z * u^2 = -4 * u^2 */
    p521_fe_sqr(&tv1, &u);
    p521_fe_mul_int(&tv1, 4);
    p521_fe_negate(&tv1, &tv1, 4);
    p521_fe_normalize_weak(&tv1);

    /* tv2 = tv1^2 + tv1 */
    p521_fe_sqr(&tv2, &tv1);
    p521_fe_add(&tv2, &tv1);

    if (EXPECT(p521_fe_normalizes_to_zero_var(&tv2), 0)) {
        /* x1 = b / (Z * a) = b / 12 = (b / 3) / 4 */
        p521_fe_mul(&x1, &p521_const_b, &p521_ellsq_const_inv3);
        p521_fe_half(&x1);
        p521_fe_half(&x1);
    } else {
        /* x1 = (-b / a) * (1 + 1 / tv2) = (b / 3) * (1 + 1 / tv2) */
        p521_fe inv_tv2;
        p521_fe_inv_var(&inv_tv2, &tv2);
        p521_fe_add_int(&inv_tv2, 1);
        p521_fe_mul(&x1, &p521_const_b, &p521_ellsq_const_inv3);
        p521_fe_mul(&x1, &x1, &inv_tv2);
    }
    p521_fe_normalize_weak(&x1);

    p521_ellsq_eval_g(&gx1, &x1);
    is_sq = p521_fe_sqrt(&y, &gx1);
    if (is_sq) {
        x = x1;
    } else {
        p521_fe_mul(&x2, &tv1, &x1);
        p521_fe_normalize_weak(&x2);
        p521_ellsq_eval_g(&gx2, &x2);
        ok = p521_fe_sqrt(&y, &gx2);
#ifdef VERIFY
        VERIFY_CHECK(ok);
#else
        (void)ok;
#endif
        x = x2;
    }
    p521_fe_normalize_var(&y);
    if (p521_fe_is_odd(&y) != p521_fe_is_odd(&u)) {
        p521_fe_negate(&y, &y, 1);
        p521_fe_normalize_var(&y);
    }
    p521_fe_normalize_var(&x);
    p521_ge_set_xy(out, &x, &y);
}

/* Try to invert SSWU(v) == q for branch in [0, 3]:
 *   branch 0, 1: x1 branch, t^2 + t + b / (a*x + b) = 0
 *   branch 2, 3: x2 branch, t^2 + ((a*x + b)/b)*t + (a*x + b)/b = 0
 * where t = Z * v^2 = -4 * v^2.
 * Returns 1 and writes canonical *v if branch yields a valid preimage, 0 otherwise. */
static int p521_ellsq_sswu_inv_branch_var(p521_fe *v_out, const p521_ge *q, int branch) {
    p521_fe denom, disc, s, t, v2, v;
    p521_ge check;

    VERIFY_CHECK(branch >= 0 && branch < 4);
    VERIFY_CHECK(!p521_ge_is_infinity(q));

    /* denom = a * x + b = b - 3 * x */
    denom = q->x;
    p521_fe_mul_int(&denom, 3);
    p521_fe_negate(&denom, &denom, 3);
    p521_fe_add(&denom, &p521_const_b);
    if (EXPECT(p521_fe_normalizes_to_zero_var(&denom), 0)) {
        return 0;
    }

    if (branch < 2) {
        /* c = b / denom; disc = 1 - 4*c; t = (-1 +/- sqrt(disc)) / 2 */
        p521_fe c, neg_four_c;
        p521_fe_inv_var(&c, &denom);
        p521_fe_mul(&c, &c, &p521_const_b);
        neg_four_c = c;
        p521_fe_mul_int(&neg_four_c, 4);
        p521_fe_negate(&neg_four_c, &neg_four_c, 4);
        disc = neg_four_c;
        p521_fe_add_int(&disc, 1);
        if (!p521_fe_sqrt(&s, &disc)) {
            return 0;
        }
        if (branch == 1) {
            p521_fe_negate(&s, &s, 1);
        }
        p521_fe_negate(&t, &p521_fe_one, 1);
        p521_fe_add(&t, &s);
        p521_fe_half(&t);
    } else {
        /* k = denom / b; disc = k^2 - 4*k; t = (-k +/- sqrt(disc)) / 2 */
        p521_fe inv_b, k, k2, four_k;
        p521_fe_inv_var(&inv_b, &p521_const_b);
        p521_fe_mul(&k, &denom, &inv_b);
        p521_fe_sqr(&k2, &k);
        four_k = k;
        p521_fe_mul_int(&four_k, 4);
        p521_fe_negate(&four_k, &four_k, 4);
        disc = k2;
        p521_fe_add(&disc, &four_k);
        if (!p521_fe_sqrt(&s, &disc)) {
            return 0;
        }
        if (branch == 3) {
            p521_fe_negate(&s, &s, 1);
        }
        p521_fe_negate(&t, &k, 1);
        p521_fe_add(&t, &s);
        p521_fe_half(&t);
    }

    /* v^2 = t / Z = -t / 4 */
    p521_fe_normalize_weak(&t);
    p521_fe_negate(&v2, &t, 1);
    p521_fe_half(&v2);
    p521_fe_half(&v2);
    if (EXPECT(p521_fe_normalizes_to_zero_var(&v2), 0)) {
        return 0;
    }
    if (!p521_fe_sqrt(&v, &v2)) {
        return 0;
    }
    p521_fe_normalize_var(&v);
    {
        p521_fe qy = q->y;
        p521_fe_normalize_var(&qy);
        if (p521_fe_is_odd(&v) != p521_fe_is_odd(&qy)) {
            p521_fe_negate(&v, &v, 1);
            p521_fe_normalize_var(&v);
        }
    }

    /* Verify forward map matches q exactly (handles x2 when g(x1) is square,
     * tv2 == 0 edge cases, and eliminates any false root). */
    p521_ellsq_sswu_var(&check, &v);
    if (!p521_ge_eq_var(&check, q)) {
        return 0;
    }
    *v_out = v;
    return 1;
}

/* Add k * p = k * (2^521 - 1) to canonical 66-byte big-endian v < p,
 * for k in [0, 127]. Result is in [0, 2^528 - 129] and reduces back to v mod p. */
static void p521_ellsq_add_kp_bytes(unsigned char *v_bytes66, unsigned int k) {
    unsigned char kp[66];
    unsigned int carry = 0;
    size_t i;

    VERIFY_CHECK(k < 128U);
    if (k == 0) {
        return;
    }
    /* k * (2^521 - 1) in 66-byte big-endian:
     *   byte[0]     = ((k - 1) << 1) | 1
     *   byte[1..64] = 0xff
     *   byte[65]    = 256 - k
     */
    kp[0] = (unsigned char)(((k - 1U) << 1) | 1U);
    memset(kp + 1, 0xff, 64);
    kp[65] = (unsigned char)(256U - k);

    i = 66;
    while (i > 0) {
        unsigned int sum;
        i--;
        sum = (unsigned int)v_bytes66[i] + (unsigned int)kp[i] + carry;
        v_bytes66[i] = (unsigned char)sum;
        carry = sum >> 8;
    }
    VERIFY_CHECK(carry == 0);
}

/* Decode 132-byte ElligatorSquared encoding to a non-infinity curve point. */
static void p521_ellsq_decode_ge_var(p521_ge *out, const unsigned char *ell132) {
    p521_fe u, v;
    p521_ge pu, pv;
    p521_gej sum;

    p521_fe_set_bytes_mod(&u, ell132);
    p521_fe_set_bytes_mod(&v, ell132 + 66);
    p521_ellsq_sswu_var(&pu, &u);
    p521_ellsq_sswu_var(&pv, &v);
    p521_gej_set_ge(&sum, &pu);
    p521_gej_add_ge_var(&sum, &sum, &pv, NULL);
    if (EXPECT(p521_gej_is_infinity(&sum), 0)) {
        /* Deterministic total-map fallback (probability ~ 2^-521). */
        *out = p521_ge_const_g;
    } else {
        p521_ge_set_gej_var(out, &sum);
    }
}

/* Encode point P via Tibouchi rejection-sampled ElligatorSquared using
 * finalized SHAKE256 stream `st`. */
static void p521_ellsq_encode_ge_var(unsigned char *ell132, const p521_ge *p, p521_shake256 *st) {
    unsigned char ctrl[2];
    unsigned char u_bytes[66];
    p521_fe u, v;
    p521_ge pu, neg_pu, q;
    p521_gej qj;

    while (1) {
        int branch;
        unsigned int lift_k;

        p521_shake256_squeeze(st, ctrl, 2);
        p521_shake256_squeeze(st, u_bytes, 66);
        branch = (int)(ctrl[0] & 3U);
        lift_k = (unsigned int)(ctrl[1] & 0x7fU);

        p521_fe_set_bytes_mod(&u, u_bytes);
        p521_ellsq_sswu_var(&pu, &u);
        p521_ge_neg(&neg_pu, &pu);
        p521_gej_set_ge(&qj, p);
        p521_gej_add_ge_var(&qj, &qj, &neg_pu, NULL);
        if (EXPECT(p521_gej_is_infinity(&qj), 0)) {
            continue;
        }
        p521_ge_set_gej_var(&q, &qj);
        if (p521_ellsq_sswu_inv_branch_var(&v, &q, branch)) {
            memcpy(ell132, u_bytes, 66);
            p521_fe_normalize_var(&v);
            p521_fe_get_bytes(ell132 + 66, &v);
            p521_ellsq_add_kp_bytes(ell132 + 66, lift_k);
            break;
        }
    }
    secp256k1_memclear_explicit(ctrl, sizeof(ctrl));
    secp256k1_memclear_explicit(u_bytes, sizeof(u_bytes));
    p521_fe_clear(&u);
    p521_fe_clear(&v);
}

int secp521r1_ellsq_encode(const secp521r1_context *ctx, unsigned char *ell132, const secp521r1_pubkey *pubkey, const unsigned char *rnd32) {
    p521_ge p;

    VERIFY_CHECK(ctx != NULL);
    ARG_CHECK(ell132 != NULL);
    ARG_CHECK(pubkey != NULL);
    ARG_CHECK(rnd32 != NULL);

    if (secp521r1_pubkey_load(ctx, &p, pubkey)) {
        unsigned char pk_packed[66];
        p521_shake256 st;

        p521_eckey_pubkey_serialize_packed(&p, pk_packed);
        p521_shake256_v4_init(&st, "ellsq/encode", 12, 0);
        p521_shake256_v4_write_frame(&st, pk_packed, 66);
        p521_shake256_v4_write_frame(&st, rnd32, 32);
        p521_shake256_finalize(&st);

        p521_ellsq_encode_ge_var(ell132, &p, &st);
        p521_shake256_clear(&st);
        secp256k1_memclear_explicit(pk_packed, sizeof(pk_packed));
        return 1;
    }
    memset(ell132, 0, 132);
    return 0;
}

int secp521r1_ellsq_create(const secp521r1_context *ctx, unsigned char *ell132, const unsigned char *seckey66, const unsigned char *auxrnd32) {
    p521_ge p;
    p521_scalar seckey_scalar;
    p521_shake256 st;
    int ret;

    VERIFY_CHECK(ctx != NULL);
    ARG_CHECK(ell132 != NULL);
    memset(ell132, 0, 132);
    ARG_CHECK(p521_ecmult_gen_context_is_built(&ctx->ecmult_gen_ctx));
    ARG_CHECK(seckey66 != NULL);

    /* Compute public key in constant time, then declassify P (not CT in pubkey). */
    ret = secp521r1_ec_pubkey_create_helper(&ctx->ecmult_gen_ctx, &seckey_scalar, &p, seckey66);
    secp521r1_declassify(ctx, &p, sizeof(p));
    p521_fe_normalize_var(&p.x);
    p521_fe_normalize_var(&p.y);

    /* Absorb seckey66 and optional auxrnd32 in constant time and finalize Keccak-f[1600],
     * then declassify the finalized sponge state (PRF output, safe to use in VT loop). */
    p521_shake256_v4_init(&st, "ellsq/create", 12, 0);
    p521_shake256_v4_write_frame(&st, seckey66, 66);
    if (auxrnd32 != NULL) {
        p521_shake256_v4_write_frame(&st, auxrnd32, 32);
    }
    p521_shake256_finalize(&st);
    secp521r1_declassify(ctx, &st, sizeof(st));

    p521_ellsq_encode_ge_var(ell132, &p, &st);

    secp256k1_memczero(ell132, 132, !ret);
    p521_scalar_clear(&seckey_scalar);
    p521_ge_clear(&p);
    p521_shake256_clear(&st);

    return ret;
}

int secp521r1_ellsq_decode(const secp521r1_context *ctx, secp521r1_pubkey *pubkey, const unsigned char *ell132) {
    p521_ge p;

    VERIFY_CHECK(ctx != NULL);
    ARG_CHECK(pubkey != NULL);
    memset(pubkey, 0, sizeof(*pubkey));
    ARG_CHECK(ell132 != NULL);

    p521_ellsq_decode_ge_var(&p, ell132);
    secp521r1_pubkey_save(pubkey, &p);
    return 1;
}

static int p521_ellsq_xdh_hash_function_prefix(unsigned char *output, const unsigned char *x66, const unsigned char *ell_a132, const unsigned char *ell_b132, void *data) {
    p521_shake256 st;

    if (data == NULL) {
        return 0;
    }
    p521_shake256_initialize(&st);
    p521_shake256_write(&st, (const unsigned char *)data, 64);
    p521_shake256_write(&st, ell_a132, 132);
    p521_shake256_write(&st, ell_b132, 132);
    p521_shake256_write(&st, x66, 66);
    p521_shake256_finalize(&st);
    p521_shake256_squeeze(&st, output, 32);
    p521_shake256_clear(&st);
    return 1;
}

static int p521_ellsq_xdh_hash_function_bip324(unsigned char *output, const unsigned char *x66, const unsigned char *ell_a132, const unsigned char *ell_b132, void *data) {
    p521_shake256 st;

    (void)data;
    p521_shake256_v4_init(&st, "ellsq/bip324", 12, 32);
    p521_shake256_v4_write_frame(&st, ell_a132, 132);
    p521_shake256_v4_write_frame(&st, ell_b132, 132);
    p521_shake256_v4_write_frame(&st, x66, 66);
    p521_shake256_v4_finish(&st, output, 32);
    return 1;
}

const secp521r1_ellsq_xdh_hash_function secp521r1_ellsq_xdh_hash_function_prefix = p521_ellsq_xdh_hash_function_prefix;
const secp521r1_ellsq_xdh_hash_function secp521r1_ellsq_xdh_hash_function_bip324 = p521_ellsq_xdh_hash_function_bip324;

int secp521r1_ellsq_xdh(
    const secp521r1_context *ctx,
    unsigned char *output,
    const unsigned char *ell_a132,
    const unsigned char *ell_b132,
    const unsigned char *seckey66,
    int party,
    secp521r1_ellsq_xdh_hash_function hashfp,
    void *data
) {
    int ret = 0;
    int valid;
    p521_scalar s;
    p521_ge remote, shared;
    p521_gej shared_j;
    unsigned char sx[66];
    const unsigned char *theirs;

    VERIFY_CHECK(ctx != NULL);
    ARG_CHECK(output != NULL);
    ARG_CHECK(ell_a132 != NULL);
    ARG_CHECK(ell_b132 != NULL);
    ARG_CHECK(seckey66 != NULL);
    if (hashfp == NULL) {
        hashfp = secp521r1_ellsq_xdh_hash_function_bip324;
    }

    theirs = party ? ell_a132 : ell_b132;
    p521_ellsq_decode_ge_var(&remote, theirs);

    /* Load private key in constant time (using one if invalid). */
    valid = p521_scalar_set_b66_seckey(&s, seckey66);
    p521_scalar_cmov(&s, &p521_scalar_one, !valid);

    /* Compute shared point in constant time and extract canonical X coordinate. */
    p521_ecmult_const(&shared_j, &remote, &s);
    p521_ge_set_gej(&shared, &shared_j);
    p521_fe_normalize(&shared.x);
    p521_fe_get_bytes(sx, &shared.x);

    ret = hashfp(output, sx, ell_a132, ell_b132, data);

    secp256k1_memclear_explicit(sx, sizeof(sx));
    p521_ge_clear(&shared);
    p521_gej_clear(&shared_j);
    p521_scalar_clear(&s);

    return (int)(!!ret) & valid;
}

#endif /* P521_MODULE_ELLSQ_MAIN_H */
