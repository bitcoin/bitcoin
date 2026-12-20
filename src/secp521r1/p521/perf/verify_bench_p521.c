/***********************************************************************
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 ***********************************************************************/

/* NIST P-521 (secp521r1) packed66 key parse + Schnorr / ECDSA verification,
 * apples-to-apples against upstream libsecp256k1 (BIP 340). */

#include "bench_timer.h"
#include <string.h>
#include "../include/secp521r1.h"
#include "../include/secp521r1_extrakeys.h"
#include "../include/secp521r1_schnorrsig.h"

#define COUNT 64

void bench_verify_p521_schnorr(struct verify_bench_result *out, int iters, int rounds);
void bench_verify_p521_ecdsa(struct verify_bench_result *out, int iters, int rounds);

void bench_verify_p521_schnorr(struct verify_bench_result *out, int iters, int rounds) {
    static unsigned char pk[COUNT][66], sig[COUNT][132], msg[COUNT][32];
    static secp521r1_pubkey keys[COUNT];
    secp521r1_context *ctx = secp521r1_context_create(SECP521R1_CONTEXT_NONE);
    int i, j, k, sink = 0;

    secp521r1_selftest();
    out->ok = 1;
    for (i = 0; i < COUNT; i++) {
        unsigned char sk[66], aux[32], bad[132];
        secp521r1_keypair kp;
        secp521r1_pubkey p;
        size_t outlen = 66;
        memset(sk, 0, sizeof(sk));
        for (j = 1; j < 66; j++) sk[j] = (unsigned char)(i * 37 + j * 11 + 1);
        for (j = 0; j < 32; j++) {
            msg[i][j] = (unsigned char)(i * 13 + j * 7);
            aux[j] = (unsigned char)(i + j);
        }
        if (!secp521r1_keypair_create(ctx, &kp, sk) ||
            !secp521r1_keypair_pub(ctx, &p, &kp) ||
            !secp521r1_ec_pubkey_serialize(ctx, pk[i], &outlen, &p, SECP521R1_EC_PACKED) ||
            outlen != 66 ||
            !secp521r1_schnorrsig_sign(ctx, sig[i], msg[i], 32, &kp, aux) ||
            !secp521r1_ec_pubkey_parse(secp521r1_context_static, &keys[i], pk[i], 66) ||
            !secp521r1_schnorrsig_verify(secp521r1_context_static, sig[i], msg[i], 32, &keys[i])) {
            out->ok = 0;
        }
        memcpy(bad, sig[i], 132);
        bad[131] ^= 1;
        if (secp521r1_schnorrsig_verify(secp521r1_context_static, bad, msg[i], 32, &keys[i])) {
            out->ok = 0;
        }
    }
    out->parse_ns = out->verify_ns = out->both_ns = 1e30;
    for (k = 0; k < rounds; k++) {
        int64_t t0, t1, t2, t3;
        secp521r1_pubkey tmp;
        t0 = bench_now_ns();
        for (j = 0; j < iters; j++) {
            for (i = 0; i < COUNT; i++) sink += secp521r1_ec_pubkey_parse(secp521r1_context_static, &tmp, pk[i], 66);
        }
        t1 = bench_now_ns();
        for (j = 0; j < iters; j++) {
            for (i = 0; i < COUNT; i++) sink += secp521r1_schnorrsig_verify(secp521r1_context_static, sig[i], msg[i], 32, &keys[i]);
        }
        t2 = bench_now_ns();
        for (j = 0; j < iters; j++) {
            for (i = 0; i < COUNT; i++) {
                sink += secp521r1_ec_pubkey_parse(secp521r1_context_static, &tmp, pk[i], 66);
                sink += secp521r1_schnorrsig_verify(secp521r1_context_static, sig[i], msg[i], 32, &tmp);
            }
        }
        t3 = bench_now_ns();
        out->parse_ns = bench_min(out->parse_ns, (double)(t1 - t0) / ((double)iters * COUNT));
        out->verify_ns = bench_min(out->verify_ns, (double)(t2 - t1) / ((double)iters * COUNT));
        out->both_ns = bench_min(out->both_ns, (double)(t3 - t2) / ((double)iters * COUNT));
    }
    if (sink != rounds * iters * COUNT * 4) out->ok = 0;
    secp521r1_context_destroy(ctx);
}

void bench_verify_p521_ecdsa(struct verify_bench_result *out, int iters, int rounds) {
    static unsigned char pk[COUNT][66], msg64[COUNT][64];
    static secp521r1_ecdsa_signature sigs[COUNT];
    static secp521r1_pubkey keys[COUNT];
    secp521r1_context *ctx = secp521r1_context_create(SECP521R1_CONTEXT_NONE);
    int i, j, k, sink = 0;

    out->ok = 1;
    for (i = 0; i < COUNT; i++) {
        unsigned char sk[66];
        secp521r1_pubkey p;
        size_t outlen = 66;
        memset(sk, 0, sizeof(sk));
        for (j = 1; j < 66; j++) sk[j] = (unsigned char)(i * 37 + j * 11 + 1);
        for (j = 0; j < 64; j++) msg64[i][j] = (unsigned char)(i * 19 + j * 5);
        if (!secp521r1_ec_pubkey_create(ctx, &p, sk) ||
            !secp521r1_ec_pubkey_serialize(ctx, pk[i], &outlen, &p, SECP521R1_EC_PACKED) ||
            !secp521r1_ecdsa_sign(ctx, &sigs[i], msg64[i], sk, NULL, NULL) ||
            !secp521r1_ec_pubkey_parse(secp521r1_context_static, &keys[i], pk[i], 66) ||
            !secp521r1_ecdsa_verify(secp521r1_context_static, &sigs[i], msg64[i], &keys[i])) {
            out->ok = 0;
        }
    }
    out->parse_ns = out->verify_ns = out->both_ns = 1e30;
    for (k = 0; k < rounds; k++) {
        int64_t t0, t1, t2, t3;
        secp521r1_pubkey tmp;
        t0 = bench_now_ns();
        for (j = 0; j < iters; j++) {
            for (i = 0; i < COUNT; i++) sink += secp521r1_ec_pubkey_parse(secp521r1_context_static, &tmp, pk[i], 66);
        }
        t1 = bench_now_ns();
        for (j = 0; j < iters; j++) {
            for (i = 0; i < COUNT; i++) sink += secp521r1_ecdsa_verify(secp521r1_context_static, &sigs[i], msg64[i], &keys[i]);
        }
        t2 = bench_now_ns();
        for (j = 0; j < iters; j++) {
            for (i = 0; i < COUNT; i++) {
                sink += secp521r1_ec_pubkey_parse(secp521r1_context_static, &tmp, pk[i], 66);
                sink += secp521r1_ecdsa_verify(secp521r1_context_static, &sigs[i], msg64[i], &tmp);
            }
        }
        t3 = bench_now_ns();
        out->parse_ns = bench_min(out->parse_ns, (double)(t1 - t0) / ((double)iters * COUNT));
        out->verify_ns = bench_min(out->verify_ns, (double)(t2 - t1) / ((double)iters * COUNT));
        out->both_ns = bench_min(out->both_ns, (double)(t3 - t2) / ((double)iters * COUNT));
    }
    if (sink != rounds * iters * COUNT * 4) out->ok = 0;
    secp521r1_context_destroy(ctx);
}
