/***********************************************************************
 * Copyright (c) 2020 Gregory Maxwell                                  *
 * Copyright (c) 2026 libsecp521r1 contributors                        *
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 ***********************************************************************/

/* Constant-time verification harness for libsecp521r1 using Valgrind memcheck
 * or MemorySanitizer (via upstream's checkmem.h). Compile with -DVALGRIND
 * (or -fsanitize=memory), then run under valgrind --error-exitcode=42. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ENABLE_MODULE_ECDH 1
#define ENABLE_MODULE_RECOVERY 1
#define ENABLE_MODULE_EXTRAKEYS 1
#define ENABLE_MODULE_HD 1
#define ENABLE_MODULE_SCHNORRSIG 1
#define ENABLE_MODULE_MUSIG 1
#define ENABLE_MODULE_SILENTPAYMENTS 1
#define ENABLE_MODULE_ELLSQ 1

#include "p521_impl.h"

#if !SECP256K1_CHECKMEM_ENABLED
#  error "This tool cannot be compiled without memory-checking interface (valgrind or msan)"
#endif

static void run_modinv_ctime_tests(void) {
    unsigned char buf[66];
    p521_fe a, inv, prod, one;
    int i, ok;

    for (i = 0; i < 66; i++) {
        buf[i] = (unsigned char)(i + 65);
    }
    buf[0] &= 0x01;
    ok = p521_fe_set_bytes_limit(&a, buf);
    CHECK(ok);

    /* Constant-time field inversion (modinv64 / modinv32 on p). */
    SECP256K1_CHECKMEM_UNDEFINE(&a, sizeof(a));
    p521_fe_inv(&inv, &a);
    SECP256K1_CHECKMEM_DEFINE(&a, sizeof(a));
    SECP256K1_CHECKMEM_DEFINE(&inv, sizeof(inv));
    p521_fe_mul(&prod, &a, &inv);
    p521_fe_set_int(&one, 1);
    CHECK(p521_fe_equal(&prod, &one));

    /* Constant-time inversion of 0. */
    p521_fe_set_int(&a, 0);
    SECP256K1_CHECKMEM_UNDEFINE(&a, sizeof(a));
    p521_fe_inv(&inv, &a);
    SECP256K1_CHECKMEM_DEFINE(&inv, sizeof(inv));
    CHECK(p521_fe_normalizes_to_zero(&inv));
}

