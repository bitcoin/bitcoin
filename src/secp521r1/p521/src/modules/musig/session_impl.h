/***********************************************************************
 * Copyright (c) 2021 Jonas Nick                                       *
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 ***********************************************************************/

#ifndef SECP521R1_MODULE_MUSIG_SESSION_IMPL_H
#define SECP521R1_MODULE_MUSIG_SESSION_IMPL_H

#include <string.h>

#include "keyagg.h"
#include "session.h"
#include "../../ecmult.h"
#include "../../ecmult_gen.h"
#include "../../scalar.h"

static const unsigned char p521_musig_secnonce_magic[4]    = { 0x22, 0x0e, 0xdc, 0x53 };
static const unsigned char p521_musig_pubnonce_magic[4]    = { 0xf5, 0x7a, 0x3d, 0x52 };
static const unsigned char p521_musig_aggnonce_magic[4]    = { 0xa8, 0xb7, 0xe8, 0x52 };
static const unsigned char p521_musig_session_magic[4]     = { 0x9d, 0xed, 0xe9, 0x53 };
static const unsigned char p521_musig_partial_sig_magic[4] = { 0xeb, 0xfb, 0x1a, 0x52 };

#define P521_MUSIG_BOUND_EARLY        0
#define P521_MUSIG_BOUND_PREPROCESSED 1
#define P521_MUSIG_BOUND_MESSAGE      2

static void p521_musig_ctx_hash(unsigned char *out32, const secp521r1_musig_keyagg_cache *cache, const unsigned char *msg, size_t msglen, int include_msg) {
    p521_shake256 st;
    if (include_msg) {
        static const unsigned char empty = 0;
        p521_shake256_v4_init(&st, "musig/bound-ctx", 15, 32);
        p521_shake256_v4_write_frame(&st, cache->data, sizeof(cache->data));
        p521_shake256_v4_write_frame(&st, msg != NULL ? msg : &empty, msglen);
    } else {
        p521_shake256_v4_init(&st, "musig/pre-ctx", 13, 32);
        p521_shake256_v4_write_frame(&st, cache->data, sizeof(cache->data));
    }
    p521_shake256_v4_finish(&st, out32, 32);
}

static void p521_musig_secnonce_mac(unsigned char *mac16, const unsigned char *data_prefix301) {
    p521_shake256 st;
    /* Authenticate (magic, k1, k2, pk, bound_mode, bound_ctx_hash) under secret k1||k2. */
    p521_shake256_v4_init(&st, "musig/secnonce-mac", 18, 16);
    p521_shake256_v4_write_frame(&st, data_prefix301, 301);
    p521_shake256_v4_finish(&st, mac16, 16);
}

static void p521_musig_secnonce_save(secp521r1_musig_secnonce *secnonce, const p521_scalar *k, const p521_ge *pk, unsigned char bound_mode, const unsigned char *bound_ctx_hash32) {
    STATIC_ASSERT(sizeof(secp521r1_musig_secnonce) >= 317);
    memcpy(&secnonce->data[0], p521_musig_secnonce_magic, 4);
    p521_scalar_get_b66(&secnonce->data[4], &k[0]);
    p521_scalar_get_b66(&secnonce->data[70], &k[1]);
    p521_ge_to_bytes(&secnonce->data[136], pk);
    secnonce->data[268] = bound_mode;
    memcpy(&secnonce->data[269], bound_ctx_hash32, 32);
    p521_musig_secnonce_mac(&secnonce->data[301], &secnonce->data[0]);
}

