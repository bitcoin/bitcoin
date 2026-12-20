/***********************************************************************
 * Copyright (c) 2018-2020 Andrew Poelstra, Jonas Nick                 *
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 ***********************************************************************/

#ifndef SECP521R1_MODULE_SCHNORRSIG_MAIN_H
#define SECP521R1_MODULE_SCHNORRSIG_MAIN_H

#include "../../../include/secp521r1_schnorrsig.h"

static void p521_schnorr_mask_secret(unsigned char *masked66, const p521_scalar *sk, const unsigned char *aux_rand32) {
    static const unsigned char zero32[32] = { 0 };
    unsigned char sk_buf[66], mask[66];
    p521_shake256 st;
    int i;

    p521_scalar_get_b66(sk_buf, sk);
    p521_shake256_v4_init(&st, "schnorr/aux", 11, 66);
    p521_shake256_v4_write_frame(&st, aux_rand32 != NULL ? aux_rand32 : zero32, 32);
    p521_shake256_v4_finish(&st, mask, 66);
    for (i = 0; i < 66; i++) {
        masked66[i] = (unsigned char)(sk_buf[i] ^ mask[i]);
    }
    secp256k1_memclear_explicit(sk_buf, sizeof(sk_buf));
    secp256k1_memclear_explicit(mask, sizeof(mask));
}

int secp521r1_schnorrsig_sign(const secp521r1_context *ctx, unsigned char *sig132, const unsigned char *msg, size_t msglen, const secp521r1_keypair *keypair, const unsigned char *aux_rand32) {
    p521_scalar sk, k, e, s;
    p521_ge pk, R;
    p521_gej Rj;
    unsigned char pk_enc[66], r_enc[66], masked[66], nonce_buf[66];
    p521_shake256 st;
    int ret = 1;

    VERIFY_CHECK(ctx != NULL);
    ARG_CHECK(p521_ecmult_gen_context_is_built(&ctx->ecmult_gen_ctx));
    ARG_CHECK(sig132 != NULL);
    ARG_CHECK(msg != NULL || msglen == 0);
    ARG_CHECK(keypair != NULL);

    if (!secp521r1_keypair_load(ctx, &sk, &pk, keypair)) {
        memset(sig132, 0, 132);
        return 0;
    }

    p521_eckey_pubkey_serialize_packed(&pk, pk_enc);
    p521_schnorr_mask_secret(masked, &sk, aux_rand32);

    p521_shake256_v4_init(&st, "schnorr/nonce", 13, 66);
    p521_shake256_v4_write_frame(&st, masked, 66);
    p521_shake256_v4_write_frame(&st, pk_enc, 66);
    p521_shake256_v4_write_frame(&st, msg, msglen);
    p521_shake256_v4_finish(&st, nonce_buf, 66);

    p521_scalar_set_b66_wide(&k, nonce_buf);
    ret &= !p521_scalar_is_zero(&k);
    secp521r1_declassify(ctx, &ret, sizeof(ret));
    if (ret) {
        p521_ecmult_gen(&ctx->ecmult_gen_ctx, &Rj, &k);
        p521_ge_set_gej(&R, &Rj);
        secp521r1_declassify(ctx, &R, sizeof(R));
        p521_eckey_pubkey_serialize_packed(&R, r_enc);
        p521_schnorr_challenge(&e, r_enc, pk_enc, msg, msglen);
        p521_scalar_mul(&s, &e, &sk);
        p521_scalar_add(&s, &s, &k);
        memcpy(sig132, r_enc, 66);
        p521_scalar_get_b66(sig132 + 66, &s);
        secp521r1_declassify(ctx, sig132, 132);

        /* Fault-attack countermeasure: verify produced signature before returning! */
        {
            secp521r1_pubkey pk_pub;
            secp521r1_pubkey_save(&pk_pub, &pk);
            secp521r1_declassify(ctx, &pk_pub, sizeof(pk_pub));
            ret = secp521r1_schnorrsig_verify(ctx, sig132, msg, msglen, &pk_pub);
        }
    }
    if (!ret) {
        memset(sig132, 0, 132);
    }

    p521_scalar_clear(&sk);
    p521_scalar_clear(&k);
    p521_scalar_clear(&e);
    p521_scalar_clear(&s);
    p521_gej_clear(&Rj);
    p521_ge_clear(&R);
    p521_ge_clear(&pk);
    secp256k1_memclear_explicit(masked, sizeof(masked));
    secp256k1_memclear_explicit(nonce_buf, sizeof(nonce_buf));
    secp256k1_memclear_explicit(pk_enc, sizeof(pk_enc));
    secp256k1_memclear_explicit(r_enc, sizeof(r_enc));
    return ret;
}