static void run_field_scalar_group_ctime_tests(void) {
    unsigned char buf[66], buf2[66];
    p521_fe fe;
    p521_scalar a, b, r;
    int i, ok, over, flag, low;

    for (i = 0; i < 66; i++) {
        buf[i] = (unsigned char)(i + 17);
        buf2[i] = (unsigned char)(255 - i);
    }
    buf[0] &= 0x01;
    buf2[0] &= 0x01;

    /* Constant-time field parsing (limit and mod), including >= p. */
    SECP256K1_CHECKMEM_UNDEFINE(buf, sizeof(buf));
    ok = p521_fe_set_bytes_limit(&fe, buf);
    SECP256K1_CHECKMEM_DEFINE(&ok, sizeof(ok));
    CHECK(ok);
    p521_fe_set_bytes_mod(&fe, buf);
    SECP256K1_CHECKMEM_DEFINE(&fe, sizeof(fe));
    SECP256K1_CHECKMEM_DEFINE(buf, sizeof(buf));
    {
        unsigned char over_buf[66];
        memset(over_buf, 0xff, sizeof(over_buf));
        SECP256K1_CHECKMEM_UNDEFINE(over_buf, sizeof(over_buf));
        ok = p521_fe_set_bytes_limit(&fe, over_buf);
        SECP256K1_CHECKMEM_DEFINE(&ok, sizeof(ok));
        CHECK(!ok);
        p521_fe_set_bytes_mod(&fe, over_buf);
        SECP256K1_CHECKMEM_DEFINE(&fe, sizeof(fe));
    }

    /* Constant-time scalar arithmetic, inversion, wide reduction, bit ops. */
    SECP256K1_CHECKMEM_UNDEFINE(buf, sizeof(buf));
    SECP256K1_CHECKMEM_UNDEFINE(buf2, sizeof(buf2));
    p521_scalar_set_b66(&a, buf, &over);
    p521_scalar_set_b66(&b, buf2, &over);
    p521_scalar_set_b66_wide(&r, buf);
    p521_scalar_add(&r, &a, &b);
    p521_scalar_mul(&r, &a, &b);
    p521_scalar_negate(&r, &a);
    flag = (int)(buf[65] & 1);
    p521_scalar_cond_negate(&r, flag);
    p521_scalar_half(&r, &a);
    p521_scalar_set_int(&r, 1);
    p521_scalar_cadd_bit(&r, 130, flag);
    r = a;
    low = p521_scalar_shr_int(&r, 7);
    SECP256K1_CHECKMEM_DEFINE(&low, sizeof(low));
    p521_scalar_inverse(&r, &a);
    SECP256K1_CHECKMEM_DEFINE(&a, sizeof(a));
    SECP256K1_CHECKMEM_DEFINE(&b, sizeof(b));
    SECP256K1_CHECKMEM_DEFINE(&r, sizeof(r));
    SECP256K1_CHECKMEM_DEFINE(buf, sizeof(buf));
    SECP256K1_CHECKMEM_DEFINE(buf2, sizeof(buf2));

    /* Constant-time unified Brier-Joye group addition & doubling (a = -3). */
    {
        p521_gej gj, res;
        p521_ge g = p521_ge_const_g;
        p521_gej_set_ge(&gj, &g);
        SECP256K1_CHECKMEM_UNDEFINE(&gj, sizeof(gj));
        SECP256K1_CHECKMEM_UNDEFINE(&g.x, sizeof(g.x));
        SECP256K1_CHECKMEM_UNDEFINE(&g.y, sizeof(g.y));
        p521_gej_double(&res, &gj);
        p521_gej_add_ge(&res, &res, &g);
        p521_gej_add_ge(&res, &gj, &g); /* P + P degenerate path */
        SECP256K1_CHECKMEM_DEFINE(&res, sizeof(res));
        CHECK(!p521_gej_is_infinity(&res));
    }

    /* Constant-time ecmult_const (Hamburg signed-digit 5-bit windows). */
    {
        p521_gej rj;
        p521_ge g = p521_ge_const_g;
        SECP256K1_CHECKMEM_UNDEFINE(&a, sizeof(a));
        p521_ecmult_const(&rj, &g, &a);
        SECP256K1_CHECKMEM_DEFINE(&rj, sizeof(rj));
        CHECK(!p521_gej_is_infinity(&rj));
    }
}