static int p521_musig_secnonce_load(const secp521r1_context *ctx, p521_scalar *k, p521_ge *pk, unsigned char *bound_mode, unsigned char *bound_ctx_hash32, const secp521r1_musig_secnonce *secnonce) {
    unsigned char magic[4];
    unsigned char pk_bytes[132];
    unsigned char expected_mac[16];
    unsigned char mode, diff = 0;
    int k0_ok, k1_ok, ok, mac_ok, i;

    memcpy(magic, &secnonce->data[0], 4);
    secp521r1_declassify(ctx, magic, sizeof(magic));
    ARG_CHECK(memcmp(magic, p521_musig_secnonce_magic, 4) == 0);

    k0_ok = p521_scalar_set_b66_seckey(&k[0], &secnonce->data[4]);
    k1_ok = p521_scalar_set_b66_seckey(&k[1], &secnonce->data[70]);
    ok = k0_ok & k1_ok;
    secp521r1_declassify(ctx, &ok, sizeof(ok));
    if (!ok) {
        p521_scalar_clear(&k[0]);
        p521_scalar_clear(&k[1]);
        return 0;
    }

    /* Constant-time MAC verification over (magic, k1, k2, pk, bound_mode, bound_ctx_hash)
     * so flipping bound_mode (e.g. 2 -> 0) or tampering with bound_ctx_hash fails closed. */
    p521_musig_secnonce_mac(expected_mac, &secnonce->data[0]);
    for (i = 0; i < 16; i++) {
        diff |= (unsigned char)(expected_mac[i] ^ secnonce->data[301 + i]);
    }
    secp256k1_memclear_explicit(expected_mac, sizeof(expected_mac));
    mac_ok = (diff == 0);
    secp521r1_declassify(ctx, &mac_ok, sizeof(mac_ok));
    if (!mac_ok) {
        p521_scalar_clear(&k[0]);
        p521_scalar_clear(&k[1]);
        ARG_CHECK(0);
    }

    memcpy(pk_bytes, &secnonce->data[136], 132);
    secp521r1_declassify(ctx, pk_bytes, sizeof(pk_bytes));
    if (!p521_fe_set_bytes_limit(&pk->x, pk_bytes) ||
        !p521_fe_set_bytes_limit(&pk->y, pk_bytes + 66) ||
        p521_fe_is_zero(&pk->y)) {
        p521_scalar_clear(&k[0]);
        p521_scalar_clear(&k[1]);
        ARG_CHECK(0);
    }
    pk->infinity = 0;
    if (!p521_ge_is_valid_var(pk)) {
        p521_scalar_clear(&k[0]);
        p521_scalar_clear(&k[1]);
        ARG_CHECK(0);
    }

    mode = secnonce->data[268];
    secp521r1_declassify(ctx, &mode, sizeof(mode));
    if (mode > P521_MUSIG_BOUND_MESSAGE) {
        p521_scalar_clear(&k[0]);
        p521_scalar_clear(&k[1]);
        ARG_CHECK(0);
    }
    *bound_mode = mode;
    memcpy(bound_ctx_hash32, &secnonce->data[269], 32);
    secp521r1_declassify(ctx, bound_ctx_hash32, 32);
    return 1;
}

static void p521_musig_pubnonce_save(secp521r1_musig_pubnonce *nonce, const p521_ge *ges) {
    int i;
    memcpy(&nonce->data[0], p521_musig_pubnonce_magic, 4);
    for (i = 0; i < 2; i++) {
        p521_ge_to_bytes(&nonce->data[4 + 132 * i], &ges[i]);
    }
}

static int p521_musig_pubnonce_load(const secp521r1_context *ctx, p521_ge *ges, const secp521r1_musig_pubnonce *nonce) {
    int i;
    ARG_CHECK(memcmp(&nonce->data[0], p521_musig_pubnonce_magic, 4) == 0);
    for (i = 0; i < 2; i++) {
        const unsigned char *p = &nonce->data[4 + 132 * i];
        if (!p521_fe_set_bytes_limit(&ges[i].x, p) ||
            !p521_fe_set_bytes_limit(&ges[i].y, p + 66) ||
            p521_fe_is_zero(&ges[i].y)) {
            ARG_CHECK(0);
        }
        ges[i].infinity = 0;
        ARG_CHECK(p521_ge_is_valid_var(&ges[i]));
    }
    return 1;
}

static void p521_musig_aggnonce_save(secp521r1_musig_aggnonce *nonce, const p521_ge *ges) {
    int i;
    memcpy(&nonce->data[0], p521_musig_aggnonce_magic, 4);
    for (i = 0; i < 2; i++) {
        p521_ge_to_bytes_ext(&nonce->data[4 + 132 * i], &ges[i]);
    }
}

static int p521_musig_aggnonce_load(const secp521r1_context *ctx, p521_ge *ges, const secp521r1_musig_aggnonce *nonce) {
    int i;
    ARG_CHECK(memcmp(&nonce->data[0], p521_musig_aggnonce_magic, 4) == 0);
    for (i = 0; i < 2; i++) {
        const unsigned char *p = &nonce->data[4 + 132 * i];
        static const unsigned char inf_canon[132] = { 0x40 };
        if (memcmp(p, inf_canon, 132) == 0) {
            p521_ge_set_infinity(&ges[i]);
        } else {
            if (!p521_fe_set_bytes_limit(&ges[i].x, p) ||
                !p521_fe_set_bytes_limit(&ges[i].y, p + 66) ||
                p521_fe_is_zero(&ges[i].y)) {
                ARG_CHECK(0);
            }
            ges[i].infinity = 0;
            ARG_CHECK(p521_ge_is_valid_var(&ges[i]));
        }
    }
    return 1;
}

