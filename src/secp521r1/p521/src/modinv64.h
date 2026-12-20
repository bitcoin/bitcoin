/***********************************************************************
 * Copyright (c) 2020 Peter Dettman                                    *
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 **********************************************************************/

#ifndef P521_MODINV64_H
#define P521_MODINV64_H

#include "util.h"
#include "curves/secp521r1.h"

#ifndef SECP256K1_WIDEMUL_INT128
#error "modinv64 requires 128-bit wide multiplication support"
#endif

/* A signed 62-bit limb representation of integers.
 *
 * Its value is sum(v[i] * 2^(62*i), i=0..P521_MODINV64_LIMBS-1). */
typedef struct {
    int64_t v[P521_MODINV64_LIMBS];
} p521_modinv64_signed62;

typedef struct {
    /* The modulus in signed62 notation; must be odd and < 2^P521_FE_BITS (as
     * P521_MODINV64_CT_ITERS is calibrated for bit length <= P521_FE_BITS). */
    p521_modinv64_signed62 modulus;

    /* modulus^{-1} mod 2^62 */
    uint64_t modulus_inv62;
} p521_modinv64_modinfo;

/* Replace x with its modular inverse mod modinfo->modulus. x must be in range [0, modulus).
 * If x is zero, the result will be zero as well. If not, the inverse must exist (i.e., the gcd of
 * x and modulus must be 1). These rules are automatically satisfied if the modulus is prime.
 *
 * On output, all of x's limbs will be in [0, 2^62).
 */
static void p521_modinv64_var(p521_modinv64_signed62 *x, const p521_modinv64_modinfo *modinfo);

/* Same as p521_modinv64_var, but constant time in x (not in the modulus). */
static void p521_modinv64(p521_modinv64_signed62 *x, const p521_modinv64_modinfo *modinfo);

/* Compute the Jacobi symbol for (x | modinfo->modulus). x must be coprime with modulus (and thus
 * cannot be 0, as modulus >= 3). All limbs of x must be non-negative. Returns 0 if the result
 * cannot be computed. */
static int p521_jacobi64_maybe_var(const p521_modinv64_signed62 *x, const p521_modinv64_modinfo *modinfo);

#endif /* P521_MODINV64_H */