int secp521r1_schnorrsig_verify(const secp521r1_context *ctx, const unsigned char *sig132, const unsigned char *msg, size_t msglen, const secp521r1_pubkey *pubkey) {
    p521_ge R, P;
    p521_scalar s, e;
    unsigned char pk_enc[66];
    int overflow = 0;

    VERIFY_CHECK(ctx != NULL);
    ARG_CHECK(sig132 != NULL);
    ARG_CHECK(msg != NULL || msglen == 0);
    ARG_CHECK(pubkey != NULL);

    if (!p521_eckey_pubkey_parse_packed(&R, sig132)) {
        return 0;
    }
    p521_scalar_set_b66(&s, sig132 + 66, &overflow);
    if (overflow) {
        return 0;
    }
    if (!secp521r1_pubkey_load(ctx, &P, pubkey)) {
        return 0;
    }

    if (!p521_eckey_pubkey_serialize_packed(&P, pk_enc)) {
        return 0;
    }
    p521_schnorr_challenge(&e, sig132, pk_enc, msg, msglen);
    return p521_schnorr_verify_equation(&R, &P, &e, &s);
}

int secp521r1_adaptor_presign(const secp521r1_context *ctx, unsigned char *presig132, const unsigned char *msg, size_t msglen, const secp521r1_keypair *keypair, const secp521r1_pubkey *adaptor_point, const unsigned char *aux_rand32) {
    p521_scalar sk, k, e, z;
    p521_ge pk, T, R;
    p521_gej Rj;
    unsigned char pk_enc[66], t_enc[66], r_enc[66], masked[66], nonce_buf[66];
    p521_shake256 st;
    int ret = 1;

    VERIFY_CHECK(ctx != NULL);
    ARG_CHECK(p521_ecmult_gen_context_is_built(&ctx->ecmult_gen_ctx));
    ARG_CHECK(presig132 != NULL);
    ARG_CHECK(msg != NULL || msglen == 0);
    ARG_CHECK(keypair != NULL);
    ARG_CHECK(adaptor_point != NULL);

    if (!secp521r1_keypair_load(ctx, &sk, &pk, keypair) ||
        !secp521r1_pubkey_load(ctx, &T, adaptor_point)) {
        memset(presig132, 0, 132);
        p521_scalar_clear(&sk);
        return 0;
    }

    p521_eckey_pubkey_serialize_packed(&pk, pk_enc);
    p521_eckey_pubkey_serialize_packed(&T, t_enc);
    p521_schnorr_mask_secret(masked, &sk, aux_rand32);

    p521_shake256_v4_init(&st, "schnorr/adaptor/nonce", 21, 66);
    p521_shake256_v4_write_frame(&st, masked, 66);
    p521_shake256_v4_write_frame(&st, pk_enc, 66);
    p521_shake256_v4_write_frame(&st, t_enc, 66);
    p521_shake256_v4_write_frame(&st, msg, msglen);
    p521_shake256_v4_finish(&st, nonce_buf, 66);

    p521_scalar_set_b66_wide(&k, nonce_buf);
    ret &= !p521_scalar_is_zero(&k);
    secp521r1_declassify(ctx, &ret, sizeof(ret));
    if (ret) {
        p521_ecmult_gen(&ctx->ecmult_gen_ctx, &Rj, &k);
        p521_gej_add_ge(&Rj, &Rj, &T); /* R = k*G + T */
        ret = !p521_gej_is_infinity(&Rj);
        secp521r1_declassify(ctx, &ret, sizeof(ret));
    }
    if (ret) {
        p521_ge_set_gej(&R, &Rj);
        secp521r1_declassify(ctx, &R, sizeof(R));
        if (p521_ge_eq_var(&R, &T)) {
            ret = 0;
        }
    }
    if (ret) {
        p521_eckey_pubkey_serialize_packed(&R, r_enc);
        p521_schnorr_challenge(&e, r_enc, pk_enc, msg, msglen);
        p521_scalar_mul(&z, &e, &sk);
        p521_scalar_add(&z, &z, &k);
        memcpy(presig132, r_enc, 66);
        p521_scalar_get_b66(presig132 + 66, &z);
        secp521r1_declassify(ctx, presig132, 132);
        {
            secp521r1_pubkey pk_pub;
            secp521r1_pubkey_save(&pk_pub, &pk);
            secp521r1_declassify(ctx, &pk_pub, sizeof(pk_pub));
            ret = secp521r1_adaptor_preverify(ctx, presig132, msg, msglen, &pk_pub, adaptor_point);
        }
    }
    if (!ret) {
        memset(presig132, 0, 132);
    }

    p521_scalar_clear(&sk);
    p521_scalar_clear(&k);
    p521_scalar_clear(&e);
    p521_scalar_clear(&z);
    p521_gej_clear(&Rj);
    p521_ge_clear(&R);
    p521_ge_clear(&pk);
    p521_ge_clear(&T);
    secp256k1_memclear_explicit(masked, sizeof(masked));
    secp256k1_memclear_explicit(nonce_buf, sizeof(nonce_buf));
    secp256k1_memclear_explicit(pk_enc, sizeof(pk_enc));
    secp256k1_memclear_explicit(t_enc, sizeof(t_enc));
    secp256k1_memclear_explicit(r_enc, sizeof(r_enc));
    return ret;
}

