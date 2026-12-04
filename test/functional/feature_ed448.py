#!/usr/bin/env python3
# Copyright (c) 2026-present The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or https://opensource.org/license/mit/.
"""Exercise the experimental Ed448 witness program across regtest activation."""

from test_framework.blocktools import add_witness_commitment, create_block, create_coinbase
from test_framework.crypto import ed448
from test_framework.messages import COIN, COutPoint, CTransaction, CTxIn, CTxInWitness, CTxOut, SEQUENCE_FINAL, sha256
from test_framework.script import CScript, Ed448SignatureHash, OP_16, OP_TRUE
from test_framework.script_util import script_to_p2wsh_script
from test_framework.test_framework import BitcoinTestFramework, SkipTest
from test_framework.util import assert_equal


ACTIVATION_HEIGHT = 103
MAX_ED448_INPUTS = 80


class Ed448Test(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 3
        self.setup_clean_chain = True
        activation = f'-ed448activationheight={ACTIVATION_HEIGHT}'
        self.extra_args = [['-acceptnonstdtxn=1', activation], [], ['-acceptnonstdtxn=0', activation]]

    def skip_test_if_missing_module(self):
        if not self.config['components'].getboolean('ENABLE_EXPERIMENTAL_ED448'):
            raise SkipTest('Ed448 prototype was not enabled at build time')

    def setup_network(self):
        self.setup_nodes()

    def make_block(self, txs=(), coinbase_script=None, extra_outputs=0):
        tip = self.nodes[0].getblockheader(self.nodes[0].getbestblockhash())
        height = tip['height'] + 1
        coinbase = create_coinbase(height, script_pubkey=coinbase_script)
        if extra_outputs:
            amount = COIN // 2
            coinbase.vout[0].nValue -= amount * extra_outputs
            coinbase.vout.extend(CTxOut(amount, coinbase_script) for _ in range(extra_outputs))
        block = create_block(hashprev=int(tip['hash'], 16), coinbase=coinbase, height=height,
                             ntime=tip['time'] + 1, txlist=list(txs))
        if any(not tx.wit.is_null() for tx in txs):
            add_witness_commitment(block)
        block.solve()
        return block

    def run_test(self):
        upgraded, old_rules, standard_policy = self.nodes
        seed = bytes(ed448.SIZE)
        pubkey, _ = ed448.sign(seed, b'')
        script = CScript([OP_16, sha256(pubkey)])
        witness_script = CScript([OP_TRUE])
        witness_v0 = script_to_p2wsh_script(witness_script)

        funding = []
        for height in range(1, ACTIVATION_HEIGHT - 1):
            coinbase_script = script if height <= 3 else witness_v0 if height == 4 else None
            block = self.make_block(coinbase_script=coinbase_script,
                                    extra_outputs=MAX_ED448_INPUTS if height == 3 else 0)
            if height <= 4:
                funding.append(block.vtx[0])
            for node in self.nodes:
                assert_equal(node.submitblock(block.serialize().hex()), None)

        def spend(parent):
            tx = CTransaction()
            tx.vin = [CTxIn(COutPoint(parent.txid_int, 0))]
            tx.vout = [CTxOut(parent.vout[0].nValue - 1_000, script_to_p2wsh_script(CScript([OP_TRUE])))]
            tx.wit.vtxinwit = [CTxInWitness()]
            return tx

        self.log.info('Accept the same invalid Ed448 witness before activation')
        early = spend(funding[0])
        early.wit.vtxinwit[0].scriptWitness.stack = [bytes(ed448.SIZE * 2), pubkey]
        early_block = self.make_block([early])
        for node in self.nodes:
            assert_equal(node.submitblock(early_block.serialize().hex()), None)
            assert_equal(node.getblockcount(), ACTIVATION_HEIGHT - 1)

        self.log.info('Validate Ed448 spends at the activation block')
        valid = spend(funding[1])
        digest = Ed448SignatureHash(valid, funding[1].vout[:1], 0)
        _, signature = ed448.sign(seed, digest)
        valid.wit.vtxinwit[0].scriptWitness.stack = [signature, pubkey]
        scalar = int.from_bytes(signature[ed448.SIZE:], 'little')
        noncanonical = signature[:ed448.SIZE] + (scalar + ed448.ORDER).to_bytes(ed448.SIZE, 'little')
        invalid_witnesses = [
            [bytes(ed448.SIZE * 2), pubkey],
            [signature],
            [signature, pubkey, b''],
            [signature, pubkey[:-1]],
            [signature[:-1], pubkey],
            [signature, pubkey[:-1] + bytes([pubkey[-1] ^ 128])],
            [noncanonical, pubkey],
        ]
        for i, witness in enumerate(invalid_witnesses):
            invalid = CTransaction(valid)
            invalid.wit.vtxinwit[0].scriptWitness.stack = witness
            invalid_block = self.make_block([invalid])
            assert upgraded.submitblock(invalid_block.serialize().hex()) is not None
            assert_equal(upgraded.getblockcount(), ACTIVATION_HEIGHT - 1)
            if i == 0:
                assert_equal(old_rules.submitblock(invalid_block.serialize().hex()), None)
                assert_equal(old_rules.getblockcount(), ACTIVATION_HEIGHT)

        changed = CTransaction(valid)
        changed.vout[0].nValue -= 1
        assert upgraded.submitblock(self.make_block([changed]).serialize().hex()) is not None

        valid_block = self.make_block([valid])
        for node in (upgraded, standard_policy):
            assert_equal(node.submitblock(valid_block.serialize().hex()), None)
        assert_equal(upgraded.getblockcount(), ACTIVATION_HEIGHT)
        assert_equal(upgraded.getbestblockhash(), valid_block.hash_hex)

        self.log.info('Check opt-in validation and standard relay policy separately')
        pending = spend(funding[2])
        _, pending_sig = ed448.sign(seed, Ed448SignatureHash(pending, funding[2].vout[:1], 0))
        pending.wit.vtxinwit[0].scriptWitness.stack = [pending_sig, pubkey]
        assert_equal(upgraded.testmempoolaccept([pending.serialize().hex()])[0]['allowed'], True)
        assert_equal(standard_policy.testmempoolaccept([pending.serialize().hex()])[0]['allowed'], False)
        pending.wit.vtxinwit[0].scriptWitness.stack = [signature, pubkey]
        assert_equal(upgraded.testmempoolaccept([pending.serialize().hex()])[0]['allowed'], False)

        self.log.info('Enforce the provisional Ed448 block sigop charge')

        def spend_many(input_count):
            parent = funding[2]
            prevouts = parent.vout[:input_count]
            tx = CTransaction()
            tx.vin = [CTxIn(COutPoint(parent.txid_int, i)) for i in range(input_count)]
            tx.vout = [CTxOut(sum(out.nValue for out in prevouts) - 1_000, CScript([OP_TRUE]))]
            for i in range(input_count):
                _, sig = ed448.sign(seed, Ed448SignatureHash(tx, prevouts, i))
                witness = CTxInWitness()
                witness.scriptWitness.stack = [sig, pubkey]
                tx.wit.vtxinwit.append(witness)
            return tx

        too_many = self.make_block([spend_many(MAX_ED448_INPUTS + 1)])
        assert_equal(upgraded.submitblock(too_many.serialize().hex()), 'bad-blk-sigops')
        at_limit = self.make_block([spend_many(MAX_ED448_INPUTS)])
        assert_equal(upgraded.submitblock(at_limit.serialize().hex()), None)

        self.log.info('Check a mixed witness transaction and its previous output commitments')
        prevouts = [funding[3].vout[0], funding[2].vout[MAX_ED448_INPUTS]]
        mixed = CTransaction()
        mixed.vin = [CTxIn(COutPoint(funding[3].txid_int, 0), nSequence=SEQUENCE_FINAL),
                     CTxIn(COutPoint(funding[2].txid_int, MAX_ED448_INPUTS), nSequence=SEQUENCE_FINAL)]
        mixed.vout = [CTxOut(sum(out.nValue for out in prevouts) - 1_000, witness_v0)]
        mixed.wit.vtxinwit = [CTxInWitness(), CTxInWitness()]
        mixed.wit.vtxinwit[0].scriptWitness.stack = [witness_script]
        _, mixed_sig = ed448.sign(seed, Ed448SignatureHash(mixed, prevouts, 1))

        bad_amount = [CTxOut(prevouts[0].nValue + 1, prevouts[0].scriptPubKey), prevouts[1]]
        bad_script = [CTxOut(prevouts[0].nValue, script), prevouts[1]]
        for incorrect_prevouts in (bad_amount, bad_script):
            _, bad_sig = ed448.sign(seed, Ed448SignatureHash(mixed, incorrect_prevouts, 1))
            mixed.wit.vtxinwit[1].scriptWitness.stack = [bad_sig, pubkey]
            assert upgraded.submitblock(self.make_block([mixed]).serialize().hex()) is not None

        mixed.wit.vtxinwit[1].scriptWitness.stack = [mixed_sig, pubkey]
        altered = CTransaction(mixed)
        altered.vin[0].nSequence -= 1
        assert upgraded.submitblock(self.make_block([altered]).serialize().hex()) is not None
        assert_equal(upgraded.submitblock(self.make_block([mixed]).serialize().hex()), None)


if __name__ == '__main__':
    Ed448Test(__file__).main()
