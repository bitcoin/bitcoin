/***********************************************************************
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 ***********************************************************************/

#ifndef P521_SHAKE256_H
#define P521_SHAKE256_H

#include <stddef.h>
#include <stdint.h>

/* SHAKE256 (FIPS 202) streaming state: rate = 136 bytes (17 x 64-bit lanes). */
typedef struct {
    uint64_t s[25];
    size_t pos;
    int finalized;
} p521_shake256;

static void p521_shake256_initialize(p521_shake256 *st);
static void p521_shake256_write(p521_shake256 *st, const unsigned char *data, size_t len);
static void p521_shake256_finalize(p521_shake256 *st);
static void p521_shake256_squeeze(p521_shake256 *st, unsigned char *out, size_t len);
static void p521_shake256_clear(p521_shake256 *st);

/* Roasbeef libp521/v4 length-framed SHAKE256 domain separation:
 *   F(x) = U64_BE(len(x)) || x
 *   D(L, tag, in1, ...) = SHAKE256(F("libp521/v4") || F("SHAKE256") || F(tag) || U64_BE(L) || F(in1) || ...)
 *   H(tag, in1, ...)    = int(D(66, tag, in1, ...)) mod n
 */
static void p521_shake256_v4_init(p521_shake256 *st, const char *tag, size_t tag_len, uint64_t out_len);
static void p521_shake256_v4_write_frame(p521_shake256 *st, const unsigned char *data, size_t len);
static void p521_shake256_v4_finish(p521_shake256 *st, unsigned char *out, size_t out_len);

#endif /* P521_SHAKE256_H */
