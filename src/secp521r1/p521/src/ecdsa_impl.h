/***********************************************************************
 * Copyright (c) 2013-2015 Pieter Wuille                               *
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 ***********************************************************************/

#ifndef P521_ECDSA_IMPL_H
#define P521_ECDSA_IMPL_H

#include <string.h>

#include "scalar.h"
#include "field.h"
#include "group.h"
#include "ecmult.h"
#include "ecmult_gen.h"
#include "ecdsa.h"

static const p521_fe p521_ecdsa_const_order_as_fe = P521_FE_CONST(P521_FE_ORDER_LIMBS);
static const p521_fe p521_ecdsa_const_p_minus_order = P521_FE_CONST(P521_FE_P_MINUS_ORDER_LIMBS);

static int p521_der_read_len(size_t *len, const unsigned char **sigp, const unsigned char *sigend) {
    size_t lenleft;
    unsigned char b1;
    VERIFY_CHECK(len != NULL);
    *len = 0;
    if (*sigp >= sigend) return 0;
    b1 = *((*sigp)++);
    if (b1 == 0xFF) return 0;
    if ((b1 & 0x80) == 0) {
        *len = b1;
        return 1;
    }
    if (b1 == 0x80) return 0; /* indefinite length disallowed in DER */
    lenleft = b1 & 0x7F;
    if (lenleft > (size_t)(sigend - *sigp)) return 0;
    if (**sigp == 0) return 0; /* non-minimal length encoding */
    if (lenleft > sizeof(size_t)) return 0;
    while (lenleft > 0) {
        *len = (*len << 8) | **sigp;
        (*sigp)++;
        lenleft--;
    }
    if (*len < 128) return 0; /* non-minimal long form when short form suffices */
    if (*len > (size_t)(sigend - *sigp)) return 0;
    return 1;
}

static int p521_der_parse_integer(p521_scalar *r, const unsigned char **sig, const unsigned char *sigend) {
    int overflow = 0;
    unsigned char ra[66];
    size_t rlen;

    memset(ra, 0, sizeof(ra));
    if (*sig == sigend || **sig != 0x02) return 0;
    (*sig)++;
    if (!p521_der_read_len(&rlen, sig, sigend)) return 0;
    if (rlen == 0 || rlen > (size_t)(sigend - *sig)) return 0;
    if ((**sig & 0x80) != 0) return 0; /* negative integer disallowed */
    if (rlen > 1 && **sig == 0x00 && ((*sig)[1] & 0x80) == 0) return 0; /* excess leading zero */

    /* Strip at most one leading 0x00 sign-padding byte. */
    if (rlen > 0 && **sig == 0x00) {
        (*sig)++;
        rlen--;
    }
    if (rlen > 66) {
        /* Reject > 66 bytes (always >= 2^528 > n); strict DER requires scalar in range. */
        return 0;
    }
    if (rlen > 0) {
        memcpy(ra + (66 - rlen), *sig, rlen);
        *sig += rlen;
    }
    p521_scalar_set_b66(r, ra, &overflow);
    if (overflow) {
        /* Negative and >66-byte integers are rejected above (strict DER / Wycheproof).
         * For in-range-width integers with value >= n, map to 0 so verify rejects them. */
        p521_scalar_set_int(r, 0);
    }
    return 1;
}

static int p521_ecdsa_sig_parse(p521_scalar *rr, p521_scalar *rs, const unsigned char *sig, size_t size) {
    const unsigned char *sigend = sig + size;
    size_t rlen;
    if (sig == sigend || *(sig++) != 0x30) return 0;
    if (!p521_der_read_len(&rlen, &sig, sigend)) return 0;
    if (rlen != (size_t)(sigend - sig)) return 0;
    if (!p521_der_parse_integer(rr, &sig, sigend)) return 0;
    if (!p521_der_parse_integer(rs, &sig, sigend)) return 0;
    if (sig != sigend) return 0;
    return 1;
}

