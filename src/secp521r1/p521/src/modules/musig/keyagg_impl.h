/***********************************************************************
 * Copyright (c) 2021 Jonas Nick                                       *
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 ***********************************************************************/

#ifndef SECP521R1_MODULE_MUSIG_KEYAGG_IMPL_H
#define SECP521R1_MODULE_MUSIG_KEYAGG_IMPL_H

#include <string.h>

#include "keyagg.h"
#include "../../field.h"
#include "../../group.h"
#include "../../scalar.h"
#include "../../ecmult.h"

static const unsigned char p521_musig_keyagg_cache_magic[4] = { 0xf4, 0xad, 0xbb, 0x52 };

static void p521_musig_keyagg_cache_save(secp521r1_musig_keyagg_cache *cache, const p521_musig_keyagg_cache_internal *cache_i) {
    unsigned char *ptr = cache->data;
    memcpy(ptr, p521_musig_keyagg_cache_magic, 4); ptr += 4;
    p521_ge_to_bytes(ptr, &cache_i->pk); ptr += 132;
    p521_ge_to_bytes(ptr, &cache_i->second_pk); ptr += 132;
    memcpy(ptr, cache_i->pks_hash, 64); ptr += 64;
    p521_scalar_get_b66(ptr, &cache_i->tweak);
}

static int p521_musig_keyagg_cache_load(const secp521r1_context *ctx, p521_musig_keyagg_cache_internal *cache_i, const secp521r1_musig_keyagg_cache *cache) {
    const unsigned char *ptr = cache->data;
    int overflow = 0;

    ARG_CHECK(memcmp(ptr, p521_musig_keyagg_cache_magic, 4) == 0); ptr += 4;
    if (!p521_fe_set_bytes_limit(&cache_i->pk.x, ptr) ||
        !p521_fe_set_bytes_limit(&cache_i->pk.y, ptr + 66) ||
        p521_fe_is_zero(&cache_i->pk.y)) {
        ARG_CHECK(0);
    }
    cache_i->pk.infinity = 0;
    ARG_CHECK(p521_ge_is_valid_var(&cache_i->pk));
    ptr += 132;

    if (!p521_fe_set_bytes_limit(&cache_i->second_pk.x, ptr) ||
        !p521_fe_set_bytes_limit(&cache_i->second_pk.y, ptr + 66) ||
        p521_fe_is_zero(&cache_i->second_pk.y)) {
        ARG_CHECK(0);
    }
    cache_i->second_pk.infinity = 0;
    ARG_CHECK(p521_ge_is_valid_var(&cache_i->second_pk));
    ptr += 132;

    memcpy(cache_i->pks_hash, ptr, 64); ptr += 64;
    p521_scalar_set_b66(&cache_i->tweak, ptr, &overflow);
    ARG_CHECK(!overflow);
    return 1;
}

static int p521_musig_keyaggcoef_internal(p521_scalar *r, const unsigned char *pks_hash64, const unsigned char *pk_enc66, int is_second) {
    if (is_second) {
        p521_scalar_set_int(r, 1);
        return 1;
    } else {
        p521_shake256 st;
        unsigned char buf[66];
        p521_shake256_v4_init(&st, "musig/weight", 12, 66);
        p521_shake256_v4_write_frame(&st, pks_hash64, 64);
        p521_shake256_v4_write_frame(&st, pk_enc66, 66);
        p521_shake256_v4_finish(&st, buf, 66);
        p521_scalar_set_b66_wide(r, buf);
        secp256k1_memclear_explicit(buf, sizeof(buf));
        return !p521_scalar_is_zero(r);
    }
}

static void p521_musig_keyaggcoef(p521_scalar *r, const p521_musig_keyagg_cache_internal *cache_i, p521_ge *pk) {
    unsigned char pk_enc[66];
    int is_second = p521_ge_eq_var(pk, &cache_i->second_pk);
    p521_eckey_pubkey_serialize_packed(pk, pk_enc);
    p521_musig_keyaggcoef_internal(r, cache_i->pks_hash, pk_enc, is_second);
}

typedef struct {
    const secp521r1_context *ctx;
    unsigned char pks_hash[64];
    const secp521r1_pubkey *const *pks;
} p521_musig_pubkey_agg_ecmult_data;

static int p521_musig_pubkey_agg_callback(p521_scalar *sc, p521_ge *pt, size_t idx, void *data) {
    p521_musig_pubkey_agg_ecmult_data *d = (p521_musig_pubkey_agg_ecmult_data *)data;
    unsigned char pk_enc[66];
    if (!secp521r1_pubkey_load(d->ctx, pt, d->pks[idx])) {
        return 0;
    }
    p521_eckey_pubkey_serialize_packed(pt, pk_enc);
    return p521_musig_keyaggcoef_internal(sc, d->pks_hash, pk_enc, idx == 1);
}

