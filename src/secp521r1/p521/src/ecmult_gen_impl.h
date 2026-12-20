/***********************************************************************
 * Copyright (c) Pieter Wuille, Gregory Maxwell, Peter Dettman         *
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 ***********************************************************************/

#ifndef P521_ECMULT_GEN_IMPL_H
#define P521_ECMULT_GEN_IMPL_H

#include "util.h"
#include "scalar.h"
#include "group.h"
#include "ecmult_gen.h"
#include "shake256_impl.h"
#include "precomputed_ecmult_gen.h"

static void p521_ecmult_gen_context_build(p521_ecmult_gen_context *ecmult_gen_ctx) {
    p521_ecmult_gen_blind(ecmult_gen_ctx, NULL);
    ecmult_gen_ctx->built = 1;
}

static int p521_ecmult_gen_context_is_built(const p521_ecmult_gen_context *ecmult_gen_ctx) {
    return ecmult_gen_ctx->built;
}

static void p521_ecmult_gen_context_clear(p521_ecmult_gen_context *ecmult_gen_ctx) {
    ecmult_gen_ctx->built = 0;
    p521_scalar_clear(&ecmult_gen_ctx->scalar_offset);
    p521_ge_clear(&ecmult_gen_ctx->ge_offset);
    p521_fe_clear(&ecmult_gen_ctx->proj_blind);
}

/* Compute scalar (2^COMB_BITS - 1) / 2 (mod n). */
static void p521_ecmult_gen_scalar_diff(p521_scalar *diff) {
    int i;
    p521_scalar neghalf;
    p521_scalar_half(&neghalf, &p521_scalar_one);
    p521_scalar_negate(&neghalf, &neghalf);

    *diff = p521_scalar_one;
    for (i = 0; i < COMB_BITS - 1; ++i) {
        p521_scalar_add(diff, diff, diff);
    }
    p521_scalar_add(diff, diff, &neghalf);
}

static void p521_ecmult_gen(const p521_ecmult_gen_context *ecmult_gen_ctx, p521_gej *r, const p521_scalar *gn) {
    uint32_t comb_off;
    p521_ge add;
    p521_fe neg;
    p521_ge_storage adds;
    p521_scalar d;
    uint32_t recoded[(COMB_BITS + 31) >> 5];
    int first = 1, i;

    VERIFY_CHECK(ecmult_gen_ctx != NULL);
    P521_SCALAR_VERIFY(gn);
    memset(&adds, 0, sizeof(adds));
    memset(recoded, 0, sizeof(recoded));

    /* Compute d = gn + scalar_offset (mod n). */
    p521_scalar_add(&d, &ecmult_gen_ctx->scalar_offset, gn);
    for (i = 0; i < 2 * P521_SC_WORDS && i < ((COMB_BITS + 31) >> 5); ++i) {
        recoded[i] = p521_scalar_get_bits_limb32(&d, (unsigned int)(32 * i), 32);
    }
    p521_scalar_clear(&d);

    comb_off = COMB_SPACING - 1;
    while (1) {
        uint32_t block;
        uint32_t bit_pos = comb_off;
        for (block = 0; block < COMB_BLOCKS; ++block) {
            uint32_t bits = 0, sign, abs, index, tooth;
            for (tooth = 0; tooth < COMB_TEETH; ++tooth) {
                uint32_t bitdata = secp256k1_rotr32(recoded[bit_pos >> 5], bit_pos & 0x1f);
                uint32_t volatile vmask = ~(1U << tooth);
                bits &= vmask;
                bits ^= bitdata << tooth;
                bit_pos += COMB_SPACING;
            }
            sign = (bits >> (COMB_TEETH - 1)) & 1;
            abs = (bits ^ ((uint32_t)0 - sign)) & (COMB_POINTS - 1);
            VERIFY_CHECK(sign == 0 || sign == 1);
            VERIFY_CHECK(abs < COMB_POINTS);

            for (index = 0; index < COMB_POINTS; ++index) {
                p521_ge_storage_cmov(&adds, &p521_ecmult_gen_prec_table[block][index], index == abs);
            }

            p521_ge_from_storage(&add, &adds);
            p521_fe_negate(&neg, &add.y, 1);
            p521_fe_cmov(&add.y, &neg, (int)sign);

            if (EXPECT(first, 0)) {
                p521_gej_set_ge(r, &add);
                p521_gej_rescale(r, &ecmult_gen_ctx->proj_blind);
                first = 0;
            } else {
                p521_gej_add_ge(r, r, &add);
            }
        }
        if (comb_off-- == 0) break;
        p521_gej_double(r, r);
    }

    p521_gej_add_ge(r, r, &ecmult_gen_ctx->ge_offset);

    secp256k1_memclear_explicit(recoded, sizeof(recoded));
    secp256k1_memclear_explicit(&adds, sizeof(adds));
    p521_ge_clear(&add);
    p521_fe_clear(&neg);
}

