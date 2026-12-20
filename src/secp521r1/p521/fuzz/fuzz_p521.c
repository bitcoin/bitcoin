/***********************************************************************
 * Copyright (c) 2026 libsecp521r1 contributors                        *
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 ***********************************************************************/

/* libFuzzer + standalone ASan/UBSan fuzzing harness for libsecp521r1.
 *
 * Exercises untrusted input decoders and algebraic invariants across:
 *   - packed66 (strict 6 zero bits + x=0 valid point), SEC1 67B/133B parse/serialize
 *   - Strict ASN.1 DER (including long-form 0x30 0x81 <L>) & compact ECDSA parse/verify
 *   - Recoverable ECDSA parse/recover/convert
 *   - Schnorr & Adaptor verify/preverify
 *   - HD xpriv/xpub parse/serialize
 *   - MuSig2 pubnonce/aggnonce/partial_sig parse & keyagg duplicate rejection
 *   - Silent Payments label parse & tampered prevouts_summary scan
 *   - ElligatorSquared decode -> on-curve & non-infinity invariant
 */

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "secp521r1.h"
#include "secp521r1_ecdh.h"
#include "secp521r1_recovery.h"
#include "secp521r1_extrakeys.h"
#include "secp521r1_hd.h"
#include "secp521r1_schnorrsig.h"
#include "secp521r1_musig.h"
#include "secp521r1_silentpayments.h"
#include "secp521r1_ellsq.h"

#define FUZZ_CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FUZZ INVARIANT FAILED at %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        abort(); \
    } \
} while (0)

static secp521r1_context *fuzz_ctx = NULL;

static void fuzz_noop_cb(const char *msg, void *data) {
    (void)msg; (void)data;
}

