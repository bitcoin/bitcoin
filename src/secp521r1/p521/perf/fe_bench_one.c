/***********************************************************************
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 ***********************************************************************/

/* Field micro-benchmark for upstream libsecp256k1 vs secp521r1. */

#include "bench_timer.h"
#ifdef BENCH_UPSTREAM
#include "../../src/int128_impl.h"
#include "../../src/field_impl.h"
#define FE_BYTES 32
#define FE_T secp256k1_fe
#define FE_SET(r, b) secp256k1_fe_set_b32_limit(r, b)
#define FE_MUL(r, a, b) secp256k1_fe_mul(r, a, b)
#define FE_SQR(r, a) secp256k1_fe_sqr(r, a)
#define FE_INV_VAR(r, a) secp256k1_fe_inv_var(r, a)
#define FE_SQRT(r, a) secp256k1_fe_sqrt(r, a)
#define FE_ADD(r, a) secp256k1_fe_add(r, a)
#define FE_NORM_WEAK(r) secp256k1_fe_normalize_weak(r)
#define FE_NORM(r) secp256k1_fe_normalize(r)
#else
#include "field_impl.h"
#define FE_BYTES 66
#define FE_T p521_fe
#define FE_SET(r, b) p521_fe_set_bytes_limit(r, b)
#define FE_MUL(r, a, b) p521_fe_mul(r, a, b)
#define FE_SQR(r, a) p521_fe_sqr(r, a)
#define FE_INV_VAR(r, a) p521_fe_inv_var(r, a)
#define FE_SQRT(r, a) p521_fe_sqrt(r, a)
#define FE_ADD(r, a) p521_fe_add(r, a)
#define FE_NORM_WEAK(r) p521_fe_normalize_weak(r)
#define FE_NORM(r) p521_fe_normalize(r)
#endif

#define CAT2(a, b) a##b
#define CAT(a, b) CAT2(a, b)

void CAT(bench_fe_, BENCH_TAG)(struct fe_bench_result *out, int iters);

void CAT(bench_fe_, BENCH_TAG)(struct fe_bench_result *out, int iters) {
    unsigned char b1[FE_BYTES], b2[FE_BYTES];
    FE_T x, y, t;
    int i, rep;
    int64_t t0;
    double best;

    for (i = 0; i < FE_BYTES; i++) {
        b1[i] = (unsigned char)(0x3c + 7 * i);
        b2[i] = (unsigned char)(0x51 + 13 * i);
    }
    b1[0] = 0x01;
    b2[0] = 0x01;
    FE_SET(&x, b1);
    FE_SET(&y, b2);

    best = 1e30;
    for (rep = 0; rep < 5; rep++) {
        t0 = bench_now_ns();
        for (i = 0; i < iters; i++) FE_MUL(&x, &x, &y);
        best = bench_min(best, (double)(bench_now_ns() - t0) / iters);
    }
    out->mul_ns = best;

    best = 1e30;
    for (rep = 0; rep < 5; rep++) {
        t0 = bench_now_ns();
        for (i = 0; i < iters; i++) FE_SQR(&x, &x);
        best = bench_min(best, (double)(bench_now_ns() - t0) / iters);
    }
    out->sqr_ns = best;

    best = 1e30;
    for (rep = 0; rep < 5; rep++) {
        t0 = bench_now_ns();
        for (i = 0; i < iters / 50; i++) {
            FE_INV_VAR(&t, &x);
            FE_ADD(&x, &t);
            FE_NORM_WEAK(&x);
        }
        best = bench_min(best, (double)(bench_now_ns() - t0) / (iters / 50));
    }
    out->inv_var_ns = best;

    best = 1e30;
    for (rep = 0; rep < 5; rep++) {
        t0 = bench_now_ns();
        for (i = 0; i < iters / 200; i++) {
            FE_SQRT(&t, &x);
            FE_ADD(&x, &t);
            FE_NORM_WEAK(&x);
        }
        best = bench_min(best, (double)(bench_now_ns() - t0) / (iters / 200));
    }
    out->sqrt_ns = best;

    FE_NORM(&x);
    out->sink = (int)(x.n[0] & 1);
}