int secp521r1_adaptor_preverify(const secp521r1_context *ctx, const unsigned char *presig132, const unsigned char *msg, size_t msglen, const secp521r1_pubkey *pubkey, const secp521r1_pubkey *adaptor_point) {
    p521_ge R, P, T, neg_T, R_minus_T;
    p521_gej Rj;
    p521_scalar z, e;
    unsigned char pk_enc[66];
    int overflow = 0;

    VERIFY_CHECK(ctx != NULL);
    ARG_CHECK(presig132 != NULL);
    ARG_CHECK(msg != NULL || msglen == 0);
    ARG_CHECK(pubkey != NULL);
    ARG_CHECK(adaptor_point != NULL);

    if (!p521_eckey_pubkey_parse_packed(&R, presig132)) {
        return 0;
    }
    p521_scalar_set_b66(&z, presig132 + 66, &overflow);
    if (overflow) {
        return 0;
    }
    if (!secp521r1_pubkey_load(ctx, &P, pubkey) ||
        !secp521r1_pubkey_load(ctx, &T, adaptor_point)) {
        return 0;
    }
    /* Compute R - T; rejects R == T (result is infinity). */
    p521_ge_neg(&neg_T, &T);
    p521_gej_set_ge(&Rj, &R);
    p521_gej_add_ge_var(&Rj, &Rj, &neg_T, NULL);
    if (p521_gej_is_infinity(&Rj)) {
        return 0;
    }
    p521_ge_set_gej_var(&R_minus_T, &Rj);

    if (!p521_eckey_pubkey_serialize_packed(&P, pk_enc)) {
        return 0;
    }
    p521_schnorr_challenge(&e, presig132, pk_enc, msg, msglen);
    return p521_schnorr_verify_equation(&R_minus_T, &P, &e, &z);
}

