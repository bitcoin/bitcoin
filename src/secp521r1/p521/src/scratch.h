/***********************************************************************
 * Copyright (c) 2017 Andrew Poelstra                                  *
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 ***********************************************************************/

/* Load-bearing shared include guard: this header intentionally uses the same
 * SECP256K1_SCRATCH_H guard and field-identical struct layout as upstream
 * ../src/scratch.h so unmodified ../src/scratch_impl.h compiles directly
 * against secp521r1_scratch_space_struct via -I../src. Keep field order and
 * types strictly synchronized with ../src/scratch.h (enforced by UPSTREAM.md). */
#ifndef SECP256K1_SCRATCH_H
#define SECP256K1_SCRATCH_H

#include "../include/secp521r1.h"

struct secp521r1_scratch_space_struct {
    unsigned char magic[8];
    void *data;
    size_t alloc_size;
    size_t max_size;
};

typedef struct secp521r1_scratch_space_struct secp256k1_scratch;

static secp256k1_scratch* secp256k1_scratch_create(const secp256k1_callback* error_callback, size_t max_size);
static void secp256k1_scratch_destroy(const secp256k1_callback* error_callback, secp256k1_scratch* scratch);
static size_t secp256k1_scratch_checkpoint(const secp256k1_callback* error_callback, const secp256k1_scratch* scratch);
static void secp256k1_scratch_apply_checkpoint(const secp256k1_callback* error_callback, secp256k1_scratch* scratch, size_t checkpoint);
static size_t secp256k1_scratch_max_allocation(const secp256k1_callback* error_callback, const secp256k1_scratch* scratch, size_t n_objects);
static void *secp256k1_scratch_alloc(const secp256k1_callback* error_callback, secp256k1_scratch* scratch, size_t n);

#endif /* SECP256K1_SCRATCH_H */
