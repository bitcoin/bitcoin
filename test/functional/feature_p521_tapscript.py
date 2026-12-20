#!/usr/bin/env python3
# Copyright (c) 2026 The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Test P-521 keys in tapscript (bip-p521-tapscript).

66-byte keys are P-521 packed66 Schnorr keys (bip-p521-schnorr). Each check
with a non-empty signature costs 201 validation weight; signatures are 132
bytes, or 133 with a non-zero hash type; the sighash commits to key_version
0x04. Spends go in blocks, since relay policy still rejects these witness
sizes: a P-521 signature is over the 80-byte limit on tapscript stack items.
"""

from test_framework import p521
from test_framework.blocktools import (
    add_witness_commitment,
    create_block,
    create_coinbase,
)
from test_framework.key import (
    compute_xonly_pubkey,
    generate_privkey,
)
from test_framework.messages import (
    COutPoint,
    CTransaction,
    CTxIn,
    CTxInWitness,
    CTxOut,
    ser_string_vector,
)
from test_framework.script import (
    CScript,
    OP_2DUP,
    OP_CHECKSIG,
    OP_CHECKSIGADD,
    OP_CHECKSIGVERIFY,
    OP_CODESEPARATOR,
    OP_DROP,
    OP_NOT,
    OP_NUMEQUAL,
    OP_TRUE,
    OP_VERIFY,
    SIGHASH_ALL,
    SIGHASH_ANYONECANPAY,
    SIGHASH_NONE,
    SIGHASH_SINGLE,
    TaprootSignatureHash,
    taproot_construct,
)
from test_framework.script_assets import AssetDump, FLAGS_ALL, flags_without
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import assert_equal
from test_framework.wallet import MiniWallet

AMOUNT = 100_000
FEE = 10_000
NOFN = 3   # keys in the n-of-n leaf
REUSE = 3  # extra checks with one key in the reuse leaf
EXACT = 3  # checks in the leaves that end with a budget of exactly 0 and -1
ANNEX = b"\x50" + bytes(40)  # 41 bytes: 42 more in the serialized witness

ERR_SIZE = "Invalid P-521 signature size"
ERR_HASHTYPE = "Invalid P-521 signature hash type"
ERR_SIG = "Invalid P-521 signature"
ERR_PUBKEYTYPE = "Public key version reserved for soft-fork upgrades"
ERR_WEIGHT = "Too much signature validation relative to witness weight"
ERR_EVAL_FALSE = "Script evaluated without error but finished with a false/empty top stack element"
ERR_CHECKSIGVERIFY = "Script failed an OP_CHECKSIGVERIFY operation"


def not_on_curve_x():
    """The smallest x with no point on P-521, as a packed66 key."""
    x = 1
    while p521.decode_point(p521.bytes_from_int(x)) is not None:
        x += 1
    return p521.bytes_from_int(x)


class KeyCase:
    def __init__(self):
        self.name = "P521"
        self.L = p521.SIZE
        self.key_version = 0x04
        self.seckeys = [(4000 + i + 1).to_bytes(self.L, "big") for i in range(NOFN)]
        self.pks = [p521.pubkey_gen(sk) for sk in self.seckeys]
        pk = self.pks[0]
        top = 1 << (8 * self.L - 1)
        # 66-byte strings that are not points: a reserved bit (6..1 of byte 0) set,
        # x = p, which is not a field element, and an x with no point on the curve.
        self.badpks = {
            "badkey_reserved": bytes([pk[0] | 0x02]) + pk[1:],
            "badkey_p": p521.P.to_bytes(self.L, "big"),
            "badkey_x": not_on_curve_x(),
        }
        for bad in self.badpks.values():
            assert p521.decode_point(bad) is None
        # x = 0 is a point on P-521: a valid key whose secret no one knows.
        self.zeropk = bytes(self.L)
        assert p521.decode_point(self.zeropk) is not None
        # The same x with the other y: -P, a valid key that P's signatures do not verify under.
        self.negpk = (int.from_bytes(pk, "big") ^ top).to_bytes(self.L, "big")
        assert p521.decode_point(self.negpk) is not None
        nofn = [self.pks[0], OP_CHECKSIG]
        for k in self.pks[1:]:
            nofn += [k, OP_CHECKSIGADD]
        nofn += [NOFN, OP_NUMEQUAL]
        self.weight = 201
        internal = compute_xonly_pubkey(generate_privkey())[0]
        # "exact", "short", "annexed" and "exact_empty": EXACT checks with one
        # key, padded so that the budget left is exactly 0, -1, 0 once ANNEX
        # is added (it sits ANNEX's 42 serialized bytes short), and 0 with an
        # empty signature below (BIP342: 50 + witness size). Each is padded on
        # its own: the leaves need not be at the same depth.
        pad, pad_short, pad_empty, pad_annex = 0, 0, 0, 0
        for _ in range(4):
            self.leaves = [
                ("single", CScript([pk, OP_CHECKSIG])),
                ("empty_ok", CScript([pk, OP_CHECKSIG, OP_NOT])),
                *((name, CScript([bad, OP_CHECKSIG, OP_NOT])) for name, bad in self.badpks.items()),
                ("zerokey", CScript([self.zeropk, OP_CHECKSIG, OP_NOT])),
                ("negkey", CScript([self.negpk, OP_CHECKSIG])),
                ("codesep", CScript([OP_CODESEPARATOR, pk, OP_CHECKSIG])),
                ("nofn", CScript(nofn)),
                ("reuse", CScript([pk] + [OP_2DUP, OP_CHECKSIGVERIFY] * REUSE + [OP_CHECKSIG])),
                ("exact", self.padded(pad)),
                ("short", self.padded(pad_short)),
                ("annexed", self.padded(pad_annex)),
                ("exact_empty", CScript(list(self.padded(pad_empty)) + [OP_VERIFY, pk, OP_CHECKSIG, OP_NOT])),
                ("verify", CScript([pk, OP_CHECKSIGVERIFY, OP_TRUE])),
                ("nokey", CScript([OP_DROP, OP_TRUE])),
            ]
            self.tap = taproot_construct(internal, self.leaves)
            pad += EXACT * self.weight - self.budget("exact")
            pad_short += EXACT * self.weight - 1 - self.budget("short")
            pad_annex += EXACT * self.weight - (len(ANNEX) + 1) - self.budget("annexed")
            pad_empty += EXACT * self.weight - self.budget("exact_empty", [b""])
        assert_equal(self.budget("exact"), EXACT * self.weight)
        assert_equal(self.budget("short"), EXACT * self.weight - 1)
        assert_equal(self.budget("annexed"), EXACT * self.weight - (len(ANNEX) + 1))
        assert_equal(self.budget("exact_empty", [b""]), EXACT * self.weight)

    def padded(self, n):
        return CScript([b"\x01" * max(n, 1), OP_DROP, self.pks[0]] + [OP_2DUP, OP_CHECKSIGVERIFY] * (EXACT - 1) + [OP_CHECKSIG])

    def budget(self, leaf, below=()):
        """50 + the serialized witness of a SIGHASH_DEFAULT spend of leaf, with
        the items below under the signature."""
        info = self.tap.leaves[leaf]
        stack = [*below, bytes(2 * self.L), bytes(info.script), bytes(33 + len(info.merklebranch))]
        return 50 + len(ser_string_vector(stack))


class P521TapscriptTest(BitcoinTestFramework):
    def add_options(self, parser):
        parser.add_argument("--dumpassets", dest="dump_assets", default=None,
                            help="append every spend, as script_assets_test entries, to this JSON file")

    def set_test_params(self):
        self.num_nodes = 1
        self.setup_clean_chain = True

    def block_submit(self, txs, err, msg):
        """err None: the block must be accepted; else rejected with err in the reason."""
        node = self.nodes[0]
        tip = node.getbestblockhash()
        height = node.getblockcount() + 1
        block = create_block(int(tip, 16), create_coinbase(height), ntime=node.getblock(tip)["time"] + 1, txlist=txs)
        add_witness_commitment(block)
        block.solve()
        res = node.submitblock(block.serialize().hex())
        if err is None:
            assert_equal(node.getbestblockhash(), block.hash_hex)
        else:
            assert res is not None and f"({err})" in res, f"{msg}: expected '({err})', got {res}"
            assert_equal(node.getbestblockhash(), tip)
        self.log.info(f"  {'accepted' if err is None else 'rejected'}: {msg}" + ("" if err is None else f" ({res})"))

    def fund(self, case, count):
        """count outputs to case's taproot output, confirmed."""
        tx = self.wallet.send_to(from_node=self.nodes[0], scriptPubKey=case.tap.scriptPubKey, amount=AMOUNT * count)["tx"]
        self.generate(self.nodes[0], 1)
        # Split it, so that every spend below has its own utxo.
        split = CTransaction()
        split.vin = [CTxIn(COutPoint(tx.txid_int, 1))]
        split.vout = [CTxOut(AMOUNT - FEE, case.tap.scriptPubKey) for _ in range(count)]
        utxo = CTxOut(AMOUNT * count, case.tap.scriptPubKey)
        sig = self.sign(case, split, [utxo], "single", 0)
        self.set_witness(case, split, "single", [sig])
        self.block_submit([split], None, f"{case.name}: split funding (SIGHASH_DEFAULT)")
        return [(COutPoint(split.txid_int, i), split.vout[i]) for i in range(count)]

    def sign(self, case, tx, spent, leaf, keyidx, hash_type=0, key_version=None, codeseparator_pos=0xffffffff, annex=None):
        script = dict(case.leaves)[leaf]
        msg = TaprootSignatureHash(tx, spent, hash_type, 0, scriptpath=True, leaf_script=script, codeseparator_pos=codeseparator_pos,
                                   annex=annex, key_version=case.key_version if key_version is None else key_version)
        sig = p521.sign(msg, case.seckeys[keyidx], bytes(32))
        return sig + (bytes([hash_type]) if hash_type else b"")

    def set_witness(self, case, tx, leaf, stack, annex=None):
        info = case.tap.leaves[leaf]
        cb = bytes([info.version + case.tap.negflag]) + case.tap.internal_pubkey + info.merklebranch
        tx.wit.vtxinwit = [CTxInWitness()]
        tx.wit.vtxinwit[0].scriptWitness.stack = stack + [info.script, cb] + ([] if annex is None else [annex])

    def spend(self, case, utxo):
        tx = CTransaction()
        tx.vin = [CTxIn(utxo[0])]
        tx.vout = [CTxOut(utxo[1].nValue - FEE, self.wallet.get_output_script())]
        return tx, [utxo[1]]

    def test_keys(self, case):
        self.log.info(f"{case.name}: {case.L}-byte keys, key_version {case.key_version:#04x}")
        utxos = iter(self.fund(case, 48))
        L = case.L

        def attempt(leaf, make_stack, err, msg, annex=None):
            tx, spent = self.spend(case, next(utxos))
            self.set_witness(case, tx, leaf, make_stack(tx, spent), annex)
            self.dump.add(tx, spent, 0, FLAGS_ALL, f"p521/tapscript: {msg}", err, ["P521"])
            self.block_submit([tx], err, f"{case.name}: {msg}")

        attempt("single", lambda tx, sp: [self.sign(case, tx, sp, "single", 0, SIGHASH_ALL)], None,
                "explicit SIGHASH_ALL (133 bytes)")
        attempt("single", lambda tx, sp: [self.sign(case, tx, sp, "single", 0)[:L * 2] + b"\x00"], ERR_HASHTYPE,
                "explicit hash type 0x00")
        # The other hash types BIP341 defines: the spend has one input and one output, so
        # SIGHASH_SINGLE has its output.
        for ht in (SIGHASH_NONE, SIGHASH_SINGLE, SIGHASH_ALL | SIGHASH_ANYONECANPAY,
                   SIGHASH_NONE | SIGHASH_ANYONECANPAY, SIGHASH_SINGLE | SIGHASH_ANYONECANPAY):
            attempt("single", lambda tx, sp, ht=ht: [self.sign(case, tx, sp, "single", 0, ht)], None, f"hash type {ht:#04x}")
        for ht in (0x04, SIGHASH_ANYONECANPAY, 0xff):
            attempt("single", lambda tx, sp, ht=ht: [self.sign(case, tx, sp, "single", 0)[:L * 2] + bytes([ht])], ERR_HASHTYPE,
                    f"undefined hash type {ht:#04x}")
        # SIGHASH_SINGLE at input 1 of a transaction with one output has no message to sign.
        # The signature has the right size: the message fails, not the signature.
        msg = "SIGHASH_SINGLE without an output at its index"
        (u0, s0), (u1, s1) = next(utxos), next(utxos)
        tx = CTransaction()
        tx.vin = [CTxIn(u0), CTxIn(u1)]
        tx.vout = [CTxOut(s0.nValue + s1.nValue - FEE, self.wallet.get_output_script())]
        spent = [s0, s1]
        sig0 = self.sign(case, tx, spent, "single", 0)
        self.set_witness(case, tx, "single", [sig0])
        tx.wit.vtxinwit.append(CTxInWitness())
        tx.wit.vtxinwit[1].scriptWitness.stack = [sig0 + bytes([SIGHASH_SINGLE])] + tx.wit.vtxinwit[0].scriptWitness.stack[1:]
        self.dump.add(tx, spent, 1, FLAGS_ALL, f"p521/tapscript: {msg}", ERR_HASHTYPE, ["P521"])
        self.block_submit([tx], ERR_HASHTYPE, f"{case.name}: {msg}")
        attempt("single", lambda tx, sp: [self.sign(case, tx, sp, "single", 0, key_version=0)], ERR_SIG,
                "signature over key_version 0")
        attempt("single", lambda tx, sp: [self.sign(case, tx, sp, "single", 0, key_version=0x01)], ERR_SIG,
                "signature over key_version 0x01")

        def flip_s(tx, sp):
            sig = bytearray(self.sign(case, tx, sp, "single", 0))
            sig[-1] ^= 1
            return [bytes(sig)]
        attempt("single", flip_s, ERR_SIG, "altered s")
        attempt("single", lambda tx, sp: [self.sign(case, tx, sp, "single", 0)[:-1]], ERR_SIZE,
                "131-byte signature")
        attempt("single", lambda tx, sp: [self.sign(case, tx, sp, "single", 0) + b"\x01\x01"], ERR_SIZE,
                "134-byte signature")
        attempt("empty_ok", lambda tx, sp: [b""], None, "empty signature: false, no weight")
        attempt("empty_ok", lambda tx, sp: [b"\x01" * (2 * L)], ERR_SIG, "invalid non-empty signature fails the script")
        attempt("verify", lambda tx, sp: [self.sign(case, tx, sp, "verify", 0)], None,
                "OP_CHECKSIGVERIFY, valid signature: pushes nothing")
        attempt("verify", lambda tx, sp: [b""], ERR_CHECKSIGVERIFY, "OP_CHECKSIGVERIFY, empty signature: fails, no weight")
        for leaf, what in (("badkey_reserved", " (a reserved bit set)"), ("badkey_p", " (x = p)"),
                           ("badkey_x", " (x with no point)")):
            attempt(leaf, lambda tx, sp: [b""], None, f"key that is not a point{what}, empty signature")
            # Signed by the first key over this leaf: a parser that let the reserved bit
            # through would read that key and accept the signature.
            attempt(leaf, lambda tx, sp, leaf=leaf: [self.sign(case, tx, sp, leaf, 0)], ERR_SIG,
                    f"key that is not a point{what}, non-empty signature")
        attempt("zerokey", lambda tx, sp: [b""], None, "key with x = 0, a curve point, empty signature")
        attempt("zerokey", lambda tx, sp: [self.sign(case, tx, sp, "zerokey", 0)], ERR_SIG,
                "key with x = 0, a curve point, another key's signature")
        attempt("negkey", lambda tx, sp: [self.sign(case, tx, sp, "negkey", 0)], ERR_SIG,
                "key with the y parity bit flipped (-P): P's signature fails")
        # OP_CODESEPARATOR: the signature commits to the position of the last one executed.
        attempt("codesep", lambda tx, sp: [self.sign(case, tx, sp, "codesep", 0, codeseparator_pos=0)], None,
                "after OP_CODESEPARATOR, signed at its position 0")
        attempt("codesep", lambda tx, sp: [self.sign(case, tx, sp, "codesep", 0)], ERR_SIG,
                "after OP_CODESEPARATOR, signed as if none executed")
        attempt("nofn", lambda tx, sp: [self.sign(case, tx, sp, "nofn", i) for i in reversed(range(NOFN))], None,
                f"{NOFN}-of-{NOFN} fits the budget at weight {(2 * L + 1) + (L + 2)}")
        attempt("nofn", lambda tx, sp: [b""] + [self.sign(case, tx, sp, "nofn", i) for i in reversed(range(NOFN - 1))],
                ERR_EVAL_FALSE, "OP_CHECKSIGADD with an empty signature adds 0")
        attempt("reuse", lambda tx, sp: [self.sign(case, tx, sp, "reuse", 0)], ERR_WEIGHT,
                f"one key checked {REUSE + 1} times exhausts the budget")
        attempt("exact", lambda tx, sp: [self.sign(case, tx, sp, "exact", 0)], None,
                f"{EXACT} checks at weight {case.weight} leave a budget of exactly 0")
        attempt("short", lambda tx, sp: [self.sign(case, tx, sp, "short", 0)], ERR_WEIGHT,
                "one witness byte fewer leaves -1")
        attempt("exact_empty", lambda tx, sp: [b"", self.sign(case, tx, sp, "exact_empty", 0)], None,
                "an empty signature costs nothing with a budget of exactly 0 left")
        # The annex (BIP341) is in the message the signature commits to, and in the budget.
        annex = ANNEX
        attempt("annexed", lambda tx, sp: [self.sign(case, tx, sp, "annexed", 0, annex=annex)], None,
                "an annex's serialized bytes bring the budget to exactly 0", annex)
        attempt("annexed", lambda tx, sp: [self.sign(case, tx, sp, "annexed", 0, annex=annex[:-1])], ERR_WEIGHT,
                "an annex one byte shorter leaves a budget of -1", annex[:-1])
        attempt("single", lambda tx, sp: [self.sign(case, tx, sp, "single", 0, annex=annex)], None,
                "with an annex, signed over it", annex)
        attempt("single", lambda tx, sp: [self.sign(case, tx, sp, "single", 0)], ERR_SIG,
                "with an annex, signed as if none", annex)
        attempt("single", lambda tx, sp: [self.sign(case, tx, sp, "single", 0, annex=annex)], ERR_SIG,
                "signed over an annex the witness does not carry")
        self.test_relay(case, next(utxos), next(utxos))

    def test_relay(self, case, u_empty, u_sig):
        """Active, relay takes 66-byte keys as keys. In a leaf with a P-521 key,
        stack items of up to 133 bytes (a signature with its hash type) are
        standard; elsewhere the 80-byte item limit stays."""
        node = self.nodes[0]

        def relay(utxo, leaf, make_stack):
            tx, spent = self.spend(case, utxo)
            self.set_witness(case, tx, leaf, make_stack(tx, spent))
            return node.testmempoolaccept([tx.serialize().hex()])[0]

        res = relay(u_empty, "empty_ok", lambda tx, sp: [b""])
        assert res["allowed"], res
        self.log.info(f"  relay: {case.name} key with an empty signature is standard")
        # testmempoolaccept does not spend, so one output serves every attempt below.
        for ht, size in ((0, 132), (SIGHASH_ALL, 133)):
            res = relay(u_sig, "single", lambda tx, sp: [self.sign(case, tx, sp, "single", 0, ht)])
            assert res["allowed"], res
            self.log.info(f"  relay: {case.name} {size}-byte signature is standard")
        res = relay(u_sig, "single", lambda tx, sp: [b"\x01" * 134])
        assert_equal(res["reject-reason"], "bad-witness-nonstandard")
        self.log.info(f"  relay: {case.name} a 134-byte item is over the P-521 item limit")
        res = relay(u_sig, "nokey", lambda tx, sp: [b"\x01" * 80])
        assert res["allowed"], res
        res = relay(u_sig, "nokey", lambda tx, sp: [b"\x01" * 81])
        assert_equal(res["reject-reason"], "bad-witness-nonstandard")
        self.log.info(f"  relay: {case.name} a leaf without a P-521 key keeps the 80-byte item limit")

    def test_inactive(self, case):
        """Before activation these keys are unknown types: any non-empty
        signature passes and costs 50, as BIP342 specifies."""
        self.log.info(f"{case.name}: deployment inactive")
        utxos = iter(self.fund_unchecked(case, 2))
        for leaf, stack, msg in (("single", [b"\x01" * 3], "garbage signature passes"),
                                 ("reuse", [b"\x01"], f"{REUSE + 1} checks of one key cost 50 each")):
            tx, spent = self.spend(case, next(utxos))
            self.set_witness(case, tx, leaf, stack)
            self.dump.add(tx, spent, 0, flags_without("P521"), f"p521/inactive: {msg}", None, ["P521"])
            # Relay treats the keys as unknown types, as before the soft fork.
            res = self.nodes[0].testmempoolaccept([tx.serialize().hex()])[0]
            assert not res["allowed"] and ERR_PUBKEYTYPE in res["reject-reason"], res
            self.block_submit([tx], None, f"{case.name}: {msg}")

    def test_activation(self, case):
        """-testactivationheight=p521@H: a block at H - 1 still treats the keys as unknown
        types, and one at H enforces bip-p521-tapscript."""
        node = self.nodes[0]
        utxos = iter(self.fund_unchecked(case, 2))
        h = node.getblockcount() + 2
        self.log.info(f"activation at height {h}")
        self.restart_node(0, extra_args=[f"-testactivationheight=p521@{h}"])
        info = node.getdeploymentinfo()["deployments"]["p521"]
        assert_equal((info["type"], info["height"], info["active"]), ("buried", h, False))
        tx, _ = self.spend(case, next(utxos))
        self.set_witness(case, tx, "single", [b"\x01" * 3])
        self.block_submit([tx], None, f"height {h - 1}: garbage signature passes")
        assert node.getdeploymentinfo()["deployments"]["p521"]["active"]
        height = node.getblockcount() + 1
        tx, spent = self.spend(case, next(utxos))
        self.set_witness(case, tx, "single", [b"\x01" * 3])
        self.block_submit([tx], ERR_SIZE, f"height {height}: garbage signature fails")
        self.set_witness(case, tx, "single", [self.sign(case, tx, spent, "single", 0)])
        self.block_submit([tx], None, f"height {height}: valid signature")

    def fund_unchecked(self, case, count):
        """Like fund(), but the split spends "single" with a garbage signature."""
        tx = self.wallet.send_to(from_node=self.nodes[0], scriptPubKey=case.tap.scriptPubKey, amount=AMOUNT * count)["tx"]
        self.generate(self.nodes[0], 1)
        split = CTransaction()
        split.vin = [CTxIn(COutPoint(tx.txid_int, 1))]
        split.vout = [CTxOut(AMOUNT - FEE, case.tap.scriptPubKey) for _ in range(count)]
        self.set_witness(case, split, "single", [b"\x01"])
        self.block_submit([split], None, f"{case.name}: split funding (garbage signature)")
        return [(COutPoint(split.txid_int, i), split.vout[i]) for i in range(count)]

    def run_test(self):
        self.dump = AssetDump(self.options.dump_assets)
        self.wallet = MiniWallet(self.nodes[0])
        self.generate(self.wallet, 101)
        case = KeyCase()
        self.test_keys(case)
        self.restart_node(0, extra_args=[f"-testactivationheight=p521@{self.nodes[0].getblockcount() + 1000}"])
        self.test_inactive(case)
        self.test_activation(case)
        self.dump.write()


if __name__ == '__main__':
    P521TapscriptTest(__file__).main()
