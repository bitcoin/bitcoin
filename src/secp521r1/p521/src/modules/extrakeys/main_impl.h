/***********************************************************************
 * Copyright (c) 2020 Jonas Nick                                       *
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 ***********************************************************************/

#ifndef SECP521R1_MODULE_EXTRAKEYS_MAIN_H
#define SECP521R1_MODULE_EXTRAKEYS_MAIN_H

#include "../../../include/secp521r1_extrakeys.h"

/* Load secret scalar (optional, may be NULL) and public point from keypair.
 * On failure, *sk (if non-NULL) is cleared and *pk is left unspecified;
 * callers must not read *pk when this function returns 0. */
static int secp521r1_keypair_load(const secp521r1_context *ctx, p521_scalar *sk, p521_ge *pk, const secp521r1_keypair *keypair) {
    secp521r1_pubkey pub;
    int ret;

    memcpy(&pub.data[0], &keypair->data[66], 132);
    /* Public key half of a keypair is public; declassify before variable-time validation. */
    secp521r1_declassify(ctx, &pub, sizeof(pub));
    ret = secp521r1_pubkey_load(ctx, pk, &pub);
    if (!ret) {
        if (sk != NULL) {
            p521_scalar_clear(sk);
        }
        return 0;
    }
    if (sk != NULL) {
        int sk_ok = p521_scalar_set_b66_seckey(sk, keypair->data);
        secp521r1_declassify(ctx, &sk_ok, sizeof(sk_ok));
        if (!sk_ok) {
            p521_scalar_clear(sk);
            ARG_CHECK(0);
        }
    }
    return 1;
}

int secp521r1_keypair_create(const secp521r1_context *ctx, secp521r1_keypair *keypair, const unsigned char *seckey66) {
    p521_ge pk;
    p521_scalar sk;
    secp521r1_pubkey pub;
    int ret;

    VERIFY_CHECK(ctx != NULL);
    ARG_CHECK(keypair != NULL);
    memset(keypair, 0, sizeof(*keypair));
    ARG_CHECK(p521_ecmult_gen_context_is_built(&ctx->ecmult_gen_ctx));
    ARG_CHECK(seckey66 != NULL);

    ret = secp521r1_ec_pubkey_create_helper(&ctx->ecmult_gen_ctx, &sk, &pk, seckey66);
    secp521r1_pubkey_save(&pub, &pk);
    memcpy(&keypair->data[0], seckey66, 66);
    memcpy(&keypair->data[66], &pub.data[0], 132);
    secp256k1_memczero(keypair->data, sizeof(keypair->data), !ret);

    p521_scalar_clear(&sk);
    p521_ge_clear(&pk);
    secp256k1_memclear_explicit(&pub, sizeof(pub));
    return ret;
}

int secp521r1_keypair_sec(const secp521r1_context *ctx, unsigned char *seckey66, const secp521r1_keypair *keypair) {
    VERIFY_CHECK(ctx != NULL);
    ARG_CHECK(seckey66 != NULL);
    memset(seckey66, 0, 66);
    ARG_CHECK(keypair != NULL);
    memcpy(seckey66, &keypair->data[0], 66);
    return 1;
}

int secp521r1_keypair_pub(const secp521r1_context *ctx, secp521r1_pubkey *pubkey, const secp521r1_keypair *keypair) {
    VERIFY_CHECK(ctx != NULL);
    ARG_CHECK(pubkey != NULL);
    memset(pubkey, 0, sizeof(*pubkey));
    ARG_CHECK(keypair != NULL);
    memcpy(pubkey->data, &keypair->data[66], 132);
    return 1;
}

int secp521r1_keypair_tweak_add(const secp521r1_context *ctx, secp521r1_keypair *keypair, const unsigned char *tweak66) {
    p521_ge pk;
    p521_scalar sk;
    secp521r1_pubkey pub;
    int ret;

    VERIFY_CHECK(ctx != NULL);
    ARG_CHECK(keypair != NULL);
    ARG_CHECK(tweak66 != NULL);

    ret = secp521r1_keypair_load(ctx, &sk, &pk, keypair);
    memset(keypair, 0, sizeof(*keypair));
    if (!ret) {
        p521_scalar_clear(&sk);
        p521_ge_clear(&pk);
        return 0;
    }
    ret = secp521r1_ec_seckey_tweak_add_helper(&sk, tweak66);
    if (p521_ecmult_gen_context_is_built(&ctx->ecmult_gen_ctx)) {
        /* Constant-time in both sk and tweak66 via ecmult_gen on tweaked secret. */
        p521_gej pj;
        p521_scalar_cmov(&sk, &p521_scalar_one, !ret);
        p521_ecmult_gen(&ctx->ecmult_gen_ctx, &pj, &sk);
        p521_ge_set_gej(&pk, &pj);
        p521_gej_clear(&pj);
        p521_scalar_get_b66(&keypair->data[0], &sk);
        secp521r1_pubkey_save(&pub, &pk);
        memcpy(&keypair->data[66], &pub.data[0], 132);
        secp256k1_memczero(keypair->data, sizeof(keypair->data), !ret);
        secp521r1_declassify(ctx, &ret, sizeof(ret));
    } else {
        secp521r1_declassify(ctx, &ret, sizeof(ret));
        if (ret) {
            ret = secp521r1_ec_pubkey_tweak_add_helper(&pk, tweak66);
        }
        if (ret) {
            p521_scalar_get_b66(&keypair->data[0], &sk);
            secp521r1_pubkey_save(&pub, &pk);
            memcpy(&keypair->data[66], &pub.data[0], 132);
        }
    }
    p521_scalar_clear(&sk);
    p521_ge_clear(&pk);
    secp256k1_memclear_explicit(&pub, sizeof(pub));
    return ret;
}

#endif /* SECP521R1_MODULE_EXTRAKEYS_MAIN_H */