static void p521_musig_session_save(secp521r1_musig_session *session, const p521_musig_session_internal *si) {
    unsigned char *ptr = session->data;
    STATIC_ASSERT(sizeof(secp521r1_musig_session) >= 398);
    memcpy(ptr, p521_musig_session_magic, 4); ptr += 4;
    p521_ge_to_bytes(ptr, &si->fin_nonce); ptr += 132;
    p521_scalar_get_b66(ptr, &si->noncecoef); ptr += 66;
    p521_scalar_get_b66(ptr, &si->challenge); ptr += 66;
    p521_scalar_get_b66(ptr, &si->tweak_term); ptr += 66;
    memcpy(ptr, si->pre_ctx_hash, 32); ptr += 32;
    memcpy(ptr, si->bound_ctx_hash, 32);
}

static int p521_musig_session_load(const secp521r1_context *ctx, p521_musig_session_internal *si, const secp521r1_musig_session *session) {
    const unsigned char *ptr = session->data;
    int ov1 = 0, ov2 = 0, ov3 = 0;

    ARG_CHECK(memcmp(ptr, p521_musig_session_magic, 4) == 0); ptr += 4;
    if (!p521_fe_set_bytes_limit(&si->fin_nonce.x, ptr) ||
        !p521_fe_set_bytes_limit(&si->fin_nonce.y, ptr + 66) ||
        p521_fe_is_zero(&si->fin_nonce.y)) {
        ARG_CHECK(0);
    }
    si->fin_nonce.infinity = 0;
    ARG_CHECK(p521_ge_is_valid_var(&si->fin_nonce));
    ptr += 132;

    p521_scalar_set_b66(&si->noncecoef, ptr, &ov1); ptr += 66;
    p521_scalar_set_b66(&si->challenge, ptr, &ov2); ptr += 66;
    p521_scalar_set_b66(&si->tweak_term, ptr, &ov3); ptr += 66;
    ARG_CHECK(!ov1 && !ov2 && !ov3);
    memcpy(si->pre_ctx_hash, ptr, 32); ptr += 32;
    memcpy(si->bound_ctx_hash, ptr, 32);
    return 1;
}

static void p521_musig_partial_sig_save(secp521r1_musig_partial_sig *sig, const p521_scalar *s) {
    memcpy(&sig->data[0], p521_musig_partial_sig_magic, 4);
    p521_scalar_get_b66(&sig->data[4], s);
}

static int p521_musig_partial_sig_load(const secp521r1_context *ctx, p521_scalar *s, const secp521r1_musig_partial_sig *sig) {
    int overflow = 0;
    ARG_CHECK(memcmp(&sig->data[0], p521_musig_partial_sig_magic, 4) == 0);
    p521_scalar_set_b66(s, &sig->data[4], &overflow);
    ARG_CHECK(!overflow);
    return 1;
}

int secp521r1_musig_pubnonce_parse(const secp521r1_context *ctx, secp521r1_musig_pubnonce *nonce, const unsigned char *in132) {
    p521_ge ges[2];
    int i;
    VERIFY_CHECK(ctx != NULL);
    ARG_CHECK(nonce != NULL);
    memset(nonce, 0, sizeof(*nonce));
    ARG_CHECK(in132 != NULL);

    for (i = 0; i < 2; i++) {
        if (!p521_eckey_pubkey_parse_packed(&ges[i], in132 + 66 * i)) {
            return 0;
        }
    }
    p521_musig_pubnonce_save(nonce, ges);
    return 1;
}

int secp521r1_musig_pubnonce_serialize(const secp521r1_context *ctx, unsigned char *out132, const secp521r1_musig_pubnonce *nonce) {
    p521_ge ges[2];
    int i;
    VERIFY_CHECK(ctx != NULL);
    ARG_CHECK(out132 != NULL);
    memset(out132, 0, 132);
    ARG_CHECK(nonce != NULL);

    if (!p521_musig_pubnonce_load(ctx, ges, nonce)) {
        return 0;
    }
    for (i = 0; i < 2; i++) {
        p521_eckey_pubkey_serialize_packed(&ges[i], out132 + 66 * i);
    }
    return 1;
}

int secp521r1_musig_aggnonce_parse(const secp521r1_context *ctx, secp521r1_musig_aggnonce *nonce, const unsigned char *in132) {
    p521_ge ges[2];
    int i;
    VERIFY_CHECK(ctx != NULL);
    ARG_CHECK(nonce != NULL);
    memset(nonce, 0, sizeof(*nonce));
    ARG_CHECK(in132 != NULL);

    for (i = 0; i < 2; i++) {
        if (!p521_eckey_pubkey_parse_packed(&ges[i], in132 + 66 * i)) {
            return 0;
        }
    }
    p521_musig_aggnonce_save(nonce, ges);
    return 1;
}