int secp521r1_musig_pubkey_agg(const secp521r1_context *ctx, secp521r1_pubkey *agg_pk, secp521r1_musig_keyagg_cache *keyagg_cache, const secp521r1_pubkey *const *pubkeys, size_t n_pubkeys) {
    p521_musig_pubkey_agg_ecmult_data data;
    p521_musig_keyagg_cache_internal cache_i;
    p521_shake256 st;
    p521_gej pkj;
    p521_ge second_pk;
    size_t i, j;

    VERIFY_CHECK(ctx != NULL);
    if (agg_pk != NULL) memset(agg_pk, 0, sizeof(*agg_pk));
    if (keyagg_cache != NULL) memset(keyagg_cache, 0, sizeof(*keyagg_cache));
    ARG_CHECK(pubkeys != NULL);
    ARG_CHECK(n_pubkeys >= 2);

    /* Validate all pubkeys, reject duplicates per libp521/v4, and hash L = D(64, "musig/list", [pk_0 || ...]). */
    p521_shake256_v4_init(&st, "musig/list", 10, 64);
    {
        unsigned char lenbuf[8];
        secp256k1_write_be64(lenbuf, (uint64_t)n_pubkeys * 66ULL);
        p521_shake256_write(&st, lenbuf, 8);
    }
    for (i = 0; i < n_pubkeys; i++) {
        p521_ge pk;
        unsigned char pk_enc[66];
        ARG_CHECK(pubkeys[i] != NULL);
        if (!secp521r1_pubkey_load(ctx, &pk, pubkeys[i])) {
            p521_shake256_clear(&st);
            return 0;
        }
        /* Reject duplicate participant keys. */
        for (j = 0; j < i; j++) {
            if (memcmp(pubkeys[i]->data, pubkeys[j]->data, 132) == 0) {
                p521_shake256_clear(&st);
                return 0;
            }
        }
        if (i == 1) {
            second_pk = pk;
        }
        p521_eckey_pubkey_serialize_packed(&pk, pk_enc);
        p521_shake256_write(&st, pk_enc, 66);
    }
    p521_shake256_v4_finish(&st, data.pks_hash, 64);

    data.ctx = ctx;
    data.pks = pubkeys;

    if (!p521_ecmult_multi_var(&ctx->error_callback, NULL, &pkj, NULL, p521_musig_pubkey_agg_callback, &data, n_pubkeys)) {
        return 0;
    }
    if (p521_gej_is_infinity(&pkj)) {
        return 0;
    }
    p521_ge_set_gej_var(&cache_i.pk, &pkj);
    cache_i.second_pk = second_pk;
    memcpy(cache_i.pks_hash, data.pks_hash, 64);
    p521_scalar_set_int(&cache_i.tweak, 0);

    if (keyagg_cache != NULL) {
        p521_musig_keyagg_cache_save(keyagg_cache, &cache_i);
    }
    if (agg_pk != NULL) {
        secp521r1_pubkey_save(agg_pk, &cache_i.pk);
    }
    return 1;
}

int secp521r1_musig_pubkey_get(const secp521r1_context *ctx, secp521r1_pubkey *agg_pk, const secp521r1_musig_keyagg_cache *keyagg_cache) {
    p521_musig_keyagg_cache_internal cache_i;
    VERIFY_CHECK(ctx != NULL);
    ARG_CHECK(agg_pk != NULL);
    memset(agg_pk, 0, sizeof(*agg_pk));
    ARG_CHECK(keyagg_cache != NULL);

    if (!p521_musig_keyagg_cache_load(ctx, &cache_i, keyagg_cache)) {
        return 0;
    }
    secp521r1_pubkey_save(agg_pk, &cache_i.pk);
    return 1;
}

int secp521r1_musig_pubkey_ec_tweak_add(const secp521r1_context *ctx, secp521r1_pubkey *output_pubkey, secp521r1_musig_keyagg_cache *keyagg_cache, const unsigned char *tweak66) {
    p521_musig_keyagg_cache_internal cache_i;
    p521_scalar t;
    int overflow = 0;

    VERIFY_CHECK(ctx != NULL);
    if (output_pubkey != NULL) memset(output_pubkey, 0, sizeof(*output_pubkey));
    ARG_CHECK(keyagg_cache != NULL);
    ARG_CHECK(tweak66 != NULL);

    if (!p521_musig_keyagg_cache_load(ctx, &cache_i, keyagg_cache)) {
        return 0;
    }
    p521_scalar_set_b66(&t, tweak66, &overflow);
    if (overflow) {
        return 0;
    }
    if (!p521_eckey_pubkey_tweak_add(&cache_i.pk, &t)) {
        return 0;
    }
    p521_scalar_add(&cache_i.tweak, &cache_i.tweak, &t);
    p521_musig_keyagg_cache_save(keyagg_cache, &cache_i);
    if (output_pubkey != NULL) {
        secp521r1_pubkey_save(output_pubkey, &cache_i.pk);
    }
    return 1;
}

#endif /* SECP521R1_MODULE_MUSIG_KEYAGG_IMPL_H */
