#ifndef SHRINCS_VERIFY_H
#define SHRINCS_VERIFY_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* SHRINCS BIP specification constants */
#define SHRINCS_PUBKEY_SIZE           48u
#define SHRINCS_SL_SIGNATURE_SIZE     5777u
#define SHRINCS_SF_SIGNATURE_SIZE_MIN 548u
#define SHRINCS_SF_SIGNATURE_SIZE_MAX 4619u
#define SHRINCS_MAX_CTX_SIZE          255u

/* Verification backends. Existing numeric values are stable. */
typedef enum {
    SHRINCS_BACKEND_AUTO = 0,
    SHRINCS_BACKEND_SCALAR = 1,
    SHRINCS_BACKEND_AVX2 = 2,
    SHRINCS_BACKEND_SHANI = 3,
    SHRINCS_BACKEND_AVX512_SHANI = 4,
    SHRINCS_BACKEND_ARM_SHA256 = 5,
    SHRINCS_BACKEND_COUNT
} shrincs_backend_t;

/*
 * Verify a SHRINCS signature (stateful FXMSS or stateless SLH-DSA fallback)
 * using the preferred backend supported by this CPU.
 *
 * Returns 1 if valid, 0 if invalid.
 */
int shrincs_verify(
    const uint8_t *message, size_t message_len,
    const uint8_t *signature, size_t signature_len,
    const uint8_t *ctx, size_t ctx_len,
    const uint8_t *pubkey, size_t pubkey_len
);

/*
 * Verify using a specific backend (for testing/benchmarking).
 * Returns 1 if valid, 0 if invalid, -1 if backend is unsupported on this CPU.
 */
int shrincs_verify_with_backend(
    shrincs_backend_t backend,
    const uint8_t *message, size_t message_len,
    const uint8_t *signature, size_t signature_len,
    const uint8_t *ctx, size_t ctx_len,
    const uint8_t *pubkey, size_t pubkey_len
);

/* Query CPU support and active backend */
int shrincs_backend_supported(shrincs_backend_t backend);
shrincs_backend_t shrincs_active_backend(void);
const char *shrincs_backend_name(shrincs_backend_t backend);

#ifdef __cplusplus
}
#endif

#endif /* SHRINCS_VERIFY_H */
