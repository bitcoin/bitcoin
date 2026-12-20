/***********************************************************************
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 ***********************************************************************/

#ifndef P521_SHAKE256_IMPL_H
#define P521_SHAKE256_IMPL_H

#include <string.h>

#include "shake256.h"
#include "util.h"

#define P521_SHAKE256_RATE 136

static const uint64_t p521_keccak_rc[24] = {
    0x0000000000000001ULL, 0x0000000000008082ULL, 0x800000000000808aULL, 0x8000000080008000ULL,
    0x000000000000808bULL, 0x0000000080000001ULL, 0x8000000080008081ULL, 0x8000000000008009ULL,
    0x000000000000008aULL, 0x0000000000000088ULL, 0x0000000080008009ULL, 0x000000008000000aULL,
    0x000000008000808bULL, 0x800000000000008bULL, 0x8000000000008089ULL, 0x8000000000008003ULL,
    0x8000000000008002ULL, 0x8000000000000080ULL, 0x000000000000800aULL, 0x800000008000000aULL,
    0x8000000080008081ULL, 0x8000000000008080ULL, 0x0000000080000001ULL, 0x8000000080008008ULL
};

static const unsigned char p521_keccak_rot[24] = {
    1,  3,  6,  10, 15, 21, 28, 36, 45, 55, 2,  14,
    27, 41, 56, 8,  25, 43, 62, 18, 39, 61, 20, 44
};

static const unsigned char p521_keccak_piln[24] = {
    10, 7,  11, 17, 18, 3, 5,  16, 8,  21, 24, 4,
    15, 23, 19, 13, 12, 2, 20, 14, 22, 9,  6,  1
};

static SECP256K1_INLINE uint64_t p521_rol64(uint64_t x, unsigned int s) {
    return (x << s) | (x >> (64U - s));
}

static void p521_keccak_f1600(uint64_t st[25]) {
    int round, i, j;
    uint64_t bc[5], t;

    for (round = 0; round < 24; round++) {
        /* Theta */
        for (i = 0; i < 5; i++) {
            bc[i] = st[i] ^ st[i + 5] ^ st[i + 10] ^ st[i + 15] ^ st[i + 20];
        }
        for (i = 0; i < 5; i++) {
            t = bc[(i + 4) % 5] ^ p521_rol64(bc[(i + 1) % 5], 1);
            for (j = 0; j < 25; j += 5) {
                st[j + i] ^= t;
            }
        }
        /* Rho + Pi */
        t = st[1];
        for (i = 0; i < 24; i++) {
            j = (int)p521_keccak_piln[i];
            bc[0] = st[j];
            st[j] = p521_rol64(t, (unsigned int)p521_keccak_rot[i]);
            t = bc[0];
        }
        /* Chi */
        for (j = 0; j < 25; j += 5) {
            for (i = 0; i < 5; i++) bc[i] = st[j + i];
            for (i = 0; i < 5; i++) {
                st[j + i] ^= (~bc[(i + 1) % 5]) & bc[(i + 2) % 5];
            }
        }
        /* Iota */
        st[0] ^= p521_keccak_rc[round];
    }
    secp256k1_memclear_explicit(bc, sizeof(bc));
    secp256k1_memclear_explicit(&t, sizeof(t));
}

static void p521_shake256_initialize(p521_shake256 *st) {
    memset(st->s, 0, sizeof(st->s));
    st->pos = 0;
    st->finalized = 0;
}

static void p521_shake256_write(p521_shake256 *st, const unsigned char *data, size_t len) {
    size_t i;
    VERIFY_CHECK(!st->finalized);
    for (i = 0; i < len; i++) {
        st->s[st->pos >> 3] ^= ((uint64_t)data[i]) << ((st->pos & 7U) << 3);
        st->pos++;
        if (st->pos == P521_SHAKE256_RATE) {
            p521_keccak_f1600(st->s);
            st->pos = 0;
        }
    }
}

static void p521_shake256_finalize(p521_shake256 *st) {
    VERIFY_CHECK(!st->finalized);
    /* SHAKE256 domain separation suffix 0x1F and multi-rate padding final bit 0x80. */
    st->s[st->pos >> 3] ^= ((uint64_t)0x1fU) << ((st->pos & 7U) << 3);
    st->s[(P521_SHAKE256_RATE - 1) >> 3] ^= ((uint64_t)0x80U) << (((P521_SHAKE256_RATE - 1) & 7U) << 3);
    p521_keccak_f1600(st->s);
    st->pos = 0;
    st->finalized = 1;
}

static void p521_shake256_squeeze(p521_shake256 *st, unsigned char *out, size_t len) {
    size_t i;
    VERIFY_CHECK(st->finalized);
    for (i = 0; i < len; i++) {
        if (st->pos == P521_SHAKE256_RATE) {
            p521_keccak_f1600(st->s);
            st->pos = 0;
        }
        out[i] = (unsigned char)((st->s[st->pos >> 3] >> ((st->pos & 7U) << 3)) & 0xffU);
        st->pos++;
    }
}

static void p521_shake256_clear(p521_shake256 *st) {
    secp256k1_memclear_explicit(st, sizeof(*st));
}

static void p521_shake256_v4_write_frame(p521_shake256 *st, const unsigned char *data, size_t len) {
    unsigned char lenbuf[8];
    secp256k1_write_be64(lenbuf, (uint64_t)len);
    p521_shake256_write(st, lenbuf, 8);
    if (len > 0) {
        p521_shake256_write(st, data, len);
    }
}

static void p521_shake256_v4_init(p521_shake256 *st, const char *tag, size_t tag_len, uint64_t out_len) {
    static const unsigned char domain_suite[10] = { 'l','i','b','p','5','2','1','/','v','4' };
    static const unsigned char domain_hash[8] = { 'S','H','A','K','E','2','5','6' };
    unsigned char outlenbuf[8];
    p521_shake256_initialize(st);
    p521_shake256_v4_write_frame(st, domain_suite, sizeof(domain_suite));
    p521_shake256_v4_write_frame(st, domain_hash, sizeof(domain_hash));
    p521_shake256_v4_write_frame(st, (const unsigned char *)tag, tag_len);
    secp256k1_write_be64(outlenbuf, out_len);
    p521_shake256_write(st, outlenbuf, 8);
}

static void p521_shake256_v4_finish(p521_shake256 *st, unsigned char *out, size_t out_len) {
    p521_shake256_finalize(st);
    p521_shake256_squeeze(st, out, out_len);
    p521_shake256_clear(st);
}

#endif /* P521_SHAKE256_IMPL_H */
