/***********************************************************************
 * Copyright (c) Pieter Wuille, Gregory Maxwell, Peter Dettman         *
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 ***********************************************************************/

#ifndef P521_ECMULT_GEN_COMPUTE_TABLE_H
#define P521_ECMULT_GEN_COMPUTE_TABLE_H

#include "group.h"

static void p521_ecmult_gen_compute_table(p521_ge_storage *table, const p521_ge *gen, int blocks, int teeth, int spacing);

#endif /* P521_ECMULT_GEN_COMPUTE_TABLE_H */