static void run_api_ctime_tests(secp521r1_context *ctx) {
    unsigned char key[66], key2[66], msg64[64], msg32[32], aux32[32], tweak[66], out64[64], sig132[132];
    secp521r1_pubkey pk, pk2;
    secp521r1_ecdsa_signature sig;
    secp521r1_ecdsa_recoverable_signature rsig;
    secp521r1_keypair kp;
    int i, ret;

    for (i = 0; i < 66; i++) {
        key[i] = (unsigned char)(i + 1);
        key2[i] = (unsigned char)(i + 100);
        tweak[i] = (unsigned char)(i + 50);
    }
    key[0] = 0;
    key2[0] = 0;
    tweak[0] = 0;
    for (i = 0; i < 64; i++) msg64[i] = (unsigned char)(i * 3 + 7);
    for (i = 0; i < 32; i++) {
        msg32[i] = (unsigned char)(i * 5 + 11);
        aux32[i] = (unsigned char)(i * 13 + 29);
    }

    /* 1. context_randomize */
    SECP256K1_CHECKMEM_UNDEFINE(aux32, sizeof(aux32));
    ret = secp521r1_context_randomize(ctx, aux32);
    SECP256K1_CHECKMEM_DEFINE(&ret, sizeof(ret));
    SECP256K1_CHECKMEM_DEFINE(aux32, sizeof(aux32));
    CHECK(ret == 1);

    /* 2. ec_seckey_verify, ec_pubkey_create, ec_seckey_negate, ec_seckey_tweak_{add,mul} */
    SECP256K1_CHECKMEM_UNDEFINE(key, sizeof(key));
    ret = secp521r1_ec_seckey_verify(ctx, key);
    SECP256K1_CHECKMEM_DEFINE(&ret, sizeof(ret));
    CHECK(ret == 1);

    ret = secp521r1_ec_pubkey_create(ctx, &pk, key);
    SECP256K1_CHECKMEM_DEFINE(&ret, sizeof(ret));
    SECP256K1_CHECKMEM_DEFINE(&pk, sizeof(pk));
    CHECK(ret == 1);

    {
        unsigned char ktmp[66];
        memcpy(ktmp, key, 66);
        SECP256K1_CHECKMEM_UNDEFINE(ktmp, 66);
        SECP256K1_CHECKMEM_UNDEFINE(tweak, 66);
        ret = secp521r1_ec_seckey_negate(ctx, ktmp);
        SECP256K1_CHECKMEM_DEFINE(&ret, sizeof(ret));
        CHECK(ret == 1);
        ret = secp521r1_ec_seckey_tweak_add(ctx, ktmp, tweak);
        SECP256K1_CHECKMEM_DEFINE(&ret, sizeof(ret));
        CHECK(ret == 1);
        ret = secp521r1_ec_seckey_tweak_mul(ctx, ktmp, tweak);
        SECP256K1_CHECKMEM_DEFINE(&ret, sizeof(ret));
        CHECK(ret == 1);
        SECP256K1_CHECKMEM_DEFINE(tweak, 66);
    }

    /* 3. ecdsa_sign & ecdsa_sign_recoverable (constant time in seckey) */
    SECP256K1_CHECKMEM_UNDEFINE(key, sizeof(key));
    ret = secp521r1_ecdsa_sign(ctx, &sig, msg64, key, NULL, NULL);
    SECP256K1_CHECKMEM_DEFINE(&ret, sizeof(ret));
    SECP256K1_CHECKMEM_DEFINE(&sig, sizeof(sig));
    CHECK(ret == 1);
    CHECK(secp521r1_ecdsa_verify(ctx, &sig, msg64, &pk) == 1);

    SECP256K1_CHECKMEM_UNDEFINE(key, sizeof(key));
    ret = secp521r1_ecdsa_sign_recoverable(ctx, &rsig, msg64, key, NULL, NULL);
    SECP256K1_CHECKMEM_DEFINE(&ret, sizeof(ret));
    SECP256K1_CHECKMEM_DEFINE(&rsig, sizeof(rsig));
    CHECK(ret == 1);

    /* 4. ecdh */
    CHECK(secp521r1_ec_pubkey_create(ctx, &pk2, key2) == 1);
    SECP256K1_CHECKMEM_DEFINE(&pk2, sizeof(pk2));
    SECP256K1_CHECKMEM_UNDEFINE(key, sizeof(key));
    ret = secp521r1_ecdh(ctx, out64, &pk2, key, NULL, NULL);
    SECP256K1_CHECKMEM_DEFINE(&ret, sizeof(ret));
    SECP256K1_CHECKMEM_DEFINE(out64, sizeof(out64));
    CHECK(ret == 1);

    /* 5. keypair_create, keypair_tweak_add, schnorrsig_sign, adaptor_presign */
    SECP256K1_CHECKMEM_UNDEFINE(key, sizeof(key));
    ret = secp521r1_keypair_create(ctx, &kp, key);
    SECP256K1_CHECKMEM_DEFINE(&ret, sizeof(ret));
    CHECK(ret == 1);

    SECP256K1_CHECKMEM_UNDEFINE(aux32, sizeof(aux32));
    ret = secp521r1_schnorrsig_sign(ctx, sig132, msg32, sizeof(msg32), &kp, aux32);
    SECP256K1_CHECKMEM_DEFINE(&ret, sizeof(ret));
    SECP256K1_CHECKMEM_DEFINE(sig132, sizeof(sig132));
    SECP256K1_CHECKMEM_DEFINE(aux32, sizeof(aux32));
    CHECK(ret == 1);
    CHECK(secp521r1_schnorrsig_verify(ctx, sig132, msg32, sizeof(msg32), &pk) == 1);

    {
        unsigned char presig[132], adap_sig[132];
        SECP256K1_CHECKMEM_UNDEFINE(aux32, sizeof(aux32));
        ret = secp521r1_adaptor_presign(ctx, presig, msg32, sizeof(msg32), &kp, &pk2, aux32);
        SECP256K1_CHECKMEM_DEFINE(&ret, sizeof(ret));
        SECP256K1_CHECKMEM_DEFINE(presig, sizeof(presig));
        SECP256K1_CHECKMEM_DEFINE(aux32, sizeof(aux32));
        CHECK(ret == 1);

        SECP256K1_CHECKMEM_UNDEFINE(key2, sizeof(key2));
        ret = secp521r1_adaptor_adapt(ctx, adap_sig, presig, key2);
        SECP256K1_CHECKMEM_DEFINE(&ret, sizeof(ret));
        SECP256K1_CHECKMEM_DEFINE(adap_sig, sizeof(adap_sig));
        SECP256K1_CHECKMEM_DEFINE(key2, sizeof(key2));
        CHECK(ret == 1);

        {
            unsigned char extracted[66];
            SECP256K1_CHECKMEM_UNDEFINE(adap_sig, sizeof(adap_sig));
            SECP256K1_CHECKMEM_UNDEFINE(presig, sizeof(presig));
            ret = secp521r1_adaptor_extract(ctx, extracted, adap_sig, presig, &pk2);
            SECP256K1_CHECKMEM_DEFINE(&ret, sizeof(ret));
            SECP256K1_CHECKMEM_DEFINE(extracted, sizeof(extracted));
            CHECK(ret == 1 && memcmp(extracted, key2, 66) == 0);

            /* Mismatched adaptor point must also reject in constant time. */
            ret = secp521r1_adaptor_extract(ctx, extracted, adap_sig, presig, &pk);
            SECP256K1_CHECKMEM_DEFINE(&ret, sizeof(ret));
            SECP256K1_CHECKMEM_DEFINE(extracted, sizeof(extracted));
            SECP256K1_CHECKMEM_DEFINE(adap_sig, sizeof(adap_sig));
            SECP256K1_CHECKMEM_DEFINE(presig, sizeof(presig));
            CHECK(ret == 0);
        }
    }

    {
        secp521r1_keypair kp_t = kp;
        unsigned char sk_out[66];
        SECP256K1_CHECKMEM_UNDEFINE(&kp_t, sizeof(kp_t));
        ret = secp521r1_keypair_sec(ctx, sk_out, &kp_t);
        SECP256K1_CHECKMEM_DEFINE(&ret, sizeof(ret));
        SECP256K1_CHECKMEM_DEFINE(sk_out, sizeof(sk_out));
        CHECK(ret == 1);

        SECP256K1_CHECKMEM_UNDEFINE(tweak, sizeof(tweak));
        ret = secp521r1_keypair_tweak_add(ctx, &kp_t, tweak);
        SECP256K1_CHECKMEM_DEFINE(&ret, sizeof(ret));
        SECP256K1_CHECKMEM_DEFINE(tweak, sizeof(tweak));
        CHECK(ret == 1);
    }

    /* 6. HD master, xpub_from_xpriv, derive_priv */
    {
        unsigned char seed[64];
        secp521r1_hd_xpriv m, ch;
        secp521r1_hd_xpub mp;
        for (i = 0; i < 64; i++) seed[i] = (unsigned char)i;
        SECP256K1_CHECKMEM_UNDEFINE(seed, sizeof(seed));
        ret = secp521r1_hd_master(ctx, &m, seed, sizeof(seed));
        SECP256K1_CHECKMEM_DEFINE(&ret, sizeof(ret));
        SECP256K1_CHECKMEM_DEFINE(seed, sizeof(seed));
        CHECK(ret == 1);

        ret = secp521r1_hd_xpub_from_xpriv(ctx, &mp, &m);
        SECP256K1_CHECKMEM_DEFINE(&ret, sizeof(ret));
        SECP256K1_CHECKMEM_DEFINE(&mp, sizeof(mp));
        CHECK(ret == 1);

        ret = secp521r1_hd_derive_priv(ctx, &ch, &m, (unsigned int)SECP521R1_HD_HARDENED_BIT | 7U);
        SECP256K1_CHECKMEM_DEFINE(&ret, sizeof(ret));
        CHECK(ret == 1);
    }

    /* 7. MuSig2 nonce_gen + partial_sign */
    {
        const secp521r1_pubkey *pks[2];
        secp521r1_musig_keyagg_cache cache;
        secp521r1_pubkey agg_pk;
        secp521r1_musig_secnonce sn1, sn2;
        secp521r1_musig_pubnonce pn1, pn2;
        const secp521r1_musig_pubnonce *pns[2];
        secp521r1_musig_aggnonce aggn;
        secp521r1_musig_session sess;
        secp521r1_musig_partial_sig psig;
        unsigned char sr1[32], sr2[32];

        pks[0] = &pk; pks[1] = &pk2;
        CHECK(secp521r1_musig_pubkey_agg(ctx, &agg_pk, &cache, pks, 2) == 1);
        memset(sr1, 0x11, 32); memset(sr2, 0x22, 32);

        SECP256K1_CHECKMEM_UNDEFINE(sr1, 32);
        SECP256K1_CHECKMEM_UNDEFINE(key, 66);
        ret = secp521r1_musig_nonce_gen(ctx, &sn1, &pn1, sr1, key, &pk, msg32, sizeof(msg32), &cache);
        SECP256K1_CHECKMEM_DEFINE(&ret, sizeof(ret));
        SECP256K1_CHECKMEM_DEFINE(&pn1, sizeof(pn1));
        CHECK(ret == 1);

        CHECK(secp521r1_musig_nonce_gen(ctx, &sn2, &pn2, sr2, key2, &pk2, msg32, sizeof(msg32), &cache) == 1);
        pns[0] = &pn1; pns[1] = &pn2;
        CHECK(secp521r1_musig_nonce_agg(ctx, &aggn, pns, 2) == 1);
        CHECK(secp521r1_musig_nonce_process(ctx, &sess, &aggn, msg32, sizeof(msg32), &cache, NULL) == 1);

        ret = secp521r1_musig_partial_sign(ctx, &psig, &sn1, &kp, &cache, &sess);
        SECP256K1_CHECKMEM_DEFINE(&ret, sizeof(ret));
        SECP256K1_CHECKMEM_DEFINE(&psig, sizeof(psig));
        CHECK(ret == 1);

        /* Counter-based nonce generation (tainted keypair + extra_input32). */
        {
            secp521r1_musig_secnonce snc;
            secp521r1_musig_pubnonce pnc;
            unsigned char extra32[32];
            memset(extra32, 0x77, sizeof(extra32));
            SECP256K1_CHECKMEM_UNDEFINE(&kp, sizeof(kp));
            SECP256K1_CHECKMEM_UNDEFINE(extra32, sizeof(extra32));
            ret = secp521r1_musig_nonce_gen_counter(ctx, &snc, &pnc, 42ULL, &kp, msg32, sizeof(msg32), &cache, extra32);
            SECP256K1_CHECKMEM_DEFINE(&ret, sizeof(ret));
            SECP256K1_CHECKMEM_DEFINE(&pnc, sizeof(pnc));
            SECP256K1_CHECKMEM_DEFINE(&kp, sizeof(kp));
            SECP256K1_CHECKMEM_DEFINE(extra32, sizeof(extra32));
            CHECK(ret == 1);
            /* Zero secret nonce */
            memset(&snc, 0, sizeof(snc));
        }
    }

    /* 8. Silent Payments label_create, sender_create_outputs, recipient_scan_outputs */
    {
        secp521r1_silentpayments_label lbl;
        unsigned char ltweak[66], outpoint[36];
        secp521r1_silentpayments_recipient rec;
        const secp521r1_silentpayments_recipient *recs[1];
        secp521r1_pubkey gen_out;
        secp521r1_pubkey *gen_outs[1];
        const unsigned char *sks[1];
        secp521r1_silentpayments_prevouts_summary ps;
        const secp521r1_pubkey *inp_pks[1];
        const secp521r1_pubkey *tx_outs[1];
        secp521r1_silentpayments_found_output fo;
        secp521r1_silentpayments_found_output *fos[1];
        uint32_t n_found = 0;

        memset(outpoint, 0x33, sizeof(outpoint));
        SECP256K1_CHECKMEM_UNDEFINE(key2, 66);
        ret = secp521r1_silentpayments_recipient_label_create(ctx, &lbl, ltweak, key2, 1);
        SECP256K1_CHECKMEM_DEFINE(&ret, sizeof(ret));
        SECP256K1_CHECKMEM_DEFINE(ltweak, 66);
        CHECK(ret == 1);

        rec.scan_pubkey = pk2;
        rec.spend_pubkey = pk;
        rec.index = 0;
        recs[0] = &rec;
        gen_outs[0] = &gen_out;
        sks[0] = key;
        SECP256K1_CHECKMEM_UNDEFINE(key, 66);
        ret = secp521r1_silentpayments_sender_create_outputs(ctx, gen_outs, recs, 1, outpoint, NULL, 0, sks, 1);
        SECP256K1_CHECKMEM_DEFINE(&ret, sizeof(ret));
        SECP256K1_CHECKMEM_DEFINE(&gen_out, sizeof(gen_out));
        CHECK(ret == 1);

        inp_pks[0] = &pk;
        CHECK(secp521r1_silentpayments_recipient_prevouts_summary_create(ctx, &ps, outpoint, inp_pks, 1) == 1);
        tx_outs[0] = &gen_out;
        fos[0] = &fo;
        SECP256K1_CHECKMEM_UNDEFINE(key2, 66);
        ret = secp521r1_silentpayments_recipient_scan_outputs(ctx, fos, &n_found, tx_outs, 1, key2, &ps, &pk, NULL, NULL);
        SECP256K1_CHECKMEM_DEFINE(&ret, sizeof(ret));
        SECP256K1_CHECKMEM_DEFINE(&n_found, sizeof(n_found));
        SECP256K1_CHECKMEM_DEFINE(&fo, sizeof(fo));
        SECP256K1_CHECKMEM_DEFINE(key2, 66);
        CHECK(ret == 1 && n_found == 1);
    }

    /* 9. ElligatorSquared create & xdh */
    {
        unsigned char ell_a[132], ell_b[132], sh_a[32];
        SECP256K1_CHECKMEM_UNDEFINE(key, 66);
        SECP256K1_CHECKMEM_UNDEFINE(aux32, 32);
        ret = secp521r1_ellsq_create(ctx, ell_a, key, aux32);
        SECP256K1_CHECKMEM_DEFINE(&ret, sizeof(ret));
        SECP256K1_CHECKMEM_DEFINE(ell_a, 132);
        SECP256K1_CHECKMEM_DEFINE(aux32, 32);
        CHECK(ret == 1);

        CHECK(secp521r1_ellsq_create(ctx, ell_b, key2, NULL) == 1);
        SECP256K1_CHECKMEM_UNDEFINE(key, 66);
        ret = secp521r1_ellsq_xdh(ctx, sh_a, ell_a, ell_b, key, 0, secp521r1_ellsq_xdh_hash_function_bip324, NULL);
        SECP256K1_CHECKMEM_DEFINE(&ret, sizeof(ret));
        SECP256K1_CHECKMEM_DEFINE(sh_a, 32);
        SECP256K1_CHECKMEM_DEFINE(key, 66);
        CHECK(ret == 1);

        {
            unsigned char prefix64[64];
            memset(prefix64, 0x5c, sizeof(prefix64));
            SECP256K1_CHECKMEM_UNDEFINE(key, 66);
            ret = secp521r1_ellsq_xdh(ctx, sh_a, ell_a, ell_b, key, 1, secp521r1_ellsq_xdh_hash_function_prefix, prefix64);
            SECP256K1_CHECKMEM_DEFINE(&ret, sizeof(ret));
            SECP256K1_CHECKMEM_DEFINE(sh_a, 32);
            SECP256K1_CHECKMEM_DEFINE(key, 66);
            CHECK(ret == 1);
        }

        /* 10. Invalid-secret constant-time rejection paths (0, exact n, 0xff^66). */
        {
            unsigned char bad_keys[3][66];
            unsigned char z133[133];
            p521_scalar n_m1;
            int bidx;
            memset(z133, 0, sizeof(z133));
            memset(bad_keys[0], 0, 66); /* 0 */
            p521_scalar_negate(&n_m1, &p521_scalar_one);
            p521_scalar_get_b66(bad_keys[1], &n_m1);
            bad_keys[1][65] = (unsigned char)(bad_keys[1][65] + 1); /* exact n */
            memset(bad_keys[2], 0xff, 66); /* 2^528 - 1 */

            for (bidx = 0; bidx < 3; bidx++) {
                secp521r1_pubkey bad_pk;
                secp521r1_keypair bad_kp;
                secp521r1_ecdsa_signature bad_sig;
                secp521r1_ecdsa_recoverable_signature bad_rsig;
                secp521r1_silentpayments_label bad_lbl;
                secp521r1_silentpayments_recipient bad_rec;
                const secp521r1_silentpayments_recipient *bad_recs[1];
                secp521r1_pubkey bad_out;
                secp521r1_pubkey *bad_outs[1];
                const unsigned char *bad_sks[1];
                secp521r1_silentpayments_prevouts_summary bad_ps;
                const secp521r1_pubkey *inp_pks[1];
                const secp521r1_pubkey *tx_outs[1];
                secp521r1_silentpayments_found_output bad_fo;
                secp521r1_silentpayments_found_output *bad_fos[1];
                unsigned char bad_outpoint[36], bad_tweak[66], bad_ell[132], bad_sh[64];
                uint32_t bad_nf = 0;

                memset(bad_outpoint, 0x44, sizeof(bad_outpoint));
                inp_pks[0] = &pk;
                CHECK(secp521r1_silentpayments_recipient_prevouts_summary_create(ctx, &bad_ps, bad_outpoint, inp_pks, 1) == 1);
                bad_rec.scan_pubkey = pk2; bad_rec.spend_pubkey = pk; bad_rec.index = 0;
                bad_recs[0] = &bad_rec;
                bad_outs[0] = &bad_out;
                bad_sks[0] = bad_keys[bidx];
                tx_outs[0] = &pk;
                bad_fos[0] = &bad_fo;

                SECP256K1_CHECKMEM_UNDEFINE(bad_keys[bidx], 66);
                ret = secp521r1_ec_seckey_verify(ctx, bad_keys[bidx]);
                SECP256K1_CHECKMEM_DEFINE(&ret, sizeof(ret));
                CHECK(ret == 0);

                ret = secp521r1_ec_pubkey_create(ctx, &bad_pk, bad_keys[bidx]);
                SECP256K1_CHECKMEM_DEFINE(&ret, sizeof(ret));
                CHECK(ret == 0);

                memset(&bad_sig, 0x55, sizeof(bad_sig));
                ret = secp521r1_ecdsa_sign(ctx, &bad_sig, msg64, bad_keys[bidx], NULL, NULL);
                SECP256K1_CHECKMEM_DEFINE(&ret, sizeof(ret));
                SECP256K1_CHECKMEM_DEFINE(&bad_sig, sizeof(bad_sig));
                CHECK(ret == 0);
                CHECK(memcmp(bad_sig.data, z133, 132) == 0);

                memset(&bad_rsig, 0x55, sizeof(bad_rsig));
                ret = secp521r1_ecdsa_sign_recoverable(ctx, &bad_rsig, msg64, bad_keys[bidx], NULL, NULL);
                SECP256K1_CHECKMEM_DEFINE(&ret, sizeof(ret));
                SECP256K1_CHECKMEM_DEFINE(&bad_rsig, sizeof(bad_rsig));
                CHECK(ret == 0);
                CHECK(memcmp(bad_rsig.data, z133, 133) == 0);

                ret = secp521r1_ecdh(ctx, bad_sh, &pk2, bad_keys[bidx], NULL, NULL);
                SECP256K1_CHECKMEM_DEFINE(&ret, sizeof(ret));
                CHECK(ret == 0);

                ret = secp521r1_keypair_create(ctx, &bad_kp, bad_keys[bidx]);
                SECP256K1_CHECKMEM_DEFINE(&ret, sizeof(ret));
                CHECK(ret == 0);

                ret = secp521r1_ellsq_create(ctx, bad_ell, bad_keys[bidx], aux32);
                SECP256K1_CHECKMEM_DEFINE(&ret, sizeof(ret));
                CHECK(ret == 0);

                ret = secp521r1_ellsq_xdh(ctx, bad_sh, ell_a, ell_b, bad_keys[bidx], 0, NULL, NULL);
                SECP256K1_CHECKMEM_DEFINE(&ret, sizeof(ret));
                CHECK(ret == 0);

                ret = secp521r1_silentpayments_recipient_label_create(ctx, &bad_lbl, bad_tweak, bad_keys[bidx], 1);
                SECP256K1_CHECKMEM_DEFINE(&ret, sizeof(ret));
                CHECK(ret == 0);

                ret = secp521r1_silentpayments_sender_create_outputs(ctx, bad_outs, bad_recs, 1, bad_outpoint, NULL, 0, bad_sks, 1);
                SECP256K1_CHECKMEM_DEFINE(&ret, sizeof(ret));
                CHECK(ret == 0);

                ret = secp521r1_silentpayments_recipient_scan_outputs(ctx, bad_fos, &bad_nf, tx_outs, 1, bad_keys[bidx], &bad_ps, &pk, NULL, NULL);
                SECP256K1_CHECKMEM_DEFINE(&ret, sizeof(ret));
                CHECK(ret == 0);
                SECP256K1_CHECKMEM_DEFINE(bad_keys[bidx], 66);
            }
        }
    }
}

int main(void) {
    secp521r1_context *ctx;

    printf("Running libsecp521r1 constant-time (ctime) tests...\n");
    run_modinv_ctime_tests();
    run_field_scalar_group_ctime_tests();
    ctx = secp521r1_context_create(SECP521R1_CONTEXT_DECLASSIFY);
    CHECK(ctx != NULL);
    run_api_ctime_tests(ctx);
    secp521r1_context_destroy(ctx);
    printf("ALL CTIME TESTS PASSED.\n");
    return 0;
}
