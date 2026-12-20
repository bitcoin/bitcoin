#!/usr/bin/env python3
# Copyright (c) 2026 The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Test OP_CHECKSHRINCS, OP_CHECKSHRINCSVERIFY and OP_CHECKSHRINCSADD (bip-checkshrincs).

The opcodes verify SHRINCS signatures against 48-byte SHRINCS keys, with
key_version 0x03 in the BIP342 signature message and the context
"bitcoin/tapscript". A non-empty signature to a 48-byte key costs 75
validation weight, or 750 when its first byte is 255, the indicator of a
stateless signature.
As in OP_CHECKSIG*, an empty key fails the script and a key of any other size
is an unknown type: a non-empty signature passes, and relay rejects it. Unlike
OP_CHECKSIG*, such a check costs no validation weight.

In a tapscript that contains one of the opcodes, witness elements and pushes
may be up to 6000 bytes instead of 520, and every opcode treats them as any
other element. Spends go in blocks. Relay policy takes witness items of up
to 5778 bytes, the largest SHRINCS signature with its hash type, in a
tapscript that contains one of the opcodes, and 80 bytes in any other.
"""

import hashlib

from test_framework.blocktools import (
    add_witness_commitment,
    create_block,
    create_coinbase,
)
from test_framework.crypto import shrincs
from test_framework.key import (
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
    ser_string_vector,
)
from test_framework.script import (
    CScript,
    CScriptOp,
    OP_0,
    OP_1,
    OP_2,
    OP_2DROP,
    OP_2DUP,
    OP_2OVER,
    OP_2ROT,
    OP_2SWAP,
    OP_3DUP,
    OP_CHECKSHRINCS,
    OP_CHECKSHRINCSADD,
    OP_CHECKSHRINCSVERIFY,
    OP_CHECKSIGVERIFY,
    OP_CODESEPARATOR,
    OP_DROP,
    OP_DUP,
    OP_ENDIF,
    OP_EQUAL,
    OP_EQUALVERIFY,
    OP_FROMALTSTACK,
    OP_IF,
    OP_IFDUP,
    OP_NIP,
    OP_NOT,
    OP_NUMEQUAL,
    OP_OVER,
    OP_PICK,
    OP_ROLL,
    OP_ROT,
    OP_SHA256,
    OP_SIZE,
    OP_SWAP,
    OP_TOALTSTACK,
    OP_TUCK,
    SIGHASH_ALL,
    SIGHASH_SINGLE,
    TaprootSignatureHash,
    taproot_construct,
)
from test_framework.script_assets import AssetDump, FLAGS_ALL, flags_without
from test_framework.script_util import script_to_p2wsh_script
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import assert_equal
from test_framework.wallet import MiniWallet

AMOUNT = 100_000
FEE = 10_000
CTX = b"bitcoin/tapscript"
KEY_VERSION = 0x03
LARGE = 600  # a witness element larger than MAX_SCRIPT_ELEMENT_SIZE (520)
MAX_ELEMENT = 6000  # MAX_SHRINCS_SCRIPT_ELEMENT_SIZE

ERR_SIG_SIZE = "Invalid SHRINCS signature size"
ERR_HASHTYPE = "Invalid SHRINCS signature hash type"
ERR_SIG = "Invalid SHRINCS signature"
ERR_VERIFY = "Script failed an OP_CHECKSHRINCSVERIFY operation"
ERR_STACK = "Operation not valid with the current stack size"
ERR_SCRIPTNUM = "Script number overflowed or is non-minimally encoded"
ERR_BAD_OPCODE = "Opcode missing or not understood"
ERR_MINIMALDATA = "Data push larger than necessary"
ERR_PUSH_SIZE = "Push value size limit exceeded"
ERR_WEIGHT = "Too much signature validation relative to witness weight"
ERR_EVAL_FALSE = "Script evaluated without error but finished with a false/empty top stack element"
ERR_EMPTY_PUBKEY = "Empty public key in tapscript"
ERR_UPGRADABLE = "Public key version reserved for soft-fork upgrades"


class ShrincsKey:
    """A SHRINCS key with an unbalanced tree of 24 stateful leaves, and its signing state."""

    def __init__(self, seed):
        self.seckey, self.pk = shrincs.shrincs_keygen(hashlib.sha384(seed).digest(), bytes([0, 24]))
        self.counter = 0

    def sign(self, msg, *, stateless=False, counter=None, ctx=CTX):
        if not stateless and counter is None:
            counter = self.counter
            self.counter += 1
        sig = shrincs.shrincs_sign(msg, ctx, self.seckey, None if stateless else counter, None)
        assert isinstance(sig, bytes)
        return sig


class CheckShrincsTest(BitcoinTestFramework):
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

    def fund(self, count):
        node = self.nodes[0]
        utxos = []
        for _ in range(count):
            res = self.wallet.send_to(from_node=node, scriptPubKey=self.tap.scriptPubKey, amount=AMOUNT)
            utxos.append((COutPoint(int(res["txid"], 16), res["sent_vout"]), CTxOut(AMOUNT, self.tap.scriptPubKey)))
            if len(utxos) % 20 == 0:
                self.generate(node, 1)
        self.generate(node, 1)
        return iter(utxos)

    def spend(self):
        utxo = next(self.utxos)
        tx = CTransaction()
        tx.vin = [CTxIn(utxo[0])]
        tx.vout = [CTxOut(utxo[1].nValue - FEE, self.wallet.get_output_script())]
        return tx, [utxo[1]]

    def control(self, leaf):
        info = self.tap.leaves[leaf]
        return bytes([info.version + self.tap.negflag]) + self.tap.internal_pubkey + info.merklebranch

    def sighash(self, tx, spent, leaf, hash_type=0, key_version=KEY_VERSION, codesep=0xffffffff):
        return TaprootSignatureHash(tx, spent, hash_type, 0, scriptpath=True, leaf_script=self.tap.leaves[leaf].script,
                                    codeseparator_pos=codesep, key_version=key_version)

    def attempt(self, leaf, make_stack, err, msg, *, relay_error=None):
        tx, spent = self.spend()
        tx.wit.vtxinwit = [CTxInWitness()]
        tx.wit.vtxinwit[0].scriptWitness.stack = make_stack(tx, spent) + [bytes(self.tap.leaves[leaf].script), self.control(leaf)]
        self.dump.add(tx, spent, 0, self.flags, f"checkshrincs/{leaf}: {msg}", err, ["CHECKSHRINCS"])
        if relay_error is not None:
            res = self.nodes[0].testmempoolaccept([tx.serialize().hex()])[0]
            assert not res["allowed"] and relay_error in res["reject-reason"], res
        self.block_submit([tx], err, msg)

    def attempt_unmatched_single(self, leaf, first_stack, make_stack, err, msg):
        """Spend leaf at inputs 0 and 1 of a transaction with one output, so that a
        SIGHASH_SINGLE signature at input 1 has no output to sign. Dumps input 1."""
        (u0, s0), (u1, s1) = next(self.utxos), next(self.utxos)
        tx = CTransaction()
        tx.vin = [CTxIn(u0), CTxIn(u1)]
        tx.vout = [CTxOut(s0.nValue + s1.nValue - FEE, self.wallet.get_output_script())]
        spent = [s0, s1]
        tx.wit.vtxinwit = [CTxInWitness(), CTxInWitness()]
        for i, make in enumerate([first_stack, make_stack]):
            tx.wit.vtxinwit[i].scriptWitness.stack = make(tx, spent) + [bytes(self.tap.leaves[leaf].script), self.control(leaf)]
        self.dump.add(tx, spent, 1, self.flags, f"checkshrincs/{leaf}: {msg}", err, ["CHECKSHRINCS"])
        self.block_submit([tx], err, msg)

    def relay(self, leaf, make_stack, allowed, msg, reason="bad-witness-nonstandard"):
        """Relay policy: testmempoolaccept takes the spend of leaf, or rejects it for reason."""
        tx, spent = self.spend()
        tx.wit.vtxinwit = [CTxInWitness()]
        tx.wit.vtxinwit[0].scriptWitness.stack = make_stack(tx, spent) + [bytes(self.tap.leaves[leaf].script), self.control(leaf)]
        res = self.nodes[0].testmempoolaccept([tx.serialize().hex()])[0]
        if allowed:
            assert res["allowed"], f"{msg}: {res}"
        else:
            assert not res["allowed"] and reason in res["reject-reason"], f"{msg}: {res}"
        self.log.info(f"  {'relayed' if allowed else 'not relayed'}: {msg}")

    def segwit_v0(self):
        """In a P2WSH script, OP_CHECKSHRINCS* executed is a bad opcode, and unexecuted is skipped."""
        node = self.nodes[0]
        cases = [(CScript([OP_1, OP_1, OP_CHECKSHRINCS]), ERR_BAD_OPCODE, "executed: a bad opcode"),
                 (CScript([OP_0, OP_IF, OP_CHECKSHRINCS, OP_ENDIF, OP_1]), None, "in an unexecuted branch: skipped")]
        outpoints = []
        for script, _, _ in cases:
            res = self.wallet.send_to(from_node=node, scriptPubKey=script_to_p2wsh_script(script), amount=AMOUNT)
            outpoints.append(COutPoint(int(res["txid"], 16), res["sent_vout"]))
        self.generate(node, 1)
        for (script, err, msg), outpoint in zip(cases, outpoints):
            tx = CTransaction()
            tx.vin = [CTxIn(outpoint)]
            tx.vout = [CTxOut(AMOUNT - FEE, self.wallet.get_output_script())]
            tx.wit.vtxinwit = [CTxInWitness()]
            tx.wit.vtxinwit[0].scriptWitness.stack = [bytes(script)]
            spent = [CTxOut(AMOUNT, script_to_p2wsh_script(script))]
            self.dump.add(tx, spent, 0, self.flags, f"checkshrincs/wsh: OP_CHECKSHRINCS {msg}", err, [])
            self.block_submit([tx], err, f"P2WSH, OP_CHECKSHRINCS {msg}")

    def budget(self, leaf, stack):
        """50 + the serialized witness of a spend of leaf with stack."""
        return 50 + len(ser_string_vector(stack + [bytes(self.tap.leaves[leaf].script), self.control(leaf)]))

    def run_test(self):
        self.dump = AssetDump(self.options.dump_assets)
        self.flags = FLAGS_ALL
        self.wallet = MiniWallet(self.nodes[0])
        self.generate(self.wallet, 101)

        a = ShrincsKey(b"a")
        b = ShrincsKey(b"b")
        sk = generate_privkey()
        xpk = compute_xonly_pubkey(sk)[0]
        unknown = bytes([0x01]) + a.pk  # 49 bytes: a key of an unknown type
        key33 = b"\x02" + bytes(32)  # a key of an unknown type in OP_CHECKSIG*, 50 weight per check
        sf_counter = 22
        sf_size = len(a.sign(bytes(32), counter=sf_counter))

        def drain(sig_size, weight):
            """A leaf that drains the budget with 50-weight OP_CHECKSIG* checks, then checks one SHRINCS
            signature of sig_size bytes charged weight, and the leaf's total charge. Without padding the
            budget falls some 250 short; two dropped witness elements of up to 252 bytes pad it."""
            n = 0
            while True:
                n += 1
                script = CScript([OP_2DROP] + [OP_2DUP, OP_CHECKSIGVERIFY] * n + [OP_CHECKSIGVERIFY, a.pk, OP_CHECKSHRINCS])
                stack = [bytes(sig_size), b"\x01", key33, b"", b"", bytes(script), bytes(33 + 32 * 6)]
                charge = 50 * (n + 1) + weight
                if charge - (50 + len(ser_string_vector(stack))) >= 250:
                    return script, charge
        mix_stateful, mix_stateful_charge = drain(sf_size, 75)
        mix_stateless, mix_stateless_charge = drain(5777, 750)
        big = bytes(range(256)) * 2 + b"\x07" * (LARGE - 512)
        biggest = b"\x09" * MAX_ELEMENT
        too_big = b"\x09" * (MAX_ELEMENT + 1)
        # Scripts with the opcode only in a branch that does not run: the element rules still apply.
        P = [OP_0, OP_IF, a.pk, OP_CHECKSHRINCS, OP_ENDIF]
        leaves = [
            ("single", CScript([a.pk, OP_CHECKSHRINCS])),
            ("verify", CScript([a.pk, OP_CHECKSHRINCSVERIFY, OP_1])),
            ("empty_ok", CScript([a.pk, OP_CHECKSHRINCS, OP_NOT])),
            ("add2", CScript([a.pk, OP_CHECKSHRINCS, b.pk, OP_CHECKSHRINCSADD, OP_2, OP_NUMEQUAL])),
            ("hybrid", CScript([xpk, OP_CHECKSIGVERIFY, a.pk, OP_CHECKSHRINCS])),
            ("unknown", CScript([unknown, OP_CHECKSHRINCS])),
            # 200 checks of a 1-byte key, two script bytes each: free, or the budget would run out.
            ("unknown_many", CScript([OP_2DUP, OP_CHECKSHRINCSVERIFY] * 199 + [OP_CHECKSHRINCS])),
            ("mix_stateful", mix_stateful),
            ("mix_stateless", mix_stateless),
            ("unknown_false", CScript([unknown, OP_CHECKSHRINCS, OP_NOT])),
            # Six 80-byte items are dropped, then relay refuses the unknown key as discouraged.
            ("unknown_relay", CScript([OP_2DROP, OP_2DROP, OP_2DROP, unknown, OP_CHECKSHRINCS])),
            ("unknownadd", CScript([OP_0, unknown, OP_CHECKSHRINCSADD, OP_1, OP_NUMEQUAL])),
            ("xonly", CScript([xpk, OP_CHECKSHRINCS])),
            ("empty_key", CScript([b"", OP_CHECKSHRINCS])),
            # Moves, copies and consumption of large elements.
            ("hash", CScript(P + [OP_SHA256, hashlib.sha256(big).digest(), OP_EQUAL])),
            ("size", CScript(P + [OP_SIZE, LARGE, OP_EQUALVERIFY, OP_DROP, OP_1])),
            ("drop", CScript(P + [OP_DROP, OP_1])),
            ("nip", CScript(P + [OP_NIP])),
            ("swap", CScript(P + [OP_SWAP, OP_DROP])),
            ("alt", CScript(P + [OP_TOALTSTACK, OP_FROMALTSTACK, OP_DROP, OP_1])),
            ("rot", CScript(P + [OP_ROT, OP_DROP, OP_DROP])),
            ("2swap", CScript(P + [OP_2SWAP, OP_DROP, OP_DROP, OP_DROP])),
            ("2rot", CScript(P + [OP_2ROT, OP_DROP, OP_2DROP, OP_2DROP])),
            ("roll", CScript(P + [OP_1, OP_ROLL, OP_DROP])),
            ("dup", CScript(P + [OP_DUP, OP_EQUAL])),
            ("2dup", CScript(P + [OP_2DUP, OP_2DROP, OP_DROP])),
            ("3dup", CScript(P + [OP_3DUP, OP_2DROP, OP_2DROP, OP_DROP])),
            ("over", CScript(P + [OP_OVER, OP_2DROP])),
            ("2over", CScript(P + [OP_2OVER, OP_2DROP, OP_2DROP, OP_DROP])),
            ("pick", CScript(P + [OP_1, OP_PICK, OP_2DROP])),
            ("tuck", CScript(P + [OP_TUCK, OP_2DROP])),
            ("ifdup", CScript(P + [OP_IFDUP, OP_2DROP, OP_1])),
            # The final element, pushes, and scripts without the opcodes.
            ("final", CScript(P)),
            ("push_max", CScript(P + [biggest, OP_SIZE, MAX_ELEMENT, OP_EQUALVERIFY, OP_DROP, OP_1])),
            ("push_over", CScript(P + [too_big, OP_DROP, OP_1])),
            ("plain_drop", CScript([OP_DROP, OP_1])),
            # Relay: each opcode raises the item limit, even unexecuted; the byte 0xd2 pushed as data does not.
            ("drop_verify", CScript([OP_DROP, OP_0, OP_IF, OP_CHECKSHRINCSVERIFY, OP_ENDIF, OP_1])),
            ("drop_add", CScript([OP_DROP, OP_0, OP_IF, OP_CHECKSHRINCSADD, OP_ENDIF, OP_1])),
            ("drop_data", CScript([OP_DROP, bytes([OP_CHECKSHRINCS]), OP_DROP, OP_1])),
            ("plain_push", CScript([big, OP_DROP, OP_1])),
            ("success_wins", CScript(P + [CScriptOp(0xbb)])),
            # OP_CODESEPARATOR, too few stack items, and the number of OP_CHECKSHRINCSADD.
            ("codesep", CScript([OP_CODESEPARATOR, a.pk, OP_CHECKSHRINCS])),
            ("under", CScript([OP_CHECKSHRINCS])),
            ("under_verify", CScript([OP_CHECKSHRINCSVERIFY, OP_1])),
            ("under_add", CScript([OP_CHECKSHRINCSADD])),
            ("add_num", CScript([a.pk, OP_CHECKSHRINCSADD])),
            # The largest push by OP_PUSHDATA4, which is not minimal.
            ("push4", CScript(bytes(CScript(P)) + bytes([0x4e]) + MAX_ELEMENT.to_bytes(4, "little") + biggest + bytes(CScript([OP_DROP, OP_1])))),
        ]
        self.tap = taproot_construct(compute_xonly_pubkey(generate_privkey())[0], leaves)
        self.utxos = self.fund(140)

        def sig(key, leaf, hash_type=0, **kwargs):
            key_version = kwargs.pop("key_version", KEY_VERSION)
            codesep = kwargs.pop("codesep", 0xffffffff)
            return lambda tx, sp: [key.sign(self.sighash(tx, sp, leaf, hash_type, key_version, codesep), **kwargs) +
                                   (bytes([hash_type]) if hash_type else b"")]

        def alter(make, fn):
            return lambda tx, sp: [fn(make(tx, sp)[0])]

        self.log.info("OP_CHECKSHRINCS")
        self.attempt("single", sig(a, "single"), None, "stateful signature, SIGHASH_DEFAULT")
        self.attempt("single", sig(a, "single", SIGHASH_ALL), None, "explicit SIGHASH_ALL (S + 1 bytes)")
        self.attempt("single", sig(a, "single", SIGHASH_SINGLE), None, "explicit SIGHASH_SINGLE")
        # A signature of the right size: the message fails, not the signature.
        self.attempt_unmatched_single("single", sig(a, "single", counter=sf_counter),
                                      lambda tx, sp: [a.sign(bytes(32), counter=sf_counter) + bytes([SIGHASH_SINGLE])],
                                      ERR_HASHTYPE, "SIGHASH_SINGLE without an output at its index")
        self.attempt("single", alter(sig(a, "single"), lambda s: s + b"\x00"), ERR_HASHTYPE, "explicit hash type 0x00")
        self.attempt("single", alter(sig(a, "single"), lambda s: s + b"\x04"), ERR_HASHTYPE, "explicit hash type 0x04")
        self.attempt("single", alter(sig(a, "single"), lambda s: s + b"\x01\x01"), ERR_SIG_SIZE, "S + 2 bytes")
        self.attempt("single", alter(sig(a, "single"), lambda s: s[:-1]), ERR_SIG_SIZE, "S - 1 bytes")
        self.attempt("single", sig(a, "single", counter=20), None, "stateful signature at depth 21 (3-byte leaf index)")
        self.attempt("single", sig(a, "single", stateless=True), None, "stateless signature (5777 bytes)")
        self.attempt("single", sig(a, "single", SIGHASH_ALL, stateless=True), None, "stateless signature, explicit SIGHASH_ALL")
        self.attempt("single", alter(sig(a, "single"), lambda s: s[:100] + bytes([s[100] ^ 1]) + s[101:]), ERR_SIG, "altered byte")
        self.attempt("single", sig(a, "single", key_version=0), ERR_SIG, "signature over key_version 0")
        self.attempt("single", sig(a, "single", ctx=b""), ERR_SIG, "signature with an empty context")
        self.attempt("single", sig(b, "single"), ERR_SIG, "signature by another key")
        self.attempt("empty_ok", lambda tx, sp: [b""], None, "empty signature: false, no weight")

        self.log.info("Relay: SHRINCS signatures, and the item limit of scripts with and without the opcodes")
        self.relay("single", sig(a, "single", counter=sf_counter), True, "stateful signature")
        self.relay("single", sig(a, "single", stateless=True), True, "stateless signature (5777 bytes)")
        self.relay("single", sig(a, "single", SIGHASH_ALL, stateless=True), True,
                   "stateless signature with its hash type (5778 bytes)")
        self.relay("drop", lambda tx, sp: [b"\x07" * 5778], True, "a 5778-byte item in a script with OP_CHECKSHRINCS")
        self.relay("drop", lambda tx, sp: [b"\x07" * 5779], False, "a 5779-byte item in a script with OP_CHECKSHRINCS")
        self.relay("plain_drop", lambda tx, sp: [b"\x07" * 80], True, "an 80-byte item in a script without the opcodes")
        self.relay("plain_drop", lambda tx, sp: [b"\x07" * 81], False, "an 81-byte item in a script without the opcodes")
        self.relay("drop_verify", lambda tx, sp: [b"\x07" * 5778], True, "a 5778-byte item, OP_CHECKSHRINCSVERIFY unexecuted")
        self.relay("drop_add", lambda tx, sp: [b"\x07" * 5778], True, "a 5778-byte item, OP_CHECKSHRINCSADD unexecuted")
        self.relay("drop_data", lambda tx, sp: [b"\x07" * 81], False, "an 81-byte item, the byte 0xd2 pushed as data")

        self.log.info("OP_CODESEPARATOR: the signature commits to the position of the last one executed")
        self.attempt("codesep", sig(a, "codesep", codesep=0, counter=sf_counter), None, "signature with codeseparator position 0")
        self.attempt("codesep", sig(a, "codesep", counter=sf_counter), ERR_SIG, "signature without the codeseparator position")

        self.log.info("Too few stack items, and the number of OP_CHECKSHRINCSADD")
        self.attempt("under", lambda tx, sp: [b"\x01"], ERR_STACK, "OP_CHECKSHRINCS with one stack item")
        self.attempt("under_verify", lambda tx, sp: [b"\x01"], ERR_STACK, "OP_CHECKSHRINCSVERIFY with one stack item")
        self.attempt("under_add", lambda tx, sp: [b"\x01", b"\x01"], ERR_STACK, "OP_CHECKSHRINCSADD with two stack items")
        self.attempt("add_num", lambda tx, sp: [b"", b"\x01" * 4], None, "OP_CHECKSHRINCSADD, empty signature, a 4-byte number")
        self.attempt("add_num", lambda tx, sp: [b"", b"\x01" * 5], ERR_SCRIPTNUM, "OP_CHECKSHRINCSADD with a 5-byte number")

        self.log.info("Keys of other sizes: as in OP_CHECKSIG*")
        self.attempt("unknown", lambda tx, sp: [b"\x01" * LARGE], None, "49-byte key, an unknown type: any signature passes")
        self.attempt("unknown_relay", lambda tx, sp: [b"\x01" * 80] + [b"\x02" * 80] * 6, None,
                     "49-byte key, an unknown type: relay rejects it", relay_error=ERR_UPGRADABLE)
        self.attempt("unknown_false", lambda tx, sp: [b""], None, "49-byte key, empty signature: false")
        self.attempt("unknownadd", lambda tx, sp: [b"\x01" * LARGE], None, "49-byte key, OP_CHECKSHRINCSADD: adds 1")
        self.attempt("xonly", lambda tx, sp: [b"\x01" * LARGE], None, "32-byte key, an unknown type here: any signature passes")
        self.attempt("empty_key", lambda tx, sp: [b""], ERR_EMPTY_PUBKEY, "empty key, empty signature: fails")
        self.attempt("empty_key", lambda tx, sp: [b"\x01" * LARGE], ERR_EMPTY_PUBKEY, "empty key, signature: fails")

        self.log.info("Validation weight: 75 or 750 on 48-byte keys, by indicator; none on other keys")
        self.attempt("unknown_many", lambda tx, sp: [b"\xff", b"\x01"], None, "200 checks of a 1-byte key: no weight")
        self.attempt("single", lambda tx, sp: [b"\x01" * 100], ERR_SIG_SIZE, "stateful indicator: charged 75, then verified")
        self.attempt("single", lambda tx, sp: [b"\xff" * 100], ERR_WEIGHT, "stateless indicator: charged 750 before verification")

        def pads(leaf, head, charge):
            """Two dropped witness elements that bring the budget of a spend of leaf to exactly charge."""
            for total in range(505):
                pad = [b"\x03" * min(total, 252), b"\x03" * (total - min(total, 252))]
                if self.budget(leaf, head + pad) == charge:
                    assert total > 0
                    short = [pad[0], pad[1][:-1]] if pad[1] else [pad[0][:-1], b""]
                    assert_equal(self.budget(leaf, head + short), charge - 1)
                    return pad, short
            raise AssertionError(f"{leaf}: no padding reaches {charge}")

        for leaf, charge, kwargs, size in [("mix_stateful", mix_stateful_charge, {"counter": sf_counter}, sf_size),
                                           ("mix_stateless", mix_stateless_charge, {"stateless": True}, 5777)]:
            exact, short = pads(leaf, [bytes(size), b"\x01", key33], charge)
            for pad, err, what in [(exact, None, f"budget of exactly {charge} suffices"), (short, ERR_WEIGHT, f"budget of {charge - 1} does not")]:
                def stack(tx, sp, leaf=leaf, kwargs=kwargs, size=size, pad=pad):
                    shrincs_sig = a.sign(self.sighash(tx, sp, leaf), **kwargs)
                    assert_equal(len(shrincs_sig), size)
                    return [shrincs_sig, b"\x01", key33] + pad
                self.attempt(leaf, stack, err, f"OP_CHECKSIG* checks then one SHRINCS check: {what}")

        self.log.info("OP_CHECKSHRINCSVERIFY and OP_CHECKSHRINCSADD")
        self.attempt("verify", sig(a, "verify"), None, "OP_CHECKSHRINCSVERIFY, valid signature")
        self.attempt("verify", lambda tx, sp: [b""], ERR_VERIFY, "OP_CHECKSHRINCSVERIFY, empty signature")

        def add2(sig_a, sig_b):
            return lambda tx, sp: [sig_b(tx, sp)[0], sig_a(tx, sp)[0]]
        empty = lambda tx, sp: [b""]  # noqa: E731
        self.attempt("add2", add2(sig(a, "add2"), sig(b, "add2")), None, "2-of-2")
        self.attempt("add2", add2(sig(a, "add2"), empty), ERR_EVAL_FALSE, "empty signature adds 0")
        self.attempt("add2", add2(sig(a, "add2"), lambda tx, sp: [bytes([254]) + b"\x01" * 547]), ERR_SIG,
                     "invalid second signature of the right length")

        def hybrid(tx, sp):
            return [a.sign(self.sighash(tx, sp, "hybrid")), sign_schnorr(sk, self.sighash(tx, sp, "hybrid", key_version=0), bytes(32))]
        self.attempt("hybrid", hybrid, None, "secp256k1 and SHRINCS in one script")

        self.log.info("Large elements: moves, copies and consumption")
        for leaf, stack in (("hash", [big]), ("size", [big]), ("drop", [big]), ("nip", [big, b"\x01"]),
                            ("swap", [big, b"\x01"]), ("alt", [big]), ("rot", [big, b"\x01", b"\x01"]),
                            ("2swap", [big, b"\x01", b"\x01", b"\x01"]), ("2rot", [big] + [b"\x01"] * 5),
                            ("roll", [big, b"\x01"]), ("dup", [big]), ("2dup", [big, b"\x01"]),
                            ("3dup", [big, b"\x01", b"\x01"]), ("over", [big, b"\x01"]),
                            ("2over", [big, b"\x01", b"\x01", b"\x01"]), ("pick", [big, b"\x01"]),
                            ("tuck", [b"\x01", big]), ("ifdup", [big])):
            self.attempt(leaf, lambda tx, sp, stack=stack: stack, None, f"{leaf} with a {LARGE}-byte element")
        self.attempt("dup", lambda tx, sp: [biggest], None, f"dup of a {MAX_ELEMENT}-byte element")

        self.log.info("Large elements: the limit, the final element, and scripts without the opcodes")
        self.attempt("drop", lambda tx, sp: [biggest], None, f"a {MAX_ELEMENT}-byte witness element")
        self.attempt("drop", lambda tx, sp: [too_big], ERR_PUSH_SIZE, f"a {MAX_ELEMENT + 1}-byte witness element")
        self.attempt("push_max", lambda tx, sp: [], None, f"a {MAX_ELEMENT}-byte push")
        self.attempt("push_over", lambda tx, sp: [], ERR_PUSH_SIZE, f"a {MAX_ELEMENT + 1}-byte push")
        self.relay("push4", lambda tx, sp: [], False, f"a {MAX_ELEMENT}-byte push by OP_PUSHDATA4: not minimal",
                   reason=ERR_MINIMALDATA)
        self.attempt("push4", lambda tx, sp: [], None, f"a {MAX_ELEMENT}-byte push by OP_PUSHDATA4")
        self.attempt("final", lambda tx, sp: [big], None, "large element left as the result")
        self.attempt("plain_drop", lambda tx, sp: [big], ERR_PUSH_SIZE, "no OP_CHECKSHRINCS*: the 520-byte limit stays")
        self.attempt("plain_push", lambda tx, sp: [], ERR_PUSH_SIZE, "no OP_CHECKSHRINCS*: the 520-byte push limit stays")
        self.attempt("success_wins", lambda tx, sp: [big, big], None, "an undefined OP_SUCCESSx still succeeds")

        self.log.info("Segwit v0 scripts: the opcodes are undefined there, as before")
        self.segwit_v0()

        self.log.info("Deployment inactive: the opcodes are OP_SUCCESSx")
        # bip-checkshrincs activates with P2MR (BIP 360).
        self.restart_node(0, extra_args=["-testactivationheight=p2mr@100000"])
        self.flags = flags_without("CHECKSHRINCS", "P2MR")
        # Relay treats them as before the soft fork.
        self.attempt("single", lambda tx, sp: [b"\x01"], None, "OP_SUCCESS210 with a garbage signature",
                     relay_error="OP_SUCCESSx reserved for soft-fork upgrades")
        self.attempt("dup", lambda tx, sp: [big], None, "OP_SUCCESS210 in an unexecuted branch")
        self.dump.write()


if __name__ == '__main__':
    CheckShrincsTest(__file__).main()
