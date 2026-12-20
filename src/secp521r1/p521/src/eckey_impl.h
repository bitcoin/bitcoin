/***********************************************************************
 * Copyright (c) 2013, 2014 Pieter Wuille                              *
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 ***********************************************************************/

#ifndef P521_ECKEY_IMPL_H
#define P521_ECKEY_IMPL_H

#include <string.h>

#include "eckey.h"
#include "scalar.h"
#include "field.h"
#include "group.h"
#include "ecmult_gen.h"
#include "ecmult_const.h"

#define P521_PUBKEY_MODE_PACKED       0U
#define P521_PUBKEY_MODE_COMPRESSED   1U
#define P521_PUBKEY_MODE_UNCOMPRESSED 2U

static int p521_eckey_pubkey_parse_packed(p521_ge *elem, const unsigned char *pub66) {
    unsigned char xbuf[66];
    p521_fe x;
    int y_odd;

    /* Bits 6..1 of byte 0 MUST be zero (6 zero bits; first byte in {0x00, 0x01, 0x80, 0x81}). */
    if ((pub66[0] & 0x7eU) != 0) {
        return 0;
    }
    y_odd = (pub66[0] >> 7) & 1;
    xbuf[0] = pub66[0] & 0x01U;
    memcpy(xbuf + 1, pub66 + 1, 65);
    if (!p521_fe_set_bytes_limit(&x, xbuf)) {
        return 0;
    }
    return p521_ge_set_xo_var(elem, &x, y_odd);
}

static int p521_eckey_pubkey_serialize_packed(p521_ge *elem, unsigned char *pub66) {
    if (p521_ge_is_infinity(elem)) {
        return 0;
    }
    p521_fe_normalize_var(&elem->x);
    p521_fe_normalize_var(&elem->y);
    p521_fe_get_bytes(pub66, &elem->x);
    VERIFY_CHECK((pub66[0] & 0xfeU) == 0);
    if (p521_fe_is_odd(&elem->y)) {
        pub66[0] |= 0x80U;
    }
    return 1;
}

static int p521_eckey_pubkey_parse(p521_ge *elem, const unsigned char *pub, size_t size) {
    if (size == 66) {
        return p521_eckey_pubkey_parse_packed(elem, pub);
    } else if (size == 67 && (pub[0] == 0x02 || pub[0] == 0x03)) {
        p521_fe x;
        if (!p521_fe_set_bytes_limit(&x, pub + 1)) {
            return 0;
        }
        return p521_ge_set_xo_var(elem, &x, pub[0] == 0x03);
    } else if (size == 133 && (pub[0] == 0x04 || pub[0] == 0x06 || pub[0] == 0x07)) {
        p521_fe x, y;
        if (!p521_fe_set_bytes_limit(&x, pub + 1)) {
            return 0;
        }
        if (!p521_fe_set_bytes_limit(&y, pub + 67)) {
            return 0;
        }
        if ((pub[0] == 0x06 || pub[0] == 0x07) && p521_fe_is_odd(&y) != (pub[0] == 0x07)) {
            return 0;
        }
        p521_ge_set_xy(elem, &x, &y);
        return p521_ge_is_valid_var(elem);
    } else {
        return 0;
    }
}

static int p521_eckey_pubkey_serialize(p521_ge *elem, unsigned char *pub, size_t *size, unsigned int mode) {
    if (p521_ge_is_infinity(elem)) {
        return 0;
    }
    p521_fe_normalize_var(&elem->x);
    p521_fe_normalize_var(&elem->y);
    if (mode == P521_PUBKEY_MODE_PACKED) {
        *size = 66;
        return p521_eckey_pubkey_serialize_packed(elem, pub);
    } else if (mode == P521_PUBKEY_MODE_COMPRESSED) {
        *size = 67;
        pub[0] = p521_fe_is_odd(&elem->y) ? 0x03 : 0x02;
        p521_fe_get_bytes(pub + 1, &elem->x);
        return 1;
    } else if (mode == P521_PUBKEY_MODE_UNCOMPRESSED) {
        *size = 133;
        pub[0] = 0x04;
        p521_fe_get_bytes(pub + 1, &elem->x);
        p521_fe_get_bytes(pub + 67, &elem->y);
        return 1;
    }
    return 0;
}

static int p521_eckey_privkey_tweak_add(p521_scalar *key, const p521_scalar *tweak) {
    p521_scalar_add(key, key, tweak);
    return !p521_scalar_is_zero(key);
}

static int p521_eckey_pubkey_tweak_add(p521_ge *key, const p521_scalar *tweak) {
    p521_gej pt;
    p521_scalar one;
    p521_gej_set_ge(&pt, key);
    p521_scalar_set_int(&one, 1);
    p521_ecmult(&pt, &pt, &one, tweak);
    if (p521_gej_is_infinity(&pt)) {
        return 0;
    }
    p521_ge_set_gej_var(key, &pt);
    return 1;
}

static int p521_eckey_privkey_tweak_mul(p521_scalar *key, const p521_scalar *tweak) {
    int ret = !p521_scalar_is_zero(tweak);
    p521_scalar_mul(key, key, tweak);
    return ret;
}

static int p521_eckey_pubkey_tweak_mul(p521_ge *key, const p521_scalar *tweak) {
    p521_gej pt;
    if (p521_scalar_is_zero(tweak)) {
        return 0;
    }
    p521_ecmult_const(&pt, key, tweak);
    p521_ge_set_gej(key, &pt);
    p521_gej_clear(&pt);
    return 1;
}

#endif /* P521_ECKEY_IMPL_H */
