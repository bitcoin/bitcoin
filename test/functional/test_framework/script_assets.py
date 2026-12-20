#!/usr/bin/env python3
# Copyright (c) 2026 The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Dump script spends as script_assets_test entries.

Functional tests that spend P2TR and P2MR outputs in blocks can record each
input they try, with the flags in force and the expected script error, so
that another implementation can check the same spends without a node. See
src/test/pq_script_assets_tests.cpp, which reads src/test/data/pq_script_assets.json.
"""

from collections import OrderedDict
import json

# Consensus flags of a block where every deployment of this branch is active.
FLAGS_ALL = "P2SH,DERSIG,CHECKLOCKTIMEVERIFY,CHECKSEQUENCEVERIFY,WITNESS,NULLDUMMY,TAPROOT,P2MR,CHECKSHRINCS,P521"


def flags_without(*names):
    return ",".join(f for f in FLAGS_ALL.split(",") if f not in names)


class AssetDump:
    """Appends entries to a JSON array file, one per spend."""

    def __init__(self, path):
        self.path = path
        self.entries = []

    def add(self, tx, prevouts, index, flags, comment, error, requires):
        """tx: the spending transaction, with the witness of input index set. Only that input's
        scriptSig and witness are recorded: tx is serialized without witnesses, so any other input
        has none, and a consumer checks input index alone, as pq_script_assets_tests does.
        error None: the spend is valid; else the expected ScriptErrorString.
        requires: the flags of the deployments whose rules the spend exercises, so that an
        implementation of some of them can check the entries that use only those."""
        wit = tx.wit.vtxinwit[index].scriptWitness.stack
        spend = OrderedDict([("scriptSig", tx.vin[index].scriptSig.hex()), ("witness", [x.hex() for x in wit])])
        entry = OrderedDict([
            ("tx", tx.serialize_without_witness().hex()),
            ("prevouts", [p.serialize().hex() for p in prevouts]),
            ("index", index),
            ("flags", flags),
            ("comment", comment),
            ("requires", sorted(requires)),
        ])
        if error is None:
            entry["success"] = spend
        else:
            entry["failure"] = spend
            entry["error"] = error
        self.entries.append(entry)

    def write(self):
        if self.path is None:
            return
        existing = []
        try:
            with open(self.path, encoding="utf8") as f:
                existing = json.load(f)
        except FileNotFoundError:
            pass
        with open(self.path, "w", encoding="utf8") as f:
            json.dump(existing + self.entries, f, indent=1)
            f.write("\n")
