/***********************************************************************
 * Copyright (c) Pieter Wuille, Gregory Maxwell, Peter Dettman         *
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 ***********************************************************************/

#ifndef P521_ECMULT_COMPUTE_TABLE_IMPL_H
#define P521_ECMULT_COMPUTE_TABLE_IMPL_H

#include "ecmult_compute_table.h"
#include "group_impl.h"
#include "field_impl.h"
#include "util.h"

/* Compute odd multiples table [1*gen, 3*gen, ..., (2*n - 1)*gen] in affine storage. */
static void p521_ecmult_compute_table(p521_ge_storage *table, int window_g, const p521_gej *gen) {
    p521_gej gj;
    p521_ge ge, dgen;
    p521_gej dgenj;
    int j;
    int table_size = 1 << (window_g - 2);

    gj = *gen;
    p521_ge_set_gej_var(&ge, &gj);
    p521_ge_to_storage(&table[0], &ge);

    p521_gej_double_var(&dgenj, gen, NULL);
    p521_ge_set_gej_var(&dgen, &dgenj);

    for (j = 1; j < table_size; j++) {
        p521_gej_add_ge_var(&gj, &gj, &dgen, NULL);
        p521_ge_set_gej_var(&ge, &gj);
        p521_ge_to_storage(&table[j], &ge);
    }
}

static void p521_ecmult_compute_two_tables(p521_ge_storage *table, p521_ge_storage *table_261, int window_g, const p521_ge *gen) {
    p521_gej gj, g261;
    int i;

    p521_gej_set_ge(&gj, gen);
    p521_ecmult_compute_table(table, window_g, &gj);

    g261 = gj;
    for (i = 0; i < P521_SC_SPLIT_G; i++) {
        p521_gej_double_var(&g261, &g261, NULL);
    }
    p521_ecmult_compute_table(table_261, window_g, &g261);
}

#endif /* P521_ECMULT_COMPUTE_TABLE_IMPL_H */
