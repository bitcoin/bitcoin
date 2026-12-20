/***********************************************************************
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 ***********************************************************************/

#include "bench_timer.h"
#include <stdio.h>
#include "../../src/util.h"

void bench_fe_upstream(struct fe_bench_result *out, int iters);
void bench_fe_p521(struct fe_bench_result *out, int iters);

static void row(const char *name, void (*f)(struct fe_bench_result *, int)) {
    struct fe_bench_result r;
    f(&r, 2000000);
    printf("%-34s %8.2f %8.2f %10.1f %10.1f\n",
           name, r.mul_ns, r.sqr_ns, r.inv_var_ns, r.sqrt_ns);
}

int main(void) {
    printf("%-34s %8s %8s %10s %10s   (ns)\n",
           "field", "mul", "sqr", "inv_var", "sqrt");
#if defined(SECP256K1_WIDEMUL_INT64)
    row("secp256k1 upstream field_10x26", bench_fe_upstream);
    row("secp521r1 field_21x25", bench_fe_p521);
#else
    row("secp256k1 upstream field_5x52", bench_fe_upstream);
    row("secp521r1 field_9x58", bench_fe_p521);
#endif
    return 0;
}
