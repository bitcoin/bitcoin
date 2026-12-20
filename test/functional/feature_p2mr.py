#!/usr/bin/env python3
# Copyright (c) 2026 The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Test Pay-to-Merkle-Root outputs (BIP 360, version 0.13.0).

A P2MR output is a witness v2 program of 32 bytes, the root of a script tree.
It is spent like a Taproot script path whose control block has no internal
key. Leaves of version 0xc0 run as BIP 342 tapscript, at every depth of the
tree, including a tree of a single leaf; other leaf versions succeed.
OP_CHECKSHRINCS (bip-checkshrincs) and the tapscript keys of bip-p521-tapscript
work in P2MR as they do in Taproot.

Spends go in blocks: relay policy does not concern this test.
"""

import hashlib

from test_framework import p521
from test_framework.blocktools import (
    add_witness_commitment,
    create_block,
    create_coinbase,
)
from test_framework.crypto import shrincs
from test_framework.key import (
    TaggedHash,
    compute_xonly_pubkey,
    generate_privkey,
    sign_schnorr,
)
from test_framework.messages import (
    COutPoint,
    CTransaction,
    CTxIn,
    CTxInWitness,
    CTxOut,
    ser_string,
)
from test_framework.script import (
    ANNEX_TAG,
    CScript,
    LEAF_VERSION_TAPSCRIPT,
    OP_2,
    OP_2DUP,
    OP_CHECKSIG,
    OP_CHECKSIGADD,
    OP_CHECKSHRINCS,
    OP_CHECKSIGVERIFY,
    OP_DROP,
    OP_FALSE,
    OP_NUMEQUAL,
    TaprootSignatureHash,
    taproot_tree_helper,
)
from test_framework.script_assets import AssetDump, FLAGS_ALL, flags_without
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import assert_equal
from test_framework.wallet import MiniWallet

AMOUNT = 100_000
FEE = 10_000

ERR_SIG = "Invalid Schnorr signature"
ERR_CHECKSIGVERIFY = "Script failed an OP_CHECKSIGVERIFY operation"
ERR_P521_SIG = "Invalid P-521 signature"
ERR_MISMATCH = "Witness program hash mismatch"
ERR_CONTROL_SIZE = "Invalid Taproot control block size"
ERR_CONTROL_BIT = "The lowest bit of the first byte of a P2MR control block must be set"
ERR_WEIGHT = "Too much signature validation relative to witness weight"
ERR_SHRINCS_SIG = "Invalid SHRINCS signature"
ERR_EVAL_FALSE = "Script evaluated without error but finished with a false/empty top stack element"
ERR_PUSH_SIZE = "Push value size limit exceeded"
ERR_STACK_SIZE = "Stack size limit exceeded"
ERR_CLEANSTACK = "Stack size must be exactly one after execution"
ERR_WITNESS_EMPTY = "Witness program was passed an empty witness"

# The deployments, besides P2MR, whose rules a leaf's spends use.
REQUIRES = {
    "shrincs": {"CHECKSHRINCS"}, "shrincs2": {"CHECKSHRINCS"},
    "p521": {"P521"}, "reuse": {"P521"}, "p521leaf": {"P521"}, "p521nofn": {"P521"},
    "c_p521": {"P521"}, "c_shrincs": {"CHECKSHRINCS"}, "c_k1_shrincs": {"CHECKSHRINCS"},
    "c_p521_shrincs": {"P521", "CHECKSHRINCS"}, "c_all": {"P521", "CHECKSHRINCS"},
}


class Tree:
    """A P2MR output of the given (name, script[, leaf version]) leaves."""

    def __init__(self, scripts):
        leaves, root = taproot_tree_helper(scripts)
        self.leaves = {name: (version, script, branch) for name, version, script, branch, _ in leaves}
        self.spk = CScript([OP_2, root])

    def control(self, name):
        version, _, branch = self.leaves[name]
        return bytes([version | 1]) + branch


class PathTree:
    """A P2MR output of one leaf under a Merkle path of the given sibling hashes."""

    def __init__(self, name, script, path):
        k = TaggedHash("TapLeaf", bytes([LEAF_VERSION_TAPSCRIPT]) + ser_string(script))
        for e in path:
            k = TaggedHash("TapBranch", min(k, e) + max(k, e))
        self.leaves = {name: (LEAF_VERSION_TAPSCRIPT, script, b"".join(path))}
        self.spk = CScript([OP_2, k])

    def control(self, name):
        version, _, branch = self.leaves[name]
        return bytes([version | 1]) + branch


class P2MRTest(BitcoinTestFramework):
    def add_options(self, parser):
        parser.add_argument("--dumpassets", dest="dump_assets", default=None,
                            help="append every spend, as script_assets_test entries, to this JSON file")

    def set_test_params(self):
        self.num_nodes = 1
        self.setup_clean_chain = True

    def block_submit(self, txs, err, msg):
        """err None: the block must be accepted; else rejected with exactly the script error err."""
        node = self.nodes[0]
        tip = node.getbestblockhash()
        height = node.getblockcount() + 1
        block = create_block(int(tip, 16), create_coinbase(height), ntime=node.getblock(tip)["time"] + 1, txlist=txs)
        add_witness_commitment(block)
        block.solve()
        res = node.submitblock(block.serialize().hex())
        if err is None:
            assert_equal(res, None)
            assert_equal(node.getbestblockhash(), block.hash_hex)
        else:
            assert res is not None and f"({err})" in res, f"{msg}: expected '({err})', got {res}"
            assert_equal(node.getbestblockhash(), tip)
        self.log.info(f"  {'accepted' if err is None else 'rejected'}: {msg}")

    def fund(self, tree, count):
        """count confirmed outputs to tree's scriptPubKey."""
        node = self.nodes[0]
        utxos = []
        for _ in range(count):
            res = self.wallet.send_to(from_node=node, scriptPubKey=tree.spk, amount=AMOUNT)
            utxos.append((COutPoint(int(res["txid"], 16), res["sent_vout"]), CTxOut(AMOUNT, tree.spk)))
        self.generate(node, 1)
        return iter(utxos)

    def spend(self, utxo):
        tx = CTransaction()
        tx.vin = [CTxIn(utxo[0])]
        tx.vout = [CTxOut(utxo[1].nValue - FEE, self.wallet.get_output_script())]
        return tx, [utxo[1]]

    @staticmethod
    def sighash(tx, spent, tree, name, key_version=0, annex=None):
        version, script, _ = tree.leaves[name]
        return TaprootSignatureHash(tx, spent, 0, 0, scriptpath=True, leaf_script=script, leaf_ver=version,
                                    codeseparator_pos=0xffffffff, annex=annex, key_version=key_version)

    def attempt(self, utxos, tree, name, make_stack, err, msg, *, control=None, annex=None, relay=None):
        tx, spent = self.spend(next(utxos))
        _, script, _ = tree.leaves[name]
        stack = make_stack(tx, spent) + [bytes(script), tree.control(name) if control is None else control]
        if annex is not None:
            stack.append(annex)
        tx.wit.vtxinwit = [CTxInWitness()]
        tx.wit.vtxinwit[0].scriptWitness.stack = stack
        requires = {"P2MR"} | REQUIRES.get(name, set())
        self.dump.add(tx, spent, 0, FLAGS_ALL, f"p2mr/{name}: {msg}", err, requires)
        if relay is not None:
            assert_equal(self.nodes[0].testmempoolaccept([tx.serialize().hex()])[0]["allowed"], relay)
        self.block_submit([tx], err, msg)

    def run_test(self):
        self.dump = AssetDump(self.options.dump_assets)
        self.wallet = MiniWallet(self.nodes[0])
        self.generate(self.wallet, 101)

        sk = generate_privkey()
        pk = compute_xonly_pubkey(sk)[0]
        sk2 = generate_privkey()
        pk2 = compute_xonly_pubkey(sk2)[0]

        def schnorr(tree, name, annex=None):
            return lambda tx, sp: [sign_schnorr(sk, self.sighash(tx, sp, tree, name, annex=annex), bytes(32))]

        self.log.info("Script tree of depth 2: tapscript leaves run, other leaf versions succeed")
        tree = Tree([("secp", CScript([pk, OP_CHECKSIG])),
                     [("drop", CScript([OP_DROP, pk, OP_CHECKSIG])),
                      ("future", CScript([OP_FALSE]), 0xc2)]])
        utxos = self.fund(tree, 11)
        self.attempt(utxos, tree, "secp", schnorr(tree, "secp"), None, "secp256k1 key, valid signature")
        self.attempt(utxos, tree, "secp", lambda tx, sp: [b"\x01" * 64], ERR_SIG, "secp256k1 key, invalid signature")
        self.attempt(utxos, tree, "secp", lambda tx, sp: [b""], ERR_EVAL_FALSE, "secp256k1 key, empty signature leaves false")
        self.attempt(utxos, tree, "future", lambda tx, sp: [], None, "leaf version 0xc2 succeeds unexecuted")
        bad_bit = bytes([tree.control("secp")[0] & 0xfe]) + tree.control("secp")[1:]
        self.attempt(utxos, tree, "secp", schnorr(tree, "secp"), ERR_CONTROL_BIT, "lowest bit of the control byte unset",
                     control=bad_bit)
        self.attempt(utxos, tree, "secp", schnorr(tree, "secp"), ERR_CONTROL_SIZE, "control block of 1 + 32m + 1 bytes",
                     control=tree.control("secp") + b"\x00")
        self.attempt(utxos, tree, "secp", schnorr(tree, "secp"), ERR_MISMATCH, "control block with a Taproot internal key",
                     control=tree.control("secp")[:1] + pk + tree.control("secp")[1:])
        self.attempt(utxos, tree, "secp", schnorr(tree, "secp"), ERR_MISMATCH, "Merkle path of another leaf",
                     control=tree.control("future"))
        annex = bytes([ANNEX_TAG])
        self.attempt(utxos, tree, "secp", schnorr(tree, "secp"), ERR_SIG, "with an annex the signature does not cover",
                     annex=annex)
        self.attempt(utxos, tree, "secp", schnorr(tree, "secp", annex), None, "with an annex the signature covers",
                     annex=annex)
        self.attempt(utxos, tree, "future", lambda tx, sp: [], None, "leaf version 0xc2 with an annex",
                     annex=bytes([ANNEX_TAG, 1]))

        self.log.info("Script tree of depth 0: its one leaf runs too (BIP 360 0.13.0)")
        nofn = [pk2, OP_CHECKSIG, pk, OP_CHECKSIGADD, OP_2, OP_NUMEQUAL]
        single = Tree([("leaf", CScript(nofn))])
        assert_equal(single.control("leaf"), bytes([LEAF_VERSION_TAPSCRIPT | 1]))
        utxos = self.fund(single, 3)

        def both(tx, sp):
            msg = self.sighash(tx, sp, single, "leaf")
            return [sign_schnorr(sk, msg, bytes(32)), sign_schnorr(sk2, msg, bytes(32))]
        self.attempt(utxos, single, "leaf", both, None, "2-of-2 of secp256k1 keys")
        self.attempt(utxos, single, "leaf", lambda tx, sp: [b"", b""], ERR_EVAL_FALSE, "empty signatures leave 0")
        self.attempt(utxos, single, "leaf", lambda tx, sp: [b"\x01" * 64, b""], ERR_SIG, "invalid signature")

        self.shrincs_keys()
        self.p521_keys(sk, pk)
        self.leaf_combinations()

        self.log.info("Tapscript's consensus limits apply unchanged, as in a Taproot script path")
        utxos = self.fund(tree, 4)
        self.attempt(utxos, tree, "secp", lambda tx, sp: [b"\x01" * 521] + schnorr(tree, "secp")(tx, sp), ERR_PUSH_SIZE,
                     "an initial stack element of 521 bytes")
        self.attempt(utxos, tree, "secp", lambda tx, sp: [b""] * 1000 + schnorr(tree, "secp")(tx, sp), ERR_STACK_SIZE,
                     "1001 initial stack elements")
        self.attempt(utxos, tree, "future", lambda tx, sp: [b"\x01" * 521] * 1001, None,
                     "leaf version 0xc2 is not tapscript, so no limit applies")
        self.attempt(utxos, tree, "secp", lambda tx, sp: [b"\x01" * 520] * 998 + schnorr(tree, "secp")(tx, sp), ERR_CLEANSTACK,
                     "999 initial stack elements of 520 bytes run (the key push makes 1000)")
        deep_path = [bytes([i]) * 32 for i in range(128)]
        deep = PathTree("deep", CScript([pk, OP_CHECKSIG]), deep_path)
        utxos = self.fund(deep, 2)
        self.attempt(utxos, deep, "deep", schnorr(deep, "deep"), None, "a Merkle path of 128 nodes")
        self.attempt(utxos, deep, "deep", schnorr(deep, "deep"), ERR_CONTROL_SIZE, "a Merkle path of 129 nodes",
                     control=deep.control("deep") + bytes(32))

        self.log.info("Witness stacks too small for a script path, and an empty control block")
        utxos = self.fund(tree, 4)
        for stack, err, msg in (([], ERR_WITNESS_EMPTY, "no elements"),
                                ([tree.control("future")], ERR_MISMATCH, "one element"),
                                ([tree.control("future"), bytes([ANNEX_TAG])], ERR_MISMATCH, "two elements, the last an annex"),
                                ([bytes(tree.leaves["future"][1]), b""], ERR_CONTROL_SIZE, "an empty control block")):
            tx, spent = self.spend(next(utxos))
            tx.wit.vtxinwit = [CTxInWitness()]
            tx.wit.vtxinwit[0].scriptWitness.stack = stack
            self.dump.add(tx, spent, 0, FLAGS_ALL, f"p2mr/short: {msg}", err, ["P2MR"])
            self.block_submit([tx], err, msg)

        self.log.info("Relay: P2MR spends are standard only where P2MR is active")
        decoded = self.nodes[0].decodescript(tree.spk.hex())
        assert_equal(decoded["type"], "witness_v2_p2mr")
        assert "p2sh" not in decoded and "segwit" not in decoded, decoded
        utxos = self.fund(tree, 6)

        def leaf_spend(name, make_stack, annex=None):
            tx, spent = self.spend(next(utxos))
            tx.wit.vtxinwit = [CTxInWitness()]
            tx.wit.vtxinwit[0].scriptWitness.stack = (make_stack(tx, spent) + [bytes(tree.leaves[name][1]), tree.control(name)] +
                                                      ([annex] if annex is not None else []))
            return tx.serialize().hex()

        def secp_spend():
            return leaf_spend("secp", schnorr(tree, "secp"))
        res = self.nodes[0].testmempoolaccept([secp_spend()])[0]
        assert res["allowed"], res
        self.log.info("Relay: P2MR has Taproot's tapscript stack item limit of 80 bytes")
        res = self.nodes[0].testmempoolaccept([leaf_spend("drop", lambda tx, sp: schnorr(tree, "drop")(tx, sp) + [b"\x01" * 81])])[0]
        assert_equal(res["reject-reason"], "bad-witness-nonstandard")
        self.log.info("Relay: an annex, and a leaf version other than 0xc0, are non-standard")
        annex = bytes([ANNEX_TAG])
        res = self.nodes[0].testmempoolaccept([leaf_spend("secp", schnorr(tree, "secp", annex), annex=annex)])[0]
        assert_equal(res["reject-reason"], "bad-witness-nonstandard")
        res = self.nodes[0].testmempoolaccept([leaf_spend("future", lambda tx, sp: [])])[0]
        assert not res["allowed"] and "Taproot version reserved for soft-fork upgrades" in res["reject-reason"], res
        self.restart_node(0, extra_args=["-testactivationheight=p2mr@100000"])
        assert_equal(self.nodes[0].getdeploymentinfo()["deployments"]["p2mr"], {"type": "buried", "active": False, "height": 100000})
        res = self.nodes[0].testmempoolaccept([secp_spend()])[0]
        assert not res["allowed"] and "Witness version reserved for soft-fork upgrades" in res["reject-reason"], res
        self.log.info("Before activation a P2MR spend is not checked: a block takes an invalid signature")
        tx, spent = self.spend(next(utxos))
        tx.wit.vtxinwit = [CTxInWitness()]
        tx.wit.vtxinwit[0].scriptWitness.stack = [b"\x01" * 64, bytes(tree.leaves["secp"][1]), tree.control("secp")]
        self.dump.add(tx, spent, 0, flags_without("P2MR", "CHECKSHRINCS"), "p2mr/inactive: invalid signature", None, ["P2MR"])
        self.block_submit([tx], None, "invalid signature before activation")
        self.dump.write()

    def shrincs_keys(self):
        """SHRINCS keys and OP_CHECKSHRINCS (bip-checkshrincs) in P2MR leaves, as in Taproot script paths."""
        sk = generate_privkey()
        pk = compute_xonly_pubkey(sk)[0]
        sh_sk, sh_pk = shrincs.shrincs_keygen(hashlib.sha384(b"p2mr").digest(), bytes([0, 4]))

        def shrincs_sig(tree, name, counter):
            return lambda tx, sp: [shrincs.shrincs_sign(self.sighash(tx, sp, tree, name, key_version=0x03), b"bitcoin/tapscript",
                                                        sh_sk, counter, None)]

        self.log.info("SHRINCS keys run in P2MR leaves")
        tree = Tree([("shrincs", CScript([sh_pk, OP_CHECKSHRINCS])),
                     ("shrincs2", CScript([sh_pk, OP_CHECKSHRINCS, pk, OP_CHECKSIGADD, OP_2, OP_NUMEQUAL]))])
        utxos = self.fund(tree, 5)
        self.attempt(utxos, tree, "shrincs", shrincs_sig(tree, "shrincs", 0), None, "SHRINCS key, stateful signature")
        self.attempt(utxos, tree, "shrincs", shrincs_sig(tree, "shrincs", None), None, "SHRINCS key, stateless signature (5777 bytes)")
        self.attempt(utxos, tree, "shrincs", lambda tx, sp: [bytes([254]) + b"\x01" * 547], ERR_SHRINCS_SIG, "SHRINCS key, invalid signature")

        def both(tx, sp):
            return [sign_schnorr(sk, self.sighash(tx, sp, tree, "shrincs2"), bytes(32))] + shrincs_sig(tree, "shrincs2", 1)(tx, sp)
        self.attempt(utxos, tree, "shrincs2", both, None, "2-of-2 of SHRINCS and secp256k1 keys")

        self.log.info("Relay: a stateless SHRINCS signature (5777 bytes) in a P2MR leaf")
        tx, spent = self.spend(next(utxos))
        tx.wit.vtxinwit = [CTxInWitness()]
        tx.wit.vtxinwit[0].scriptWitness.stack = (shrincs_sig(tree, "shrincs", None)(tx, spent) +
                                                  [bytes(tree.leaves["shrincs"][1]), tree.control("shrincs")])
        res = self.nodes[0].testmempoolaccept([tx.serialize().hex()])[0]
        assert res["allowed"], res

    def p521_keys(self, sk, pk):
        """P-521 keys (bip-p521-tapscript) in P2MR leaves, as in Taproot script paths."""
        p521_sk = (7).to_bytes(p521.SIZE, "big")
        p521_pk = p521.pubkey_gen(p521_sk)

        def p521_sig(tree, name):
            return lambda tx, sp: [p521.sign(self.sighash(tx, sp, tree, name, key_version=0x04), p521_sk, bytes(32))]

        self.log.info("P-521 keys run in P2MR leaves")
        tree = Tree([("p521", CScript([p521_pk, OP_CHECKSIG])),
                     ("reuse", CScript([p521_pk] + [OP_2DUP, OP_CHECKSIGVERIFY] * 3 + [OP_CHECKSIG]))])
        utxos = self.fund(tree, 4)
        self.attempt(utxos, tree, "p521", p521_sig(tree, "p521"), None, "P-521 key, valid signature")
        self.attempt(utxos, tree, "p521", lambda tx, sp: [b"\x01" * 132], ERR_P521_SIG, "P-521 key, invalid signature")
        self.attempt(utxos, tree, "reuse", p521_sig(tree, "reuse"), ERR_WEIGHT, "four P-521 checks exhaust the budget")
        self.log.info("Relay: as in Taproot, a leaf with a P-521 key takes stack items of up to 133 bytes, so a P-521 signature is standard")
        tx, spent = self.spend(next(utxos))
        tx.wit.vtxinwit = [CTxInWitness()]
        tx.wit.vtxinwit[0].scriptWitness.stack = p521_sig(tree, "p521")(tx, spent) + [bytes(tree.leaves["p521"][1]), tree.control("p521")]
        res = self.nodes[0].testmempoolaccept([tx.serialize().hex()])[0]
        assert res["allowed"], res

        nofn = [p521_pk, OP_CHECKSIG, pk, OP_CHECKSIGADD, OP_2, OP_NUMEQUAL]
        single = Tree([("p521leaf", CScript(nofn))])
        utxos = self.fund(single, 1)

        def both(tx, sp):
            msg_secp = self.sighash(tx, sp, single, "p521leaf")
            msg_p521 = self.sighash(tx, sp, single, "p521leaf", key_version=0x04)
            return [sign_schnorr(sk, msg_secp, bytes(32)), p521.sign(msg_p521, p521_sk, bytes(32))]
        self.attempt(utxos, single, "p521leaf", both, None, "2-of-2 of P-521 and secp256k1 keys in a single leaf")

        # P2MR has the smallest control block, so the least budget: an n-of-n of
        # P-521 keys still fits at weight 201.
        p521_sk2 = (8).to_bytes(p521.SIZE, "big")
        p521_pk2 = p521.pubkey_gen(p521_sk2)
        twokeys = Tree([("p521nofn", CScript([p521_pk, OP_CHECKSIG, p521_pk2, OP_CHECKSIGADD, OP_2, OP_NUMEQUAL]))])
        utxos = self.fund(twokeys, 1)

        def two(tx, sp):
            msg = self.sighash(tx, sp, twokeys, "p521nofn", key_version=0x04)
            return [p521.sign(msg, p521_sk2, bytes(32)), p521.sign(msg, p521_sk, bytes(32))]
        self.attempt(utxos, twokeys, "p521nofn", two, None, "2-of-2 of P-521 keys in a single leaf fits the budget")

    def leaf_combinations(self):
        """Every leaf the Hashstone picker offers: secp256k1, secp521r1 or
        SHRINCS alone, or a hybrid of them; for a hybrid, every signature
        must verify."""
        sk = generate_privkey()
        pk = compute_xonly_pubkey(sk)[0]
        p521_sk = (9).to_bytes(p521.SIZE, "big")
        p521_pk = p521.pubkey_gen(p521_sk)
        sh_sk, sh_pk = shrincs.shrincs_keygen(hashlib.sha384(b"combinations").digest(), bytes([0, 4]))
        counter = [0]

        keys = {"k1": pk, "p521": p521_pk, "shrincs": sh_pk}
        bad = {"k1": b"\x01" * 64, "p521": b"\x01" * 132, "shrincs": bytes([254]) + b"\x01" * 547}
        err = {"k1": ERR_SIG, "p521": ERR_P521_SIG, "shrincs": ERR_SHRINCS_SIG}

        def signature(component, tx, spent, tree, name):
            if component == "k1":
                return sign_schnorr(sk, self.sighash(tx, spent, tree, name), bytes(32))
            if component == "p521":
                return p521.sign(self.sighash(tx, spent, tree, name, key_version=0x04), p521_sk, bytes(32))
            # Each stateful SHRINCS signature uses a fresh leaf of the key.
            sig = shrincs.shrincs_sign(self.sighash(tx, spent, tree, name, key_version=0x03), b"bitcoin/tapscript",
                                       sh_sk, counter[0], None)
            counter[0] += 1
            return sig

        self.log.info("A leaf picks any of secp256k1, secp521r1 and SHRINCS; a hybrid requires every signature")
        for name, components in (("c_k1", ["k1"]),
                                 ("c_p521", ["p521"]),
                                 ("c_shrincs", ["shrincs"]),
                                 ("c_k1_shrincs", ["k1", "shrincs"]),
                                 ("c_p521_shrincs", ["p521", "shrincs"]),
                                 ("c_all", ["k1", "p521", "shrincs"])):
            script = []
            for i, component in enumerate(components):
                last = i + 1 == len(components)
                op = OP_CHECKSHRINCS if component == "shrincs" else (OP_CHECKSIG if last else OP_CHECKSIGVERIFY)
                script += [keys[component], op]
            tree = Tree([(name, CScript(script))])
            utxos = self.fund(tree, 1 + 2 * len(components))

            def make_stack(spec):
                def stack(tx, spent):
                    return [bad[c] if spec == (c, "invalid") else b"" if spec == (c, "empty")
                            else signature(c, tx, spent, tree, name) for c in reversed(components)]
                return stack

            self.attempt(utxos, tree, name, make_stack(None), None, f"{name}: every signature verifies", relay=True)
            for c in components:
                self.attempt(utxos, tree, name, make_stack((c, "invalid")), err[c], f"{name}: invalid {c} signature")
            for c in components:
                # A missing signature fails its check: a verify op aborts, the final op leaves false.
                failure = ERR_EVAL_FALSE if c == components[-1] else ERR_CHECKSIGVERIFY
                self.attempt(utxos, tree, name, make_stack((c, "empty")), failure, f"{name}: missing {c} signature")


if __name__ == '__main__':
    P2MRTest(__file__).main()