static void fuzz_init(void) {
    if (fuzz_ctx == NULL) {
        fuzz_ctx = secp521r1_context_create(SECP521R1_CONTEXT_NONE);
        FUZZ_CHECK(fuzz_ctx != NULL);
        secp521r1_context_set_illegal_callback(fuzz_ctx, fuzz_noop_cb, NULL);
    }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    uint8_t sel;
    const uint8_t *buf;
    size_t len;

    fuzz_init();
    if (size < 2) return 0;
    sel = data[0] & 7U;
    buf = data + 1;
    len = size - 1;

    switch (sel) {
        case 0: {
            /* Pubkey parse + canonical re-serialize round-trip across packed66/SEC1. */
            secp521r1_pubkey pk, pk2;
            if (secp521r1_ec_pubkey_parse(fuzz_ctx, &pk, buf, len)) {
                unsigned char ser66[66], ser67[67], ser133[133];
                size_t l66 = 66, l67 = 67, l133 = 133;
                FUZZ_CHECK(secp521r1_ec_pubkey_serialize(fuzz_ctx, ser66, &l66, &pk, SECP521R1_EC_PACKED) == 1 && l66 == 66);
                FUZZ_CHECK((ser66[0] & 0x7eU) == 0);
                FUZZ_CHECK(secp521r1_ec_pubkey_parse(fuzz_ctx, &pk2, ser66, 66) == 1);
                FUZZ_CHECK(secp521r1_ec_pubkey_cmp(fuzz_ctx, &pk, &pk2) == 0);
                FUZZ_CHECK(secp521r1_ec_pubkey_serialize(fuzz_ctx, ser67, &l67, &pk, SECP521R1_EC_COMPRESSED) == 1 && l67 == 67);
                FUZZ_CHECK(secp521r1_ec_pubkey_parse(fuzz_ctx, &pk2, ser67, 67) == 1);
                FUZZ_CHECK(secp521r1_ec_pubkey_cmp(fuzz_ctx, &pk, &pk2) == 0);
                FUZZ_CHECK(secp521r1_ec_pubkey_serialize(fuzz_ctx, ser133, &l133, &pk, SECP521R1_EC_UNCOMPRESSED) == 1 && l133 == 133);
                FUZZ_CHECK(secp521r1_ec_pubkey_parse(fuzz_ctx, &pk2, ser133, 133) == 1);
                FUZZ_CHECK(secp521r1_ec_pubkey_cmp(fuzz_ctx, &pk, &pk2) == 0);
                if (len == 66) {
                    /* Packed66 canonical uniqueness */
                    FUZZ_CHECK(memcmp(buf, ser66, 66) == 0);
                }
            }
            break;
        }
        case 1: {
            /* Strict ASN.1 DER ECDSA signature parse -> serialize canonical uniqueness,
             * plus direct ECDSA verify & ECDH on attacker-controlled inputs. */
            secp521r1_ecdsa_signature sig, sig2;
            if (secp521r1_ecdsa_signature_parse_der(fuzz_ctx, &sig, buf, len)) {
                unsigned char der[140], compact[132];
                size_t derlen = sizeof(der);
                FUZZ_CHECK(secp521r1_ecdsa_signature_serialize_der(fuzz_ctx, der, &derlen, &sig) == 1);
                FUZZ_CHECK(derlen == len && memcmp(der, buf, len) == 0);
                FUZZ_CHECK(secp521r1_ecdsa_signature_serialize_compact(fuzz_ctx, compact, &sig) == 1);
                FUZZ_CHECK(secp521r1_ecdsa_signature_parse_compact(fuzz_ctx, &sig2, compact) == 1);
                FUZZ_CHECK(memcmp(&sig, &sig2, sizeof(sig)) == 0);
            }
            if (len >= 66 + 132 + 64) {
                secp521r1_pubkey pk;
                secp521r1_ecdsa_signature csig;
                if (secp521r1_ec_pubkey_parse(fuzz_ctx, &pk, buf, 66)) {
                    unsigned char ecdh_out[64], sk[66];
                    memset(sk, 0, sizeof(sk));
                    sk[65] = 7;
                    FUZZ_CHECK(secp521r1_ecdh(fuzz_ctx, ecdh_out, &pk, sk, NULL, NULL) == 1);
                    if (secp521r1_ecdsa_signature_parse_compact(fuzz_ctx, &csig, buf + 66)) {
                        int vok = secp521r1_ecdsa_verify(fuzz_ctx, &csig, buf + 198, &pk);
                        FUZZ_CHECK(vok == 0 || vok == 1);
                    }
                }
            }
            break;
        }
        case 2: {
            /* Schnorr verify & Adaptor preverify on arbitrary bytes. */
            if (len >= 66 + 132) {
                secp521r1_pubkey pk;
                if (secp521r1_ec_pubkey_parse(fuzz_ctx, &pk, buf, 66)) {
                    int s_ok = secp521r1_schnorrsig_verify(fuzz_ctx, buf + 66, buf + 198, len - 198, &pk);
                    int a_ok = secp521r1_adaptor_preverify(fuzz_ctx, buf + 66, buf + 198, len - 198, &pk, &pk);
                    FUZZ_CHECK((s_ok == 0 || s_ok == 1) && (a_ok == 0 || a_ok == 1));
                }
            }
            break;
        }
        case 3: {
            /* Recovery parse & recover on arbitrary bytes. */
            if (len >= 132 + 64 + 1) {
                secp521r1_ecdsa_recoverable_signature rsig;
                secp521r1_pubkey pk;
                int recid = (int)(buf[0] & 3U);
                if (secp521r1_ecdsa_recoverable_signature_parse_compact(fuzz_ctx, &rsig, buf + 1, recid)) {
                    if (secp521r1_ecdsa_recover(fuzz_ctx, &pk, &rsig, buf + 133)) {
                        secp521r1_ecdsa_signature sig;
                        FUZZ_CHECK(secp521r1_ecdsa_recoverable_signature_convert(fuzz_ctx, &sig, &rsig) == 1);
                        /* Recovered signature may be high-s; after normalize it MUST verify! */
                        (void)secp521r1_ecdsa_signature_normalize(fuzz_ctx, &sig, &sig);
                        FUZZ_CHECK(secp521r1_ecdsa_verify(fuzz_ctx, &sig, buf + 133, &pk) == 1);
                    }
                }
            }
            break;
        }
        case 4: {
            /* HD extended key parse/serialize round-trip. */
            if (len >= 146) {
                secp521r1_hd_xpriv xp;
                secp521r1_hd_xpub xpub;
                unsigned char out[146];
                if (secp521r1_hd_xpriv_parse(fuzz_ctx, &xp, buf)) {
                    FUZZ_CHECK(secp521r1_hd_xpriv_serialize(fuzz_ctx, out, &xp) == 1);
                    FUZZ_CHECK(memcmp(out, buf, 146) == 0);
                }
                if (secp521r1_hd_xpub_parse(fuzz_ctx, &xpub, buf)) {
                    FUZZ_CHECK(secp521r1_hd_xpub_serialize(fuzz_ctx, out, &xpub) == 1);
                    FUZZ_CHECK(memcmp(out, buf, 146) == 0);
                }
            }
            break;
        }
        case 5: {
            /* MuSig2 pubnonce / aggnonce / partial_sig parse round-trip & keyagg duplicate check. */
            if (len >= 132) {
                secp521r1_musig_pubnonce pn;
                secp521r1_musig_aggnonce an;
                secp521r1_pubkey pk1, pk2, agg;
                secp521r1_musig_keyagg_cache cache;
                unsigned char out[132];
                if (secp521r1_musig_pubnonce_parse(fuzz_ctx, &pn, buf)) {
                    FUZZ_CHECK(secp521r1_musig_pubnonce_serialize(fuzz_ctx, out, &pn) == 1);
                    FUZZ_CHECK(memcmp(out, buf, 132) == 0);
                }
                if (secp521r1_musig_aggnonce_parse(fuzz_ctx, &an, buf)) {
                    FUZZ_CHECK(secp521r1_musig_aggnonce_serialize(fuzz_ctx, out, &an) == 1);
                    FUZZ_CHECK(memcmp(out, buf, 132) == 0);
                    /* Also exercise nonce_process with attacker-supplied aggnonce! */
                    {
                        secp521r1_pubkey gpk1, gpk2, gagg;
                        const secp521r1_pubkey *gpks[2];
                        secp521r1_musig_keyagg_cache gcache;
                        secp521r1_musig_session sess;
                        unsigned char sk1[66], sk2[66];
                        memset(sk1, 0, sizeof(sk1)); sk1[65] = 1;
                        memset(sk2, 0, sizeof(sk2)); sk2[65] = 2;
                        FUZZ_CHECK(secp521r1_ec_pubkey_create(fuzz_ctx, &gpk1, sk1) == 1);
                        FUZZ_CHECK(secp521r1_ec_pubkey_create(fuzz_ctx, &gpk2, sk2) == 1);
                        gpks[0] = &gpk1; gpks[1] = &gpk2;
                        FUZZ_CHECK(secp521r1_musig_pubkey_agg(fuzz_ctx, &gagg, &gcache, gpks, 2) == 1);
                        {
                            int pok = secp521r1_musig_nonce_process(fuzz_ctx, &sess, &an, buf + 132, len - 132, &gcache, NULL);
                            FUZZ_CHECK(pok == 0 || pok == 1);
                        }
                    }
                }
                if (secp521r1_ec_pubkey_parse(fuzz_ctx, &pk1, buf, 66) &&
                    secp521r1_ec_pubkey_parse(fuzz_ctx, &pk2, buf + 66, 66)) {
                    const secp521r1_pubkey *pks[2];
                    pks[0] = &pk1;
                    pks[1] = &pk2;
                    if (secp521r1_ec_pubkey_cmp(fuzz_ctx, &pk1, &pk2) == 0) {
                        /* Duplicate pubkeys MUST be rejected! */
                        FUZZ_CHECK(secp521r1_musig_pubkey_agg(fuzz_ctx, &agg, &cache, pks, 2) == 0);
                    } else {
                        int agg_ok = secp521r1_musig_pubkey_agg(fuzz_ctx, &agg, &cache, pks, 2);
                        (void)agg_ok;
                    }
                }
            }
            if (len >= 66) {
                secp521r1_musig_partial_sig ps;
                unsigned char out[66];
                if (secp521r1_musig_partial_sig_parse(fuzz_ctx, &ps, buf)) {
                    FUZZ_CHECK(secp521r1_musig_partial_sig_serialize(fuzz_ctx, out, &ps) == 1);
                    FUZZ_CHECK(memcmp(out, buf, 66) == 0);
                }
            }
            break;
        }
        case 6: {
            /* Silent Payments tampered prevouts_summary & label parse safety. */
            if (len >= 66) {
                secp521r1_silentpayments_label lbl;
                unsigned char out66[66];
                if (secp521r1_silentpayments_recipient_label_parse(fuzz_ctx, &lbl, buf)) {
                    FUZZ_CHECK(secp521r1_silentpayments_recipient_label_serialize(fuzz_ctx, out66, &lbl) == 1);
                    FUZZ_CHECK(memcmp(out66, buf, 66) == 0);
                }
            }
            if (len >= 203) {
                secp521r1_silentpayments_prevouts_summary ps;
                secp521r1_pubkey pk, tx_out;
                const secp521r1_pubkey *tx_outs[1];
                secp521r1_silentpayments_found_output fo;
                secp521r1_silentpayments_found_output *fos[1];
                unsigned char sk[66];
                uint32_t nf = 0;
                int ok;
                memset(sk, 0, 66); sk[65] = 1;
                FUZZ_CHECK(secp521r1_ec_pubkey_create(fuzz_ctx, &pk, sk) == 1);
                tx_out = pk;
                tx_outs[0] = &tx_out;
                fos[0] = &fo;
                memcpy(ps.data, buf, 203);
                ok = secp521r1_silentpayments_recipient_scan_outputs(fuzz_ctx, fos, &nf, tx_outs, 1, sk, &ps, &pk, NULL, NULL);
                FUZZ_CHECK(nf <= 1);
                (void)ok;
            }
            break;
        }
        default: {
            /* ElligatorSquared decode MUST ALWAYS yield a valid serializable non-infinity point,
             * and ellsq_encode must round-trip back to the identical public key! */
            if (len >= 132) {
                secp521r1_pubkey pk, pk2;
                unsigned char ser66[66], reenc[132], rnd32[32];
                size_t l66 = 66;
                FUZZ_CHECK(secp521r1_ellsq_decode(fuzz_ctx, &pk, buf) == 1);
                FUZZ_CHECK(secp521r1_ec_pubkey_serialize(fuzz_ctx, ser66, &l66, &pk, SECP521R1_EC_PACKED) == 1 && l66 == 66);
                FUZZ_CHECK((ser66[0] & 0x7eU) == 0);
                if (len >= 164) {
                    memcpy(rnd32, buf + 132, 32);
                } else {
                    memcpy(rnd32, buf, 32);
                }
                FUZZ_CHECK(secp521r1_ellsq_encode(fuzz_ctx, reenc, &pk, rnd32) == 1);
                FUZZ_CHECK(secp521r1_ellsq_decode(fuzz_ctx, &pk2, reenc) == 1);
                FUZZ_CHECK(secp521r1_ec_pubkey_cmp(fuzz_ctx, &pk, &pk2) == 0);
            }
            break;
        }
    }
    return 0;
}