static int p521_ecdsa_sig_serialize(unsigned char *sig, size_t *size, const p521_scalar *ar, const p521_scalar *as) {
    unsigned char r[67], s[67];
    unsigned char *rp = r, *sp = s;
    size_t lenR = 67, lenS = 67;
    size_t seq_len, hdr_len, total_len;

    r[0] = 0; s[0] = 0;
    p521_scalar_get_b66(r + 1, ar);
    p521_scalar_get_b66(s + 1, as);

    while (lenR > 1 && rp[0] == 0 && rp[1] < 0x80) { lenR--; rp++; }
    while (lenS > 1 && sp[0] == 0 && sp[1] < 0x80) { lenS--; sp++; }

    seq_len = 2 + lenR + 2 + lenS;
    hdr_len = (seq_len < 128) ? 2 : 3;
    total_len = hdr_len + seq_len;

    if (*size < total_len) {
        *size = total_len;
        return 0;
    }
    *size = total_len;
    sig[0] = 0x30;
    if (seq_len < 128) {
        sig[1] = (unsigned char)seq_len;
    } else {
        sig[1] = 0x81;
        sig[2] = (unsigned char)seq_len;
    }
    sig[hdr_len] = 0x02;
    sig[hdr_len + 1] = (unsigned char)lenR;
    memcpy(sig + hdr_len + 2, rp, lenR);
    sig[hdr_len + 2 + lenR] = 0x02;
    sig[hdr_len + 3 + lenR] = (unsigned char)lenS;
    memcpy(sig + hdr_len + 4 + lenR, sp, lenS);
    return 1;
}

static int p521_ecdsa_sig_verify(const p521_scalar *sigr, const p521_scalar *sigs, const p521_ge *pubkey, const p521_scalar *message) {
    unsigned char c[66];
    p521_scalar sn, u1, u2;
    p521_gej pubkeyj, pr;

    if (p521_scalar_is_zero(sigr) || p521_scalar_is_zero(sigs)) {
        return 0;
    }

    p521_scalar_inverse_var(&sn, sigs);
    p521_scalar_mul(&u1, &sn, message);
    p521_scalar_mul(&u2, &sn, sigr);
    p521_gej_set_ge(&pubkeyj, pubkey);
    p521_ecmult(&pr, &pubkeyj, &u2, &u1);
    if (p521_gej_is_infinity(&pr)) {
        return 0;
    }

#if defined(EXHAUSTIVE_TEST_ORDER)
    {
        p521_scalar computed_r;
        p521_ge pr_ge;
        p521_ge_set_gej_var(&pr_ge, &pr);
        p521_fe_normalize_var(&pr_ge.x);
        p521_fe_get_bytes(c, &pr_ge.x);
        p521_scalar_set_b66(&computed_r, c, NULL);
        return p521_scalar_eq(sigr, &computed_r);
    }
#else
    {
        p521_fe xr;
        p521_scalar_get_b66(c, sigr);
        p521_fe_set_bytes_mod(&xr, c);
        if (p521_gej_eq_x_var(&xr, &pr)) {
            return 1;
        }
        /* Check xr + n when xr < p - n (note p - n ~= 2^259 on P-521). */
        p521_fe_normalize_var(&xr);
        if (p521_fe_cmp_var(&xr, &p521_ecdsa_const_p_minus_order) < 0) {
            p521_fe_add(&xr, &p521_ecdsa_const_order_as_fe);
            if (p521_gej_eq_x_var(&xr, &pr)) {
                return 1;
            }
        }
    }
    return 0;
#endif
}

static int p521_ecdsa_sig_sign(const p521_ecmult_gen_context *ctx, p521_scalar *sigr, p521_scalar *sigs, const p521_scalar *seckey, const p521_scalar *message, const p521_scalar *nonce, int *recid) {
    unsigned char b[66];
    p521_gej rp;
    p521_ge r;
    p521_scalar n;
    int overflow = 0;
    int high;

    p521_ecmult_gen(ctx, &rp, nonce);
    p521_ge_set_gej(&r, &rp);
    p521_fe_normalize(&r.x);
    p521_fe_normalize(&r.y);
    p521_fe_get_bytes(b, &r.x);
    p521_scalar_set_b66(sigr, b, &overflow);
    if (recid != NULL) {
        *recid = (overflow << 1) | p521_fe_is_odd(&r.y);
    }
    p521_scalar_mul(&n, sigr, seckey);
    p521_scalar_add(&n, &n, message);
    p521_scalar_inverse(sigs, nonce);
    p521_scalar_mul(sigs, sigs, &n);

    high = p521_scalar_is_high(sigs);
    p521_scalar_cond_negate(sigs, high);
    if (recid != NULL) {
        *recid ^= high;
    }

    p521_scalar_clear(&n);
    p521_gej_clear(&rp);
    p521_ge_clear(&r);
    secp256k1_memclear_explicit(b, sizeof(b));

    return (int)(!p521_scalar_is_zero(sigr)) & (int)(!p521_scalar_is_zero(sigs));
}

#endif /* P521_ECDSA_IMPL_H */
