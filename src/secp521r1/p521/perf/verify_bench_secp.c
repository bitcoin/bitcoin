/***********************************************************************
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 ***********************************************************************/

/* Upstream libsecp256k1 (BIP 340) baseline: x-only key parse and
 * schnorrsig_verify, built from this repository's src/ with the same
 * compiler and flags. */

#include "bench_timer.h"
#include <string.h>
#include "secp256k1.h"
#include "secp256k1_extrakeys.h"
#include "secp256k1_schnorrsig.h"

#define COUNT 64

void bench_verify_secp256k1(struct verify_bench_result *out, int iters, int rounds);

void bench_verify_secp256k1(struct verify_bench_result *out, int iters, int rounds) {
    static unsigned char pk[COUNT][32], sig[COUNT][64], msg[COUNT][32];
    static secp256k1_xonly_pubkey keys[COUNT];
    secp256k1_context *ctx = secp256k1_context_create(SECP256K1_CONTEXT_NONE);
    int i, j, k, sink = 0;

    out->ok = 1;
    for (i = 0; i < COUNT; i++) {
        unsigned char sk[32], aux[32];
        secp256k1_keypair kp;
        secp256k1_xonly_pubkey x;
        for (j = 0; j < 32; j++) {
            sk[j] = (unsigned char)(i * 37 + j * 11 + 1);
            msg[i][j] = (unsigned char)(i * 13 + j * 7);
            aux[j] = (unsigned char)(i + j);
        }
        if (!secp256k1_keypair_create(ctx, &kp, sk) ||
            !secp256k1_keypair_xonly_pub(ctx, &x, NULL, &kp) ||
            !secp256k1_xonly_pubkey_serialize(ctx, pk[i], &x) ||
            !secp256k1_schnorrsig_sign32(ctx, sig[i], msg[i], &kp, aux) ||
            !secp256k1_xonly_pubkey_parse(ctx, &keys[i], pk[i]) ||
            !secp256k1_schnorrsig_verify(ctx, sig[i], msg[i], 32, &keys[i])) {
            out->ok = 0;
        }
    }
    out->parse_ns = out->verify_ns = out->both_ns = 1e30;
    for (k = 0; k < rounds; k++) {
        int64_t t0, t1, t2, t3;
        secp256k1_xonly_pubkey tmp;
        t0 = bench_now_ns();
        for (j = 0; j < iters; j++) {
            for (i = 0; i < COUNT; i++) sink += secp256k1_xonly_pubkey_parse(ctx, &tmp, pk[i]);
        }
        t1 = bench_now_ns();
        for (j = 0; j < iters; j++) {
            for (i = 0; i < COUNT; i++) sink += secp256k1_schnorrsig_verify(ctx, sig[i], msg[i], 32, &keys[i]);
        }
        t2 = bench_now_ns();
        for (j = 0; j < iters; j++) {
            for (i = 0; i < COUNT; i++) {
                sink += secp256k1_xonly_pubkey_parse(ctx, &tmp, pk[i]);
                sink += secp256k1_schnorrsig_verify(ctx, sig[i], msg[i], 32, &tmp);
            }
        }
        t3 = bench_now_ns();
        out->parse_ns = bench_min(out->parse_ns, (double)(t1 - t0) / ((double)iters * COUNT));
        out->verify_ns = bench_min(out->verify_ns, (double)(t2 - t1) / ((double)iters * COUNT));
        out->both_ns = bench_min(out->both_ns, (double)(t3 - t2) / ((double)iters * COUNT));
    }
    if (sink != rounds * iters * COUNT * 4) out->ok = 0;
    secp256k1_context_destroy(ctx);
}
