/***********************************************************************
 * Copyright (c) Pieter Wuille, Gregory Maxwell, Peter Dettman         *
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 ***********************************************************************/

#ifndef P521_ECMULT_COMPUTE_TABLE_H
#define P521_ECMULT_COMPUTE_TABLE_H

#include "group.h"

static void p521_ecmult_compute_table(p521_ge_storage *table, int window_g, const p521_gej *gen);
static void p521_ecmult_compute_two_tables(p521_ge_storage *table, p521_ge_storage *table_261, int window_g, const p521_ge *gen);

#endif /* P521_ECMULT_COMPUTE_TABLE_H */