int secp521r1_musig_aggnonce_serialize(const secp521r1_context *ctx, unsigned char *out132, const secp521r1_musig_aggnonce *nonce) {
    p521_ge ges[2];
    int i;
    VERIFY_CHECK(ctx != NULL);
    ARG_CHECK(out132 != NULL);
    memset(out132, 0, 132);
    ARG_CHECK(nonce != NULL);

    if (!p521_musig_aggnonce_load(ctx, ges, nonce)) {
        return 0;
    }
    for (i = 0; i < 2; i++) {
        if (ges[i].infinity) {
            memset(out132, 0, 132);
            return 0;
        }
        p521_eckey_pubkey_serialize_packed(&ges[i], out132 + 66 * i);
    }
    return 1;
}

int secp521r1_musig_partial_sig_parse(const secp521r1_context *ctx, secp521r1_musig_partial_sig *sig, const unsigned char *in66) {
    p521_scalar s;
    int overflow = 0;
    VERIFY_CHECK(ctx != NULL);
    ARG_CHECK(sig != NULL);
    memset(sig, 0, sizeof(*sig));
    ARG_CHECK(in66 != NULL);

    p521_scalar_set_b66(&s, in66, &overflow);
    if (overflow) {
        return 0;
    }
    p521_musig_partial_sig_save(sig, &s);
    return 1;
}

int secp521r1_musig_partial_sig_serialize(const secp521r1_context *ctx, unsigned char *out66, const secp521r1_musig_partial_sig *sig) {
    p521_scalar s;
    VERIFY_CHECK(ctx != NULL);
    ARG_CHECK(out66 != NULL);
    memset(out66, 0, 66);
    ARG_CHECK(sig != NULL);

    if (!p521_musig_partial_sig_load(ctx, &s, sig)) {
        return 0;
    }
    p521_scalar_get_b66(out66, &s);
    return 1;
}

int secp521r1_musig_nonce_gen(const secp521r1_context *ctx, secp521r1_musig_secnonce *secnonce, secp521r1_musig_pubnonce *pubnonce, unsigned char *session_secrand32, const unsigned char *seckey66, const secp521r1_pubkey *pubkey, const unsigned char *msg, size_t msglen, const secp521r1_musig_keyagg_cache *keyagg_cache) {
    p521_ge pk;
    p521_scalar k[2], sk;
    p521_gej rj[2];
    p521_ge r[2];
    p521_musig_keyagg_cache_internal cache_i;
    unsigned char pk_enc[66], q_enc[66], buf[66];
    int i, ok = 1;

    VERIFY_CHECK(ctx != NULL);
    ARG_CHECK(p521_ecmult_gen_context_is_built(&ctx->ecmult_gen_ctx));
    ARG_CHECK(secnonce != NULL);
    memset(secnonce, 0, sizeof(*secnonce));
    ARG_CHECK(pubnonce != NULL);
    memset(pubnonce, 0, sizeof(*pubnonce));
    ARG_CHECK(session_secrand32 != NULL);
    ARG_CHECK(seckey66 != NULL);
    ARG_CHECK(pubkey != NULL);
    ARG_CHECK(msg != NULL || msglen == 0);
    /* msg != NULL requires keyagg_cache != NULL (no early-with-msg mode in libp521/v4). */
    ARG_CHECK(!(msg != NULL && keyagg_cache == NULL));

    {
        int rand_nz = !secp256k1_is_zero_array(session_secrand32, 32);
        int sk_ok;
        secp521r1_declassify(ctx, &rand_nz, sizeof(rand_nz));
        if (!rand_nz) {
            return 0;
        }
        sk_ok = p521_scalar_set_b66_seckey(&sk, seckey66);
        secp521r1_declassify(ctx, &sk_ok, sizeof(sk_ok));
        if (!secp521r1_pubkey_load(ctx, &pk, pubkey) || !sk_ok) {
            p521_scalar_clear(&sk);
            return 0;
        }
    }
    p521_eckey_pubkey_serialize_packed(&pk, pk_enc);

    if (keyagg_cache != NULL) {
        if (!p521_musig_keyagg_cache_load(ctx, &cache_i, keyagg_cache)) {
            p521_scalar_clear(&sk);
            return 0;
        }
        p521_eckey_pubkey_serialize_packed(&cache_i.pk, q_enc);
    }

    for (i = 0; i < 2; i++) {
        p521_shake256 st;
        if (keyagg_cache != NULL && msg != NULL) {
            const char *tag = (i == 0) ? "musig/nonce1" : "musig/nonce2";
            p521_shake256_v4_init(&st, tag, 12, 66);
            p521_shake256_v4_write_frame(&st, session_secrand32, 32);
            p521_shake256_v4_write_frame(&st, seckey66, 66);
            p521_shake256_v4_write_frame(&st, pk_enc, 66);
            p521_shake256_v4_write_frame(&st, cache_i.pks_hash, 64);
            p521_shake256_v4_write_frame(&st, q_enc, 66);
            p521_shake256_v4_write_frame(&st, msg, msglen);
        } else if (keyagg_cache != NULL) {
            const char *tag = (i == 0) ? "musig/pre/nonce1" : "musig/pre/nonce2";
            p521_shake256_v4_init(&st, tag, 16, 66);
            p521_shake256_v4_write_frame(&st, session_secrand32, 32);
            p521_shake256_v4_write_frame(&st, seckey66, 66);
            p521_shake256_v4_write_frame(&st, pk_enc, 66);
            p521_shake256_v4_write_frame(&st, cache_i.pks_hash, 64);
            p521_shake256_v4_write_frame(&st, q_enc, 66);
        } else {
            const char *tag = (i == 0) ? "musig/early/nonce1" : "musig/early/nonce2";
            p521_shake256_v4_init(&st, tag, 18, 66);
            p521_shake256_v4_write_frame(&st, session_secrand32, 32);
            p521_shake256_v4_write_frame(&st, seckey66, 66);
            p521_shake256_v4_write_frame(&st, pk_enc, 66);
        }
        p521_shake256_v4_finish(&st, buf, 66);
        p521_scalar_set_b66_wide(&k[i], buf);
        ok &= !p521_scalar_is_zero(&k[i]);
    }

    secp521r1_declassify(ctx, &ok, sizeof(ok));
    if (ok) {
        unsigned char bound_mode = P521_MUSIG_BOUND_EARLY;
        unsigned char bound_ctx_hash[32];
        memset(bound_ctx_hash, 0, sizeof(bound_ctx_hash));
        if (keyagg_cache != NULL && msg != NULL) {
            bound_mode = P521_MUSIG_BOUND_MESSAGE;
            p521_musig_ctx_hash(bound_ctx_hash, keyagg_cache, msg, msglen, 1);
        } else if (keyagg_cache != NULL) {
            bound_mode = P521_MUSIG_BOUND_PREPROCESSED;
            p521_musig_ctx_hash(bound_ctx_hash, keyagg_cache, NULL, 0, 0);
        }
        for (i = 0; i < 2; i++) {
            p521_ecmult_gen(&ctx->ecmult_gen_ctx, &rj[i], &k[i]);
            p521_ge_set_gej(&r[i], &rj[i]);
            secp521r1_declassify(ctx, &r[i], sizeof(r[i]));
        }
        p521_musig_secnonce_save(secnonce, k, &pk, bound_mode, bound_ctx_hash);
        p521_musig_pubnonce_save(pubnonce, r);
        /* Zero session_secrand32 on success so accidental buffer reuse fails closed! */
        secp256k1_memclear_explicit(session_secrand32, 32);
        SECP256K1_CHECKMEM_DEFINE(session_secrand32, 32);
    }

    p521_scalar_clear(&sk);
    p521_scalar_clear(&k[0]);
    p521_scalar_clear(&k[1]);
    p521_gej_clear(&rj[0]);
    p521_gej_clear(&rj[1]);
    p521_ge_clear(&r[0]);
    p521_ge_clear(&r[1]);
    secp256k1_memclear_explicit(buf, sizeof(buf));
    secp256k1_memclear_explicit(pk_enc, sizeof(pk_enc));
    secp256k1_memclear_explicit(q_enc, sizeof(q_enc));
    return ok;
}