int secp521r1_adaptor_adapt(const secp521r1_context *ctx, unsigned char *sig132, const unsigned char *presig132, const unsigned char *adaptor_secret66) {
    p521_scalar z, t, s;
    int overflow = 0;
    int valid;

    VERIFY_CHECK(ctx != NULL);
    ARG_CHECK(sig132 != NULL);
    ARG_CHECK(presig132 != NULL);
    ARG_CHECK(adaptor_secret66 != NULL);

    p521_scalar_set_b66(&z, presig132 + 66, &overflow);
    valid = (int)(!overflow) & p521_scalar_set_b66_seckey(&t, adaptor_secret66);
    /* Note: in Schnorr (BIP 340 / libp521/v4), 0 <= s < n (including s == 0) is valid. */
    p521_scalar_add(&s, &z, &t);

    memmove(sig132, presig132, 66);
    p521_scalar_get_b66(sig132 + 66, &s);
    secp256k1_memczero(sig132, 132, !valid);

    p521_scalar_clear(&z);
    p521_scalar_clear(&t);
    p521_scalar_clear(&s);
    return valid;
}

int secp521r1_adaptor_extract(const secp521r1_context *ctx, unsigned char *adaptor_secret66, const unsigned char *sig132, const unsigned char *presig132, const secp521r1_pubkey *adaptor_point) {
    p521_scalar s, z, t;
    p521_ge T;
    int ov1 = 0, ov2 = 0;
    int ok, r_eq;
    unsigned char diff = 0;
    size_t i;

    VERIFY_CHECK(ctx != NULL);
    ARG_CHECK(adaptor_secret66 != NULL);
    memset(adaptor_secret66, 0, 66);
    ARG_CHECK(sig132 != NULL);
    ARG_CHECK(presig132 != NULL);
    if (adaptor_point != NULL) {
        ARG_CHECK(p521_ecmult_gen_context_is_built(&ctx->ecmult_gen_ctx));
        if (!secp521r1_pubkey_load(ctx, &T, adaptor_point)) {
            return 0;
        }
    }

    /* Nonce commitments R must match (constant time compare + declassify boolean). */
    for (i = 0; i < 66; i++) {
        diff |= (unsigned char)(sig132[i] ^ presig132[i]);
    }
    r_eq = (diff == 0);
    secp521r1_declassify(ctx, &r_eq, sizeof(r_eq));
    if (!r_eq) {
        return 0;
    }
    p521_scalar_set_b66(&s, sig132 + 66, &ov1);
    p521_scalar_set_b66(&z, presig132 + 66, &ov2);
    p521_scalar_negate(&z, &z);
    p521_scalar_add(&t, &s, &z);
    ok = (int)(!ov1) & (int)(!ov2) & (int)(!p521_scalar_is_zero(&t));

    if (adaptor_point != NULL) {
        p521_ge check_T;
        p521_gej check_Tj;
        p521_scalar t_eff = t;
        /* Constant-time multiplication of secret t (never leaks t via timing/cache!). */
        p521_scalar_cmov(&t_eff, &p521_scalar_one, !ok);
        p521_ecmult_gen(&ctx->ecmult_gen_ctx, &check_Tj, &t_eff);
        p521_ge_set_gej(&check_T, &check_Tj);
        p521_fe_normalize(&check_T.x);
        p521_fe_normalize(&check_T.y);
        p521_fe_normalize(&T.x);
        p521_fe_normalize(&T.y);
        ok &= p521_fe_equal(&check_T.x, &T.x) & p521_fe_equal(&check_T.y, &T.y);
        p521_scalar_clear(&t_eff);
        p521_gej_clear(&check_Tj);
        p521_ge_clear(&check_T);
        p521_ge_clear(&T);
    }

    p521_scalar_get_b66(adaptor_secret66, &t);
    secp256k1_memczero(adaptor_secret66, 66, !ok);
    secp521r1_declassify(ctx, &ok, sizeof(ok));

    p521_scalar_clear(&s);
    p521_scalar_clear(&z);
    p521_scalar_clear(&t);
    return ok;
}

#endif /* SECP521R1_MODULE_SCHNORRSIG_MAIN_H */
