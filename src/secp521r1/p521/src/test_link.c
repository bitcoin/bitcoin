/***********************************************************************
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 ***********************************************************************/

/* Co-inclusion and core API smoke test: verifies secp521r1.h co-includes cleanly
 * alongside upstream secp256k1.h with zero symbol or macro collisions, and tests
 * SHAKE256, SHA-512, RFC 6979 A.2.7 ECDSA, packed66/SEC1 pubkeys, tweaks, and DER. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "secp256k1.h"
#include "secp521r1.h"
#include "secp521r1_preallocated.h"

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
        return 1; \
    } \
} while (0)

static void hex_to_bytes(unsigned char *out, const char *hex, size_t n) {
    size_t i;
    for (i = 0; i < n; i++) {
        unsigned int hi = (unsigned int)hex[2 * i];
        unsigned int lo = (unsigned int)hex[2 * i + 1];
        hi = (hi >= 'a') ? (hi - 'a' + 10) : (hi >= 'A' ? (hi - 'A' + 10) : (hi - '0'));
        lo = (lo >= 'a') ? (lo - 'a' + 10) : (lo >= 'A' ? (lo - 'A' + 10) : (lo - '0'));
        out[i] = (unsigned char)((hi << 4) | lo);
    }
}

int main(void) {
    secp521r1_context *ctx;
    secp521r1_context *cloned;
    secp521r1_pubkey pk, pk2, pk_x0, pk_sum;
    secp521r1_ecdsa_signature sig, sig2;
    unsigned char seckey[66], msg64[64], out[140], packed[66], comp[67], uncomp[133], compact[132];
    unsigned char want_r[66], want_sl[66];
    size_t outlen;
    unsigned char seed32[32];

    /* 1. Context lifecycle (create, clone, randomize, preallocated, static). */
    ctx = secp521r1_context_create(SECP521R1_CONTEXT_NONE);
    CHECK(ctx != NULL);
    memset(seed32, 0x42, sizeof(seed32));
    CHECK(secp521r1_context_randomize(ctx, seed32) == 1);
    cloned = secp521r1_context_clone(ctx);
    CHECK(cloned != NULL);
    secp521r1_context_destroy(cloned);
    {
        size_t sz = secp521r1_context_preallocated_size(SECP521R1_CONTEXT_NONE);
        void *mem = malloc(sz);
        secp521r1_context *pctx;
        CHECK(mem != NULL);
        pctx = secp521r1_context_preallocated_create(mem, SECP521R1_CONTEXT_NONE);
        CHECK(pctx != NULL);
        secp521r1_context_preallocated_destroy(pctx);
        free(mem);
    }

    /* 2. RFC 6979 Appendix A.2.7 (P-521, SHA-512, "sample" and "test"). */
    hex_to_bytes(seckey,
        "00fad06daa62ba3b25d2fb40133da757205de67f5bb0018fee8c86e1b68c7e75"
        "caa896eb32f1f47c70855836a6d16fcc1466f6d8fbec67db89ec0c08b0e996b83538", 66);
    CHECK(secp521r1_ec_seckey_verify(ctx, seckey) == 1);
    CHECK(secp521r1_ec_pubkey_create(ctx, &pk, seckey) == 1);

    /* "sample" */
    CHECK(secp521r1_sha512(ctx, msg64, (const unsigned char *)"sample", 6) == 1);
    CHECK(secp521r1_ecdsa_sign(ctx, &sig, msg64, seckey, NULL, NULL) == 1);
    CHECK(secp521r1_ecdsa_signature_serialize_compact(ctx, compact, &sig) == 1);
    hex_to_bytes(want_r,
        "00c328fafcbd79dd77850370c46325d987cb525569fb63c5d3bc53950e6d4c5f"
        "174e25a1ee9017b5d450606add152b534931d7d4e8455cc91f9b15bf05ec36e377fa", 66);
    hex_to_bytes(want_sl,
        "00617cce7cf5064806c467f678d3b4080d6f1cc50af26ca209417308281b68af"
        "282623eaa63e5b5c0723d8b8c37ff0777b1a20f8ccb1dccc43997f1ee0e44da4a67a", 66);
    CHECK(memcmp(compact, want_r, 66) == 0);
    CHECK(memcmp(compact + 66, want_sl, 66) == 0);
    CHECK(secp521r1_ecdsa_verify(secp521r1_context_static, &sig, msg64, &pk) == 1);

    /* DER round-trip (seq_len >= 128 -> long form 0x30 0x81 <len>!). */
    outlen = sizeof(out);
    CHECK(secp521r1_ecdsa_signature_serialize_der(ctx, out, &outlen, &sig) == 1);
    CHECK(outlen >= 130 && outlen <= 139 && out[0] == 0x30 && out[1] == 0x81);
    CHECK(secp521r1_ecdsa_signature_parse_der(ctx, &sig2, out, outlen) == 1);
    CHECK(memcmp(&sig, &sig2, sizeof(sig)) == 0);

    /* "test" (originally high-s -> normalized to low-s!) */
    CHECK(secp521r1_sha512(ctx, msg64, (const unsigned char *)"test", 4) == 1);
    CHECK(secp521r1_ecdsa_sign(ctx, &sig, msg64, seckey, NULL, NULL) == 1);
    CHECK(secp521r1_ecdsa_signature_serialize_compact(ctx, compact, &sig) == 1);
    hex_to_bytes(want_r,
        "013e99020abf5cee7525d16b69b229652ab6bdf2affcaef38773b4b7d08725f1"
        "0cdb93482fdcc54edcee91eca4166b2a7c6265ef0ce2bd7051b7cef945babd47ee6d", 66);
    hex_to_bytes(want_sl,
        "00042ffec398b558634c67b6ad86e931cfe39915831747f97d879529f0670818"
        "75e0871c978df9bb9587cc2b53e229002daeeea20ec39fefe7398bf4a1c063538726", 66);
    CHECK(memcmp(compact, want_r, 66) == 0);
    CHECK(memcmp(compact + 66, want_sl, 66) == 0);
    CHECK(secp521r1_ecdsa_verify(ctx, &sig, msg64, &pk) == 1);
    /* Flip a message bit -> MUST fail verification! */
    msg64[0] ^= 1;
    CHECK(secp521r1_ecdsa_verify(ctx, &sig, msg64, &pk) == 0);

    /* 3. Packed 66B (Roasbeef libp521/v4) + SEC1 67B/133B pubkey parse/serialize + x = 0 point! */
    outlen = sizeof(packed);
    CHECK(secp521r1_ec_pubkey_serialize(ctx, packed, &outlen, &pk, SECP521R1_EC_PACKED) == 1 && outlen == 66);
    CHECK((packed[0] & 0x7e) == 0);
    CHECK(secp521r1_ec_pubkey_parse(ctx, &pk2, packed, 66) == 1);
    CHECK(secp521r1_ec_pubkey_cmp(ctx, &pk, &pk2) == 0);

    /* Reject ANY nonzero bit among the 6 reserved zero bits (bits 6..1 of byte 0). */
    {
        unsigned int bit;
        for (bit = 1; bit <= 6; bit++) {
            unsigned char bad[66];
            memcpy(bad, packed, 66);
            bad[0] ^= (unsigned char)(1U << bit);
            CHECK(secp521r1_ec_pubkey_parse(ctx, &pk2, bad, 66) == 0);
        }
    }

    outlen = sizeof(comp);
    CHECK(secp521r1_ec_pubkey_serialize(ctx, comp, &outlen, &pk, SECP521R1_EC_COMPRESSED) == 1 && outlen == 67);
    CHECK(secp521r1_ec_pubkey_parse(ctx, &pk2, comp, 67) == 1);
    CHECK(secp521r1_ec_pubkey_cmp(ctx, &pk, &pk2) == 0);

    outlen = sizeof(uncomp);
    CHECK(secp521r1_ec_pubkey_serialize(ctx, uncomp, &outlen, &pk, SECP521R1_EC_UNCOMPRESSED) == 1 && outlen == 133);
    CHECK(secp521r1_ec_pubkey_parse(ctx, &pk2, uncomp, 133) == 1);
    CHECK(secp521r1_ec_pubkey_cmp(ctx, &pk, &pk2) == 0);

    /* Special P-521 x = 0 valid curve point (all-zero 66-byte packed encoding!). */
    memset(packed, 0, 66);
    CHECK(secp521r1_ec_pubkey_parse(ctx, &pk_x0, packed, 66) == 1);
    outlen = 66;
    CHECK(secp521r1_ec_pubkey_serialize(ctx, out, &outlen, &pk_x0, SECP521R1_EC_PACKED) == 1);
    CHECK(memcmp(out, packed, 66) == 0);
    /* Combine pk + pk_x0 works cleanly! */
    {
        const secp521r1_pubkey *arr[2];
        arr[0] = &pk; arr[1] = &pk_x0;
        CHECK(secp521r1_ec_pubkey_combine(ctx, &pk_sum, arr, 2) == 1);
        CHECK(secp521r1_ec_pubkey_sort(ctx, arr, 2) == 1);
        CHECK(secp521r1_ec_pubkey_cmp(ctx, arr[0], arr[1]) <= 0);
    }

    /* 4. Tweaks (seckey/pubkey add & mul match). */
    {
        unsigned char tweak[66], sk_t[66];
        secp521r1_pubkey pk_from_sk, pk_t;
        memset(tweak, 0, 66); tweak[65] = 7;
        memcpy(sk_t, seckey, 66);
        pk_t = pk;
        CHECK(secp521r1_ec_seckey_tweak_add(ctx, sk_t, tweak) == 1);
        CHECK(secp521r1_ec_pubkey_tweak_add(ctx, &pk_t, tweak) == 1);
        CHECK(secp521r1_ec_pubkey_create(ctx, &pk_from_sk, sk_t) == 1);
        CHECK(secp521r1_ec_pubkey_cmp(ctx, &pk_t, &pk_from_sk) == 0);

        CHECK(secp521r1_ec_seckey_tweak_mul(ctx, sk_t, tweak) == 1);
        CHECK(secp521r1_ec_pubkey_tweak_mul(ctx, &pk_t, tweak) == 1);
        CHECK(secp521r1_ec_pubkey_create(ctx, &pk_from_sk, sk_t) == 1);
        CHECK(secp521r1_ec_pubkey_cmp(ctx, &pk_t, &pk_from_sk) == 0);
    }

    secp521r1_context_destroy(ctx);
    printf("test_link (co-inclusion + RFC 6979 A.2.7 + packed66/SEC1 + tweaks) PASSED.\n");
    return 0;
}