int secp521r1_musig_nonce_gen_counter(const secp521r1_context *ctx, secp521r1_musig_secnonce *secnonce, secp521r1_musig_pubnonce *pubnonce, uint64_t nonrepeating_cnt, const secp521r1_keypair *keypair, const unsigned char *msg, size_t msglen, const secp521r1_musig_keyagg_cache *keyagg_cache, const unsigned char *extra_input32) {
    p521_scalar sk;
    p521_ge pk;
    secp521r1_pubkey pub;
    unsigned char sk_bytes[66], cnt_be[8], rand32[32];
    p521_shake256 st;
    int ret = 0;

    VERIFY_CHECK(ctx != NULL);
    ARG_CHECK(p521_ecmult_gen_context_is_built(&ctx->ecmult_gen_ctx));
    ARG_CHECK(secnonce != NULL);
    memset(secnonce, 0, sizeof(*secnonce));
    ARG_CHECK(pubnonce != NULL);
    memset(pubnonce, 0, sizeof(*pubnonce));
    ARG_CHECK(keypair != NULL);
    ARG_CHECK(msg != NULL || msglen == 0);
    ARG_CHECK(!(msg != NULL && keyagg_cache == NULL));

    if (!secp521r1_keypair_load(ctx, &sk, &pk, keypair)) {
        p521_scalar_clear(&sk);
        return 0;
    }
    p521_scalar_get_b66(sk_bytes, &sk);
    secp521r1_pubkey_save(&pub, &pk);
    secp256k1_write_be64(cnt_be, (uint64_t)nonrepeating_cnt);

    p521_shake256_v4_init(&st, "musig/counter/rand", 18, 32);
    p521_shake256_v4_write_frame(&st, cnt_be, 8);
    p521_shake256_v4_write_frame(&st, sk_bytes, 66);
    if (extra_input32 != NULL) {
        p521_shake256_v4_write_frame(&st, extra_input32, 32);
    }
    p521_shake256_v4_finish(&st, rand32, 32);

    ret = secp521r1_musig_nonce_gen(ctx, secnonce, pubnonce, rand32, sk_bytes, &pub, msg, msglen, keyagg_cache);

    p521_scalar_clear(&sk);
    p521_ge_clear(&pk);
    secp256k1_memclear_explicit(sk_bytes, sizeof(sk_bytes));
    secp256k1_memclear_explicit(rand32, sizeof(rand32));
    return ret;
}

