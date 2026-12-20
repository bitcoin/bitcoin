/***********************************************************************
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 ***********************************************************************/

#ifndef P521_BENCH_TIMER_H
#define P521_BENCH_TIMER_H

#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#if defined(_WIN32)
#include <windows.h>
#else
#include <time.h>
#endif

struct fe_bench_result {
    double mul_ns, sqr_ns, inv_var_ns, sqrt_ns;
    int sink;
};

static int64_t bench_now_ns(void) {
#if defined(_WIN32)
    static LARGE_INTEGER freq;
    LARGE_INTEGER cnt;
    if (freq.QuadPart == 0 && !QueryPerformanceFrequency(&freq)) {
        fprintf(stderr, "bench_now_ns: QueryPerformanceFrequency failed\n");
        exit(1);
    }
    if (!QueryPerformanceCounter(&cnt)) {
        fprintf(stderr, "bench_now_ns: QueryPerformanceCounter failed\n");
        exit(1);
    }
    return (int64_t)(((double)cnt.QuadPart * 1e9) / (double)freq.QuadPart);
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        fprintf(stderr, "bench_now_ns: clock_gettime(CLOCK_MONOTONIC) failed\n");
        exit(1);
    }
    return (int64_t)ts.tv_sec * 1000000000LL + (int64_t)ts.tv_nsec;
#endif
}

struct verify_bench_result {
    double parse_ns, verify_ns, both_ns;
    int ok;
};

static double bench_min(double a, double b) { return a < b ? a : b; }

#endif
