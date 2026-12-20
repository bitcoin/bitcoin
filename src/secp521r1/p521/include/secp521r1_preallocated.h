#ifndef SECP521R1_PREALLOCATED_H
#define SECP521R1_PREALLOCATED_H

#include "secp521r1.h"

#ifdef __cplusplus
extern "C" {
#endif

SECP521R1_API size_t secp521r1_context_preallocated_size(
    unsigned int flags
) SECP521R1_WARN_UNUSED_RESULT;

SECP521R1_API secp521r1_context *secp521r1_context_preallocated_create(
    void *prealloc,
    unsigned int flags
) SECP521R1_ARG_NONNULL(1) SECP521R1_WARN_UNUSED_RESULT;

SECP521R1_API size_t secp521r1_context_preallocated_clone_size(
    const secp521r1_context *ctx
) SECP521R1_ARG_NONNULL(1) SECP521R1_WARN_UNUSED_RESULT;

SECP521R1_API secp521r1_context *secp521r1_context_preallocated_clone(
    const secp521r1_context *ctx,
    void *prealloc
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_WARN_UNUSED_RESULT;

SECP521R1_API void secp521r1_context_preallocated_destroy(
    secp521r1_context *ctx
);

#ifdef __cplusplus
}
#endif

#endif /* SECP521R1_PREALLOCATED_H */