#if defined(FUZZ_STANDALONE)
/* Standalone deterministic runner (used when libFuzzer is not linked). */
int main(void) {
    uint8_t buf[256];
    uint64_t s = 0x9e3779b97f4a7c15ULL;
    int iter, i;

    for (iter = 0; iter < 4000; iter++) {
        size_t n;
        s ^= s >> 12; s ^= s << 25; s ^= s >> 27;
        n = 2 + (size_t)((s * 2685821657736338717ULL) % (sizeof(buf) - 2));
        for (i = 0; i < (int)n; i++) {
            s ^= s >> 12; s ^= s << 25; s ^= s >> 27;
            buf[i] = (uint8_t)((s * 2685821657736338717ULL) >> 56);
        }
        buf[0] = (uint8_t)(iter & 7);
        /* Exercise edge bytes (0x00, 0x80, 0x30 0x81, etc.) regularly */
        if ((iter & 31) == 0) {
            memset(buf + 1, 0, n - 1);
        } else if ((iter & 31) == 1 && n >= 3) {
            buf[1] = 0x30; buf[2] = 0x81;
        }
        LLVMFuzzerTestOneInput(buf, n);
    }
    if (fuzz_ctx != NULL) {
        secp521r1_context_destroy(fuzz_ctx);
        fuzz_ctx = NULL;
    }
    printf("fuzz_p521 standalone (4000 inputs across all 8 harnesses) PASSED.\n");
    return 0;
}
#endif
