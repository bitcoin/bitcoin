/***********************************************************************
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 ***********************************************************************/

#ifndef P521_SHA512_H
#define P521_SHA512_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint64_t s[8];
    unsigned char buf[128];
    uint64_t bytes;
} p521_sha512;

typedef struct {
    p521_sha512 inner, outer;
} p521_hmac_sha512;

typedef struct {
    unsigned char v[64];
    unsigned char k[64];
    int retry;
} p521_rfc6979_hmac_sha512;

static void p521_sha512_initialize(p521_sha512 *hash);
static void p521_sha512_write(p521_sha512 *hash, const unsigned char *data, size_t size);
static void p521_sha512_finalize(p521_sha512 *hash, unsigned char *out64);
static void p521_sha512_clear(p521_sha512 *hash);

static void p521_hmac_sha512_initialize(p521_hmac_sha512 *hash, const unsigned char *key, size_t size);
static void p521_hmac_sha512_write(p521_hmac_sha512 *hash, const unsigned char *data, size_t size);
static void p521_hmac_sha512_finalize(p521_hmac_sha512 *hash, unsigned char *out64);
static void p521_hmac_sha512_clear(p521_hmac_sha512 *hash);

static void p521_rfc6979_hmac_sha512_initialize(p521_rfc6979_hmac_sha512 *rng, const unsigned char *key, size_t keylen);
static void p521_rfc6979_hmac_sha512_generate(p521_rfc6979_hmac_sha512 *rng, unsigned char *out, size_t outlen);
static void p521_rfc6979_hmac_sha512_finalize(p521_rfc6979_hmac_sha512 *rng);

#endif /* P521_SHA512_H */