/* Re-blind ecmult_gen_ctx using SHAKE256 (256-bit security).
 * If seed32 == NULL, resets to deterministic default blinding. */
static void p521_ecmult_gen_blind(p521_ecmult_gen_context *ecmult_gen_ctx, const unsigned char *seed32) {
    p521_scalar b;
    p521_scalar diff;
    p521_gej gb;
    p521_fe f;
    unsigned char nonce[66];
    unsigned char keydata[66];
    unsigned char blind_out[132];
    p521_shake256 st;
    static const unsigned char tag[16] = { 'p','5','2','1','/','g','e','n','_','b','l','i','n','d','/','1' };

    if (seed32 == NULL) {
        /* Unblinded deterministic initial state: proj_blind = 1, ge_offset = G, scalar_offset = diff - 1. */
        p521_ge_set_xy(&ecmult_gen_ctx->ge_offset, &p521_ge_const_g.x, &p521_ge_const_g.y);
        p521_ecmult_gen_scalar_diff(&diff);
        p521_scalar_negate(&b, &p521_scalar_one);
        p521_scalar_add(&ecmult_gen_ctx->scalar_offset, &diff, &b);
        p521_fe_set_int(&ecmult_gen_ctx->proj_blind, 1);
        p521_scalar_clear(&b);
        p521_scalar_clear(&diff);
        return;
    }

    /* Mix previous scalar_offset with seed32 via SHAKE256 -> 66B proj_blind || 66B scalar_blind. */
    p521_scalar_get_b66(keydata, &ecmult_gen_ctx->scalar_offset);
    p521_shake256_initialize(&st);
    p521_shake256_write(&st, tag, sizeof(tag));
    p521_shake256_write(&st, keydata, sizeof(keydata));
    p521_shake256_write(&st, seed32, 32);
    p521_shake256_finalize(&st);
    p521_shake256_squeeze(&st, blind_out, sizeof(blind_out));
    p521_shake256_clear(&st);

    /* Nonzero projective blind f. */
    p521_fe_set_bytes_mod(&f, blind_out);
    p521_fe_cmov(&f, &p521_fe_one, p521_fe_normalizes_to_zero(&f));
    ecmult_gen_ctx->proj_blind = f;

    /* Nonzero scalar blind b (so ge_offset = b*G is never infinity). */
    memcpy(nonce, blind_out + 66, 66);
    p521_scalar_set_b66_wide(&b, nonce);
    p521_scalar_cmov(&b, &p521_scalar_one, p521_scalar_is_zero(&b));

    /* Compute ge_offset = b * G using current blinding, then install new offset. */
    p521_ecmult_gen(ecmult_gen_ctx, &gb, &b);
    p521_ge_set_gej(&ecmult_gen_ctx->ge_offset, &gb);
    p521_ecmult_gen_scalar_diff(&diff);
    p521_scalar_negate(&b, &b);
    p521_scalar_add(&ecmult_gen_ctx->scalar_offset, &diff, &b);

    p521_scalar_clear(&b);
    p521_scalar_clear(&diff);
    p521_gej_clear(&gb);
    p521_fe_clear(&f);
    secp256k1_memclear_explicit(nonce, sizeof(nonce));
    secp256k1_memclear_explicit(keydata, sizeof(keydata));
    secp256k1_memclear_explicit(blind_out, sizeof(blind_out));
}

#endif /* P521_ECMULT_GEN_IMPL_H */