int secp521r1_musig_nonce_agg(const secp521r1_context *ctx, secp521r1_musig_aggnonce *aggnonce, const secp521r1_musig_pubnonce *const *pubnonces, size_t n_pubnonces) {
    p521_gej sumj[2];
    p521_ge sum[2];
    size_t i;
    int j;

    VERIFY_CHECK(ctx != NULL);
    ARG_CHECK(aggnonce != NULL);
    memset(aggnonce, 0, sizeof(*aggnonce));
    ARG_CHECK(pubnonces != NULL);
    ARG_CHECK(n_pubnonces >= 1);

    p521_gej_set_infinity(&sumj[0]);
    p521_gej_set_infinity(&sumj[1]);

    for (i = 0; i < n_pubnonces; i++) {
        p521_ge nonces[2];
        ARG_CHECK(pubnonces[i] != NULL);
        if (!p521_musig_pubnonce_load(ctx, nonces, pubnonces[i])) {
            return 0;
        }
        for (j = 0; j < 2; j++) {
            p521_gej_add_ge_var(&sumj[j], &sumj[j], &nonces[j], NULL);
        }
    }
    for (j = 0; j < 2; j++) {
        p521_ge_set_gej_var(&sum[j], &sumj[j]);
    }
    p521_musig_aggnonce_save(aggnonce, sum);
    return 1;
}

int secp521r1_musig_nonce_process(const secp521r1_context *ctx, secp521r1_musig_session *session, const secp521r1_musig_aggnonce *aggnonce, const unsigned char *msg, size_t msglen, const secp521r1_musig_keyagg_cache *keyagg_cache, const secp521r1_pubkey *adaptor) {
    p521_ge aggnonce_pts[2], T;
    p521_gej rj, vj;
    p521_musig_keyagg_cache_internal cache_i;
    p521_musig_session_internal si;
    unsigned char u_enc[66], v_enc[66], q_enc[66], r_enc[66], b_buf[66];
    p521_shake256 st;

    VERIFY_CHECK(ctx != NULL);
    ARG_CHECK(session != NULL);
    memset(session, 0, sizeof(*session));
    ARG_CHECK(aggnonce != NULL);
    ARG_CHECK(msg != NULL || msglen == 0);
    ARG_CHECK(keyagg_cache != NULL);

    if (!p521_musig_keyagg_cache_load(ctx, &cache_i, keyagg_cache) ||
        !p521_musig_aggnonce_load(ctx, aggnonce_pts, aggnonce)) {
        return 0;
    }
    if (aggnonce_pts[0].infinity || aggnonce_pts[1].infinity) {
        return 0;
    }
    if (adaptor != NULL && !secp521r1_pubkey_load(ctx, &T, adaptor)) {
        return 0;
    }

    p521_eckey_pubkey_serialize_packed(&aggnonce_pts[0], u_enc);
    p521_eckey_pubkey_serialize_packed(&aggnonce_pts[1], v_enc);
    p521_eckey_pubkey_serialize_packed(&cache_i.pk, q_enc);

    /* b = H("musig/binding", [packed66(U), packed66(V), packed66(Q), msg]). */
    p521_shake256_v4_init(&st, "musig/binding", 13, 66);
    p521_shake256_v4_write_frame(&st, u_enc, 66);
    p521_shake256_v4_write_frame(&st, v_enc, 66);
    p521_shake256_v4_write_frame(&st, q_enc, 66);
    p521_shake256_v4_write_frame(&st, msg, msglen);
    p521_shake256_v4_finish(&st, b_buf, 66);
    p521_scalar_set_b66_wide(&si.noncecoef, b_buf);

    /* R = U + b*V [+ T]. */
    p521_gej_set_ge(&vj, &aggnonce_pts[1]);
    p521_ecmult(&rj, &vj, &si.noncecoef, NULL);
    p521_gej_add_ge_var(&rj, &rj, &aggnonce_pts[0], NULL);
    if (adaptor != NULL) {
        p521_gej_add_ge_var(&rj, &rj, &T, NULL);
    }
    if (p521_gej_is_infinity(&rj)) {
        return 0;
    }
    p521_ge_set_gej_var(&si.fin_nonce, &rj);
    if (adaptor != NULL && p521_ge_eq_var(&si.fin_nonce, &T)) {
        return 0;
    }

    p521_eckey_pubkey_serialize_packed(&si.fin_nonce, r_enc);
    p521_schnorr_challenge(&si.challenge, r_enc, q_enc, msg, msglen);
    p521_scalar_mul(&si.tweak_term, &si.challenge, &cache_i.tweak);
    p521_musig_ctx_hash(si.pre_ctx_hash, keyagg_cache, NULL, 0, 0);
    p521_musig_ctx_hash(si.bound_ctx_hash, keyagg_cache, msg, msglen, 1);

    p521_musig_session_save(session, &si);
    return 1;
}

