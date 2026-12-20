/***********************************************************************
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 ***********************************************************************/

/* Verification benchmark: secp521r1 (Schnorr + ECDSA) against upstream
 * secp256k1 (BIP 340), same compiler, flags, and harness.
 * Usage: verify_bench [iters] [rounds]. */

#include "bench_timer.h"

#include <stdio.h>
#include <stdlib.h>

void bench_verify_secp256k1(struct verify_bench_result *out, int iters, int rounds);
void bench_verify_p521_schnorr(struct verify_bench_result *out, int iters, int rounds);
void bench_verify_p521_ecdsa(struct verify_bench_result *out, int iters, int rounds);

#define ROWS 3

static int parse_pos_int(const char *s, const char *label, long max_val) {
    char *end = NULL;
    long v;
    if (s == NULL || s[0] < '0' || s[0] > '9') {
        fprintf(stderr, "verify_bench: invalid %s '%s' (must be >= 1)\n", label, s ? s : "");
        exit(1);
    }
    v = strtol(s, &end, 10);
    if (end == s || *end != '\0' || v < 1 || v > max_val) {
        fprintf(stderr, "verify_bench: invalid %s '%s' (must be in 1..%ld)\n", label, s, max_val);
        exit(1);
    }
    return (int)v;
}

int main(int argc, char **argv) {
    struct verify_bench_result r[ROWS];
    static const char *name[ROWS] = {
        "secp256k1 (BIP 340)",
        "secp521r1 (Schnorr)",
        "secp521r1 (ECDSA)"
    };
    int iters, rounds;
    int i, bad = 0;

    if (argc > 3) {
        fprintf(stderr, "Usage: %s [iters] [rounds]\n", argv[0]);
        return 1;
    }
    iters = argc > 1 ? parse_pos_int(argv[1], "iters", 10000L) : 40;
    rounds = argc > 2 ? parse_pos_int(argv[2], "rounds", 500L) : 7;

    bench_verify_secp256k1(&r[0], iters, rounds);
    bench_verify_p521_schnorr(&r[1], iters, rounds);
    bench_verify_p521_ecdsa(&r[2], iters, rounds);
    for (i = 0; i < ROWS; i++) {
        if (r[i].ok == 0) {
            fprintf(stderr, "SELF-TEST FAILED for %s: timings are not valid\n", name[i]);
            bad = 1;
        }
    }
    if (bad) return 1;

    printf("Signature verification, microseconds per signature (best of %d rounds x %d x 64 signatures)\n\n", rounds, iters);
    printf("%-22s %10s %10s %12s %8s %8s\n", "", "key parse", "verify", "parse+verify", "ratio", "weight");
    for (i = 0; i < ROWS; i++) {
        double ratio = r[i].both_ns / r[0].both_ns;
        printf("%-22s %10.2f %10.2f %12.2f %8.2f %8.0f\n",
               name[i], r[i].parse_ns / 1e3, r[i].verify_ns / 1e3,
               r[i].both_ns / 1e3, ratio, 50.0 * ratio);
    }
    printf("\nratio = parse+verify relative to secp256k1; weight = 50 * ratio.\n");
    return 0;
}
