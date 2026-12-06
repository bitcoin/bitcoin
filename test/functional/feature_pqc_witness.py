#!/usr/bin/env python3
# Copyright (c) 2026 The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Test the P2PQ (ML-DSA-65) witness v2 prototype.

The node is built with -DENABLE_PQC_PROTOTYPE=ON. This test:
  * sends coins from the wallet to a witness v2 address whose program is
    SHA256(ML-DSA-65 public key), which exercises address encoding/decoding
    and output standardness;
  * spends that output with an ML-DSA-65 signature generated outside the
    node, which exercises consensus verification;
  * checks that a tampered signature and a mismatched public key are
    rejected.

Signing happens in Python (pyca/cryptography), so the node never handles a
private key: the prototype adds verification only.
"""

import hashlib

from cryptography.hazmat.primitives.asymmetric import mldsa

from test_framework.address import address_to_scriptpubkey
from test_framework.messages import (
    COutPoint,
    CTxIn,
    CTxInWitness,
    CTxOut,
    CTransaction,
)
from test_framework.script import (
    CScript,
    SIGHASH_ALL,
    SegwitV0SignatureHash,
)
from test_framework.segwit_addr import encode_segwit_address
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error

COIN = 100_000_000
PQC_WITNESS_VERSION = 2


class PQCWitnessTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 1
        self.setup_clean_chain = True
        # The prototype is compiled in; nothing else is needed at runtime.

    def skip_test_if_missing_module(self):
        self.skip_if_no_wallet()

    def hrp(self):
        return {"main": "bc", "test": "tb", "signet": "tb", "regtest": "bcrt"}[self.chain]

    def make_key(self):
        priv = mldsa.MLDSA65PrivateKey.generate()
        pub = priv.public_key().public_bytes_raw()
        return priv, pub, hashlib.sha256(pub).digest()

    def sign_spend(self, tx, index, amount, program, priv, pub, tamper_sig=False, wrong_pubkey=None):
        """Sign input `index` of `tx` with ML-DSA-65 and attach the witness."""
        script_code = CScript([PQC_WITNESS_VERSION, program])
        sighash = SegwitV0SignatureHash(script_code, tx, index, SIGHASH_ALL, amount)
        sig = priv.sign(sighash)
        if tamper_sig:
            sig = bytearray(sig)
            sig[100] ^= 0x01
            sig = bytes(sig)
        stack = [sig + bytes([SIGHASH_ALL]), wrong_pubkey if wrong_pubkey is not None else pub]
        tx.wit.vtxinwit = [CTxInWitness() for _ in tx.vin]
        tx.wit.vtxinwit[index].scriptWitness.stack = stack
        return tx.serialize().hex()

    def run_test(self):
        node = self.nodes[0]
        node.createwallet("pqc")
        wallet = node.get_wallet_rpc("pqc")
        self.generatetoaddress(node, 101, wallet.getnewaddress())

        priv, pub, program = self.make_key()
        assert_equal(len(pub), 1952)
        addr = encode_segwit_address(self.hrp(), PQC_WITNESS_VERSION, program)
        self.log.info(f"ML-DSA-65 address: {addr}")

        # Address decoding and re-encoding must round-trip.
        info = node.validateaddress(addr)
        assert_equal(info["isvalid"], True)
        assert_equal(info["iswitness"], True)
        assert_equal(info["witness_version"], PQC_WITNESS_VERSION)
        assert_equal(info["witness_program"], program.hex())
        assert_equal(info["address"], addr)

        # The wallet sends to the P2PQ output: witness v2 outputs are standard.
        txid = wallet.sendtoaddress(addr, 1.0)
        raw = node.getrawtransaction(txid, 1)  # still in the mempool
        vout = next(v for v in raw["vout"] if v["scriptPubKey"].get("address") == addr)
        assert_equal(vout["scriptPubKey"]["type"], "witness_unknown")
        assert_equal(vout["scriptPubKey"]["hex"], CScript([PQC_WITNESS_VERSION, program]).hex())
        amount = int(round(vout["value"] * COIN))
        self.generate(node, 1)

        def build_spend():
            tx = CTransaction()
            tx.version = 2
            tx.vin = [CTxIn(COutPoint(int(txid, 16), vout["n"]), b"", 0)]
            tx.vout = [CTxOut(amount - 100_000, address_to_scriptpubkey(wallet.getnewaddress()))]
            return tx

        # 1. A tampered signature must be rejected by consensus.
        bad_sig_tx = self.sign_spend(build_spend(), 0, amount, program, priv, pub, tamper_sig=True)
        assert_raises_rpc_error(-26, "Invalid post-quantum", node.sendrawtransaction, bad_sig_tx)

        # 2. A valid signature under a different key must fail the program hash.
        _, other_pub, _ = self.make_key()
        wrong_key_tx = self.sign_spend(build_spend(), 0, amount, program, priv, pub, wrong_pubkey=other_pub)
        assert_raises_rpc_error(-26, "Witness program hash mismatch", node.sendrawtransaction, wrong_key_tx)

        # 3. The valid spend is accepted and confirmed.
        good_tx = self.sign_spend(build_spend(), 0, amount, program, priv, pub)
        spend_txid = node.sendrawtransaction(good_tx)
        assert spend_txid in node.getrawmempool()
        self.generate(node, 1)
        assert_equal(wallet.gettransaction(spend_txid)["confirmations"], 1)

        self.log.info("P2PQ spend verified end to end")


if __name__ == "__main__":
    PQCWitnessTest(__file__).main()