int secp521r1_musig_partial_sign(const secp521r1_context *ctx, secp521r1_musig_partial_sig *partial_sig, secp521r1_musig_secnonce *secnonce, const secp521r1_keypair *keypair, const secp521r1_musig_keyagg_cache *keyagg_cache, const secp521r1_musig_session *session) {
    p521_scalar sk, k[2], mu, s, tmp;
    p521_ge pk, secnonce_pk;
    p521_musig_keyagg_cache_internal cache_i;
    p521_musig_session_internal si;
    secp521r1_musig_secnonce secnonce_copy;
    unsigned char bound_mode = 0;
    unsigned char bound_ctx_hash[32];
    unsigned char cache_pre_hash[32];
    int ret = 0;

    VERIFY_CHECK(ctx != NULL);
    ARG_CHECK(secnonce != NULL);
    /* Copy and IMMEDIATELY scrub caller's secnonce before any other checks so
     * this struct instance cannot be reused even if validation fails.
     * Define the zeroed struct so MSan under -DVERIFY permits inspecting the
     * invalidated secnonce if the caller checks or accidentally reuses it. */
    secnonce_copy = *secnonce;
    secp256k1_memclear_explicit(secnonce, sizeof(*secnonce));
    SECP256K1_CHECKMEM_DEFINE(secnonce, sizeof(*secnonce));

    if (partial_sig != NULL) {
        memset(partial_sig, 0, sizeof(*partial_sig));
    }
    if (EXPECT(partial_sig == NULL, 0)) {
        secp256k1_memclear_explicit(&secnonce_copy, sizeof(secnonce_copy));
        secp256k1_callback_call(&ctx->illegal_callback, "partial_sig != NULL");
        return 0;
    }
    if (EXPECT(keypair == NULL, 0)) {
        secp256k1_memclear_explicit(&secnonce_copy, sizeof(secnonce_copy));
        secp256k1_callback_call(&ctx->illegal_callback, "keypair != NULL");
        return 0;
    }
    if (EXPECT(keyagg_cache == NULL, 0)) {
        secp256k1_memclear_explicit(&secnonce_copy, sizeof(secnonce_copy));
        secp256k1_callback_call(&ctx->illegal_callback, "keyagg_cache != NULL");
        return 0;
    }
    if (EXPECT(session == NULL, 0)) {
        secp256k1_memclear_explicit(&secnonce_copy, sizeof(secnonce_copy));
        secp256k1_callback_call(&ctx->illegal_callback, "session != NULL");
        return 0;
    }

    ret = p521_musig_secnonce_load(ctx, k, &secnonce_pk, &bound_mode, bound_ctx_hash, &secnonce_copy);
    secp256k1_memclear_explicit(&secnonce_copy, sizeof(secnonce_copy));
    if (!ret) {
        return 0;
    }

    if (!secp521r1_keypair_load(ctx, &sk, &pk, keypair) ||
        !p521_musig_keyagg_cache_load(ctx, &cache_i, keyagg_cache) ||
        !p521_musig_session_load(ctx, &si, session) ||
        !p521_ge_eq_var(&pk, &secnonce_pk)) {
        p521_scalar_clear(&sk);
        p521_scalar_clear(&k[0]);
        p521_scalar_clear(&k[1]);
        return 0;
    }

    /* Verify that the full keyagg_cache (pks_hash, Q, second_pk, tweak) matches
     * the session, and enforce authenticated bound/preprocessed commitments. */
    p521_musig_ctx_hash(cache_pre_hash, keyagg_cache, NULL, 0, 0);
    if (memcmp(cache_pre_hash, si.pre_ctx_hash, 32) != 0 ||
        (bound_mode == P521_MUSIG_BOUND_PREPROCESSED &&
         memcmp(bound_ctx_hash, si.pre_ctx_hash, 32) != 0) ||
        (bound_mode == P521_MUSIG_BOUND_MESSAGE &&
         memcmp(bound_ctx_hash, si.bound_ctx_hash, 32) != 0)) {
        p521_scalar_clear(&sk);
        p521_scalar_clear(&k[0]);
        p521_scalar_clear(&k[1]);
        return 0;
    }

    /* s_i = k1 + b*k2 + e * mu_i * d_i (mod n). */
    p521_musig_keyaggcoef(&mu, &cache_i, &pk);
    p521_scalar_mul(&tmp, &si.noncecoef, &k[1]);
    p521_scalar_add(&s, &k[0], &tmp);
    p521_scalar_mul(&tmp, &si.challenge, &mu);
    p521_scalar_mul(&tmp, &tmp, &sk);
    p521_scalar_add(&s, &s, &tmp);
    p521_musig_partial_sig_save(partial_sig, &s);

    p521_scalar_clear(&sk);
    p521_scalar_clear(&k[0]);
    p521_scalar_clear(&k[1]);
    p521_scalar_clear(&mu);
    p521_scalar_clear(&s);
    p521_scalar_clear(&tmp);
    p521_ge_clear(&pk);
    p521_ge_clear(&secnonce_pk);
    return 1;
}

int secp521r1_musig_partial_sig_verify(const secp521r1_context *ctx, const secp521r1_musig_partial_sig *partial_sig, const secp521r1_musig_pubnonce *pubnonce, const secp521r1_pubkey *pubkey, const secp521r1_musig_keyagg_cache *keyagg_cache, const secp521r1_musig_session *session) {
    p521_scalar s, mu, e_mu;
    p521_ge nonces[2], pk, R_i;
    p521_gej rj, n2j;
    p521_musig_keyagg_cache_internal cache_i;
    p521_musig_session_internal si;

    VERIFY_CHECK(ctx != NULL);
    ARG_CHECK(partial_sig != NULL);
    ARG_CHECK(pubnonce != NULL);
    ARG_CHECK(pubkey != NULL);
    ARG_CHECK(keyagg_cache != NULL);
    ARG_CHECK(session != NULL);

    if (!p521_musig_partial_sig_load(ctx, &s, partial_sig) ||
        !p521_musig_pubnonce_load(ctx, nonces, pubnonce) ||
        !secp521r1_pubkey_load(ctx, &pk, pubkey) ||
        !p521_musig_keyagg_cache_load(ctx, &cache_i, keyagg_cache) ||
        !p521_musig_session_load(ctx, &si, session)) {
        return 0;
    }

    /* Check s_i * G == R_{i,1} + b * R_{i,2} + (e * mu_i) * P_i. */
    p521_musig_keyaggcoef(&mu, &cache_i, &pk);
    p521_scalar_mul(&e_mu, &si.challenge, &mu);

    p521_gej_set_ge(&n2j, &nonces[1]);
    p521_ecmult(&rj, &n2j, &si.noncecoef, NULL);
    p521_gej_add_ge_var(&rj, &rj, &nonces[0], NULL);
    if (p521_gej_is_infinity(&rj)) {
        /* Degenerate R_i == O: verify s_i * G == (e * mu_i) * P_i directly. */
        p521_gej pj, chk;
        p521_scalar neg_emu;
        p521_scalar_negate(&neg_emu, &e_mu);
        p521_gej_set_ge(&pj, &pk);
        p521_ecmult(&chk, &pj, &neg_emu, &s);
        return p521_gej_is_infinity(&chk);
    }
    p521_ge_set_gej_var(&R_i, &rj);
    return p521_schnorr_verify_equation(&R_i, &pk, &e_mu, &s);
}

int secp521r1_musig_partial_sig_agg(const secp521r1_context *ctx, unsigned char *sig132, const secp521r1_musig_session *session, const secp521r1_musig_partial_sig *const *partial_sigs, size_t n_sigs) {
    p521_musig_session_internal si;
    p521_scalar s;
    size_t i;

    VERIFY_CHECK(ctx != NULL);
    ARG_CHECK(sig132 != NULL);
    memset(sig132, 0, 132);
    ARG_CHECK(session != NULL);
    ARG_CHECK(partial_sigs != NULL);
    ARG_CHECK(n_sigs >= 1);

    if (!p521_musig_session_load(ctx, &si, session)) {
        return 0;
    }

    s = si.tweak_term;
    for (i = 0; i < n_sigs; i++) {
        p521_scalar term;
        ARG_CHECK(partial_sigs[i] != NULL);
        if (!p521_musig_partial_sig_load(ctx, &term, partial_sigs[i])) {
            return 0;
        }
        p521_scalar_add(&s, &s, &term);
    }

    p521_eckey_pubkey_serialize_packed(&si.fin_nonce, sig132);
    p521_scalar_get_b66(sig132 + 66, &s);
    return 1;
}

#endif /* SECP521R1_MODULE_MUSIG_SESSION_IMPL_H */
