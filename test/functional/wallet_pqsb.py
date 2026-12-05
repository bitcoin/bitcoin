#!/usr/bin/env python3
# Copyright (c) The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Test creating and spending PQSB locks with the wallet."""

from concurrent.futures import ThreadPoolExecutor
from decimal import Decimal
import re
import time

from test_framework.descriptors import descsum_create
from test_framework.messages import COIN
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import (
    assert_equal,
    assert_greater_than_or_equal,
    assert_not_equal,
    assert_raises_rpc_error,
)
from test_framework.wallet_util import WalletUnlock

# The weakest lock, which takes about ten nonces to sign.
LEVEL = 56
# Number of locks that a wallet has beyond those that it handed out.
LOOKAHEAD = 20
FEE_RATE = 10


def spend_lock(wallet, coin, recipients, **kwargs):
    """Spend one output of a lock."""
    return wallet.spendpqsb([{"txid": coin[0], "vout": coin[1]}], recipients, **kwargs)["transactions"][0]


class WalletPQSBTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 1
        # The spends have to be standard.
        self.extra_args = [["-acceptnonstdtxn=0", "-deprecatedrpc=encryptwallet"]]

    def skip_test_if_missing_module(self):
        self.skip_if_no_wallet()

    def fund_lock(self, wallet, amounts=(1,)):
        address = wallet.createpqsbaddress(level=LEVEL)["address"]
        for amount in amounts:
            self.funder.sendtoaddress(address, amount)
        self.generate(self.nodes[0], 1)
        return [(utxo["txid"], utxo["vout"]) for utxo in wallet.listunspent(addresses=[address])]

    def reused(self, wallet, coin):
        """Whether listunspent has an output as one to an address that was spent from, None if it does not say."""
        return next(utxo.get("reused") for utxo in wallet.listunspent() if (utxo["txid"], utxo["vout"]) == coin)

    def lock_count(self, wallet, params="59,"):
        """Number of locks that a wallet has, by default those of the level of the test."""
        return len([desc for desc in wallet.listdescriptors()["descriptors"] if desc["desc"].startswith(f"wsh(pqsb({params}")])

    def wallet_file(self, wallet):
        backup = self.nodes[0].datadir_path / "file.bak"
        wallet.backupwallet(backup)
        return backup.read_bytes()

    def check_nonce(self, decoded):
        """The search for the signature of a lock chose the locktime and the sequence number of its input."""
        assert 500_000_000 <= decoded["locktime"] < 500_000_000 + 2**29
        # The other inputs have one of the two sequence numbers that the wallet uses.
        assert_equal(len([txin for txin in decoded["vin"] if 2**31 <= txin["sequence"] < 0xfffffffd]), 1)
        assert "nulldata" not in [txout["scriptPubKey"]["type"] for txout in decoded["vout"]]

    def run_test(self):
        node = self.nodes[0]
        self.funder = node.get_wallet_rpc(self.default_wallet_name)
        node.createwallet("pqsb")
        wallet = node.get_wallet_rpc("pqsb")
        dest = self.funder.getnewaddress()

        self.log.info("Create a lock and pay to its address")
        assert_raises_rpc_error(-8, "Invalid level 81", wallet.createpqsbaddress, level=81)
        address = wallet.createpqsbaddress(label="lock", level=LEVEL)["address"]
        info = wallet.getaddressinfo(address)
        assert info["ismine"] and info["solvable"]
        assert info["parent_desc"].startswith("wsh(pqsb(59,")
        assert_equal(info["labels"], ["lock"])
        # A backup from now on has the locks of the next addresses, also those of the other five levels.
        assert_equal(self.lock_count(wallet), 1 + LOOKAHEAD)
        assert_equal(self.lock_count(wallet, params=""), 6 * (1 + LOOKAHEAD))
        assert_equal(list(wallet.getaddressesbylabel("lock")), [address])
        assert_equal(wallet.listlabels(), ["lock"])
        self.funder.sendtoaddress(address, 1)
        self.generate(node, 1)
        utxo = wallet.listunspent()[0]
        assert_equal(utxo["address"], address)
        assert_equal(wallet.getbalance(), 1)

        self.log.info("Calls at the same time get a lock each")

        def create(_):
            connection = node.create_new_rpc_connection()
            return (connection("-rpcwallet=pqsb") if node.use_cli else connection / "wallet/pqsb").createpqsbaddress(level=LEVEL)["address"]
        with ThreadPoolExecutor(max_workers=4) as executor:
            assert_equal(len(set(executor.map(create, range(8)))), 8)
        assert_equal(self.lock_count(wallet), 9 + LOOKAHEAD)

        self.log.info("The lock is only spent on request")
        assert_raises_rpc_error(-6, "Insufficient funds", wallet.sendtoaddress, dest, 0.5)
        assert_raises_rpc_error(-6, "Total value of UTXO pool too low", wallet.sendall, [dest])

        self.log.info("Spend the lock to an address and to a new lock for the rest")
        # The wallet file has the number of the next lock.
        wallet.unloadwallet()
        node.loadwallet("pqsb")
        change = wallet.createpqsbaddress(level=LEVEL)["address"]
        assert_not_equal(change, address)
        assert_equal(self.lock_count(wallet), 10 + LOOKAHEAD)
        spend_args = [utxo["txid"], utxo["vout"]]
        for recipients in [[{dest: 0.25}], [dest, change]]:
            assert_raises_rpc_error(-8, "Must provide exactly one address without a specified amount", spend_lock, wallet, spend_args, recipients)
        for threads in [0, 100_000]:
            assert_raises_rpc_error(-8, "Invalid number of threads", spend_lock, wallet, spend_args, [dest], threads=threads)
        assert_raises_rpc_error(-6, "Insufficient funds for fees", spend_lock, wallet, spend_args, [{dest: 1}, change])
        assert_raises_rpc_error(-6, "below dust threshold", spend_lock, wallet, spend_args, [{dest: 0.000001}, change])
        for allow_key_reuse in [False, True]:
            assert_raises_rpc_error(-4, "pays to the PQSB lock that it spends", spend_lock, wallet, spend_args, [{dest: 0.25}, address], allow_key_reuse=allow_key_reuse)
        funder_utxo = self.funder.listunspent()[0]
        assert_raises_rpc_error(-8, "does not belong to a PQSB lock", spend_lock, self.funder, (funder_utxo["txid"], funder_utxo["vout"]), [dest])

        spend = spend_lock(wallet, spend_args, [{dest: 0.25}, change], fee_rate=FEE_RATE, threads=1)
        assert_greater_than_or_equal(spend["nonces"], 1)
        tx = wallet.gettransaction(txid=spend["txid"], verbose=True)
        entry = node.getmempoolentry(spend["txid"])
        # The fee is for the largest signature, which is a few bytes larger than most.
        assert_greater_than_or_equal(entry["fees"]["base"] * COIN, entry["vsize"] * FEE_RATE)
        assert_greater_than_or_equal((entry["vsize"] + 6) * FEE_RATE, entry["fees"]["base"] * COIN)
        outputs = tx["decoded"]["vout"]
        assert_equal(len(outputs), 2)
        assert_equal(outputs[0]["value"], Decimal("0.25"))
        assert_equal(outputs[1]["value"], Decimal("0.75") - entry["fees"]["base"])
        assert_equal(outputs[1]["scriptPubKey"]["address"], change)
        self.check_nonce(tx["decoded"])
        assert_raises_rpc_error(-8, "Input not available", spend_lock, wallet, spend_args, [dest])
        self.generate(node, 1)
        assert_equal(wallet.gettransaction(spend["txid"])["confirmations"], 1)

        self.log.info("Several locks are spent with a transaction each")
        coins = self.fund_lock(wallet) + self.fund_lock(wallet)
        inputs = [{"txid": txid, "vout": vout} for txid, vout in coins]
        assert_raises_rpc_error(-8, "Must provide inputs, each of them once", wallet.spendpqsb, [], [dest])
        assert_raises_rpc_error(-8, "Must provide inputs, each of them once", wallet.spendpqsb, inputs + inputs[:1], [dest])
        assert_raises_rpc_error(-8, "Input not available", wallet.spendpqsb, inputs + [{"txid": coins[0][0], "vout": 100}], [dest])
        assert_equal(len(wallet.listunspent(addresses=[node.gettxout(*coin)["scriptPubKey"]["address"] for coin in coins])), 2)
        # Every transaction pays the recipients, and a lock should be paid once.
        assert_raises_rpc_error(-8, "Several transactions would pay to a PQSB lock of this wallet", wallet.spendpqsb, inputs, [change])
        spends = wallet.spendpqsb(inputs, [dest])["transactions"]
        assert_equal([node.getrawtransaction(spend["txid"], True)["vin"][0]["txid"] for spend in spends], [coin[0] for coin in coins])
        self.generate(node, 1)

        self.log.info("A lock signs for a confirmed output only")
        address = wallet.createpqsbaddress(level=LEVEL)["address"]
        unconfirmed = {"txid": self.funder.sendtoaddress(address, 1), "vout": 0}
        unconfirmed["vout"] = [out["n"] for out in node.getrawtransaction(unconfirmed["txid"], True)["vout"] if out["scriptPubKey"].get("address") == address][0]
        node.syncwithvalidationinterfacequeue()
        assert_raises_rpc_error(-8, "is not a confirmed and spendable output of this wallet", wallet.spendpqsb, [unconfirmed], [dest])
        assert_raises_rpc_error(-4, "The inputs of a transaction with a PQSB input have to be confirmed and unspent", wallet.sendall, recipients=[dest], inputs=[unconfirmed])
        self.generate(node, 1)
        assert wallet.spendpqsb([unconfirmed], [dest])["transactions"][0]["txid"] in node.getrawmempool()
        # Neither when a reorg has taken the payment out of the chain.
        coin, = self.fund_lock(wallet)
        tip = node.getbestblockhash()
        node.invalidateblock(tip)
        assert_raises_rpc_error(-8, "is not a confirmed and spendable output of this wallet", spend_lock, wallet, coin, [dest])
        node.reconsiderblock(tip)
        assert spend_lock(wallet, coin, [dest])["txid"] in node.getrawmempool()

        self.log.info("The key of a lock signs one transaction")
        first, second = self.fund_lock(wallet, amounts=(1, 2))
        assert_equal([self.reused(wallet, coin) for coin in (first, second)], [False, False])
        assert "reused" not in self.funder.listunspent()[0]
        for allow_key_reuse in [False, True]:
            assert_raises_rpc_error(-8, "Two inputs are outputs of the same PQSB lock", wallet.spendpqsb, [{"txid": coin[0], "vout": coin[1]} for coin in (first, second)], [dest], allow_key_reuse=allow_key_reuse)
        output = f"PQSB input {first[0]}:{first[1]}"
        with node.assert_debug_log([f"Searching for the signature of {output} at level {LEVEL}", f"Signed {output} at level {LEVEL} with transaction"], unexpected_msgs=["pqsb.1 thread start"]):
            signed = spend_lock(wallet, first, [dest])["txid"]
        assert_equal(self.reused(wallet, second), True)
        assert_raises_rpc_error(-4, f"The key of this PQSB lock has signed transaction {signed}", spend_lock, wallet, second, [dest])
        # With reuse allowed the key signs again, but only once the transaction that it signed has 6 confirmations.
        unsettled = f"Transaction {signed}, which the key of this PQSB lock has signed, has fewer than 6 confirmations"
        assert_raises_rpc_error(-4, unsettled, spend_lock, wallet, second, [dest], allow_key_reuse=True)
        # A call with several inputs signs for none of them if the key of one would not sign.
        other, = self.fund_lock(wallet)
        assert_raises_rpc_error(-4, f"The key of this PQSB lock has signed transaction {signed}", wallet.spendpqsb, [{"txid": coin[0], "vout": coin[1]} for coin in (other, second)], [dest])
        assert spend_lock(wallet, other, [dest])["txid"] in node.getrawmempool()
        self.generate(node, 4)
        assert_equal(wallet.gettransaction(signed)["confirmations"], 5)
        assert_raises_rpc_error(-4, unsettled, spend_lock, wallet, second, [dest], allow_key_reuse=True)
        self.generate(node, 1)
        with node.assert_debug_log([f"The key of the PQSB lock of input {second[0]}:{second[1]} has signed before"]):
            spend = spend_lock(wallet, second, [dest], allow_key_reuse=True, nonce_output=True)
        assert spend["txid"] in node.getrawmempool()
        decoded = wallet.gettransaction(txid=spend["txid"], verbose=True)["decoded"]
        assert_equal(decoded["vout"][-1]["scriptPubKey"]["type"], "nulldata")
        assert_equal(len(decoded["vout"][-1]["scriptPubKey"]["hex"]), 2 * 34)
        assert_greater_than_or_equal(node.getblockcount(), decoded["locktime"])
        assert_equal(decoded["vin"][0]["sequence"], 0xfffffffe)

        self.log.info("send and sendall spend a lock that is among their inputs")
        coins = [{"txid": txid, "vout": vout} for txid, vout in self.fund_lock(wallet) + self.fund_lock(wallet) + self.fund_lock(wallet)]
        assert_raises_rpc_error(-8, "A transaction cannot spend more than one output of a PQSB lock", wallet.sendall, recipients=[dest], inputs=coins[:2])
        sent = wallet.sendall(recipients=[dest], inputs=coins[:1])
        assert sent["complete"] and sent["txid"] in node.getrawmempool()
        self.check_nonce(wallet.gettransaction(txid=sent["txid"], verbose=True)["decoded"])
        assert_raises_rpc_error(-4, "Transaction spends a PQSB lock", wallet.bumpfee, sent["txid"])

        # The wallet adds an input of another descriptor and signs it after the nonce is set.
        self.funder.sendtoaddress(wallet.getnewaddress(), 1)
        self.generate(node, 1)
        assert_raises_rpc_error(-4, "The signature of a PQSB input chooses the locktime", wallet.send, outputs={dest: 1.5}, options={"inputs": coins[1:2], "add_inputs": True, "locktime": node.getblockcount() + 100})
        sent = wallet.send(outputs={dest: 1.5}, options={"inputs": coins[1:2], "add_inputs": True})
        assert sent["complete"] and sent["txid"] in node.getrawmempool()
        decoded = wallet.gettransaction(txid=sent["txid"], verbose=True)["decoded"]
        assert_equal(len(decoded["vin"]), 2)
        assert_equal(wallet.listlockunspent(), [])
        self.check_nonce(decoded)
        assert_equal(wallet.listunspent(addresses=[node.gettxout(coins[2]["txid"], coins[2]["vout"])["scriptPubKey"]["address"]])[0]["solvable"], True)
        self.generate(node, 1)

        self.log.info("A signature leaves the wallet in a PSBT and is given again for the same transaction only")
        coin, extra = self.fund_lock(wallet, amounts=(1, 2))
        assert_equal(self.reused(wallet, extra), False)
        signed = wallet.sendall(recipients=[dest], inputs=[{"txid": coin[0], "vout": coin[1]}], psbt=True, lock_unspents=True)
        assert signed["complete"] and signed["txid"] not in node.getrawmempool()
        # The key has signed for a transaction that the wallet does not have yet.
        assert_equal(self.reused(wallet, extra), True)
        for output in (coin, extra):
            assert_raises_rpc_error(-4, f"Transaction {signed['txid']}, which the key of this PQSB lock has signed, has fewer than 6 confirmations", spend_lock, wallet, output, [dest], fee_rate=FEE_RATE, allow_key_reuse=True)
        assert_equal([tx["txid"] for tx in wallet.getpqsbinfo()["signed"]], [signed["txid"]])
        assert_equal(wallet.listlockunspent(), [{"txid": coin[0], "vout": coin[1]}])
        assert_equal(wallet.sendall(recipients=[dest], inputs=[{"txid": coin[0], "vout": coin[1]}], psbt=True)["hex"], signed["hex"])
        assert_raises_rpc_error(-4, f"The key of this PQSB lock has signed transaction {signed['txid']}", spend_lock, wallet, coin, [dest], fee_rate=FEE_RATE)
        wallet.unloadwallet()
        node.loadwallet("pqsb")
        assert_equal(wallet.listlockunspent(), [{"txid": coin[0], "vout": coin[1]}])
        assert_raises_rpc_error(-4, f"The key of this PQSB lock has signed transaction {signed['txid']}", spend_lock, wallet, coin, [dest], fee_rate=FEE_RATE)
        assert_equal(node.sendrawtransaction(signed["hex"]), signed["txid"])
        node.syncwithvalidationinterfacequeue()
        assert_equal(wallet.getpqsbinfo()["signed"], [])
        assert_equal(wallet.listlockunspent(), [])
        self.check_nonce(node.decoderawtransaction(signed["hex"]))

        self.log.info("The lock signs first in a PSBT, and only if the wallet can sign the other inputs")
        coin, = self.fund_lock(wallet)
        other = self.funder.listunspent()[0]
        psbt = node.createpsbt(inputs=[{"txid": other["txid"], "vout": other["vout"]}, {"txid": coin[0], "vout": coin[1]}], outputs=[{dest: other["amount"] + Decimal("0.999")}])
        assert_raises_rpc_error(-4, "The wallet cannot sign the other inputs", wallet.walletprocesspsbt, psbt)
        too_much = node.createpsbt(inputs=[{"txid": coin[0], "vout": coin[1]}], outputs=[{dest: 2}])
        assert_raises_rpc_error(-4, "The outputs of the transaction are larger than its inputs", wallet.walletprocesspsbt, too_much)
        own = [{"txid": utxo["txid"], "vout": utxo["vout"]} for utxo in wallet.listunspent() if not utxo["desc"].startswith("wsh(pqsb(")][0]
        twice = node.createpsbt(inputs=[{"txid": coin[0], "vout": coin[1]}, own, own], outputs=[{dest: 0.999}])
        assert_raises_rpc_error(-4, "The transaction is not valid (bad-txns-inputs-duplicate)", wallet.walletprocesspsbt, twice)
        dust = node.createpsbt(inputs=[{"txid": coin[0], "vout": coin[1]}], outputs=[{dest: 0.999}, {self.funder.getnewaddress(): 0.000001}])
        assert_raises_rpc_error(-4, "The transaction is not standard (dust)", wallet.walletprocesspsbt, dust)
        # The fee cannot be raised later. Below the minimum relay fee the lock signs a transaction of version 3 only, for which a child can pay.
        free = node.createpsbt(inputs=[{"txid": coin[0], "vout": coin[1]}], outputs=[{dest: 1}])
        assert_raises_rpc_error(-4, "The fee of the transaction is below the minimum relay fee", wallet.walletprocesspsbt, free)
        costly = node.createpsbt(inputs=[{"txid": coin[0], "vout": coin[1]}], outputs=[{dest: 0.5}])
        assert_raises_rpc_error(-4, "Fee exceeds maximum configured by user", wallet.walletprocesspsbt, costly)
        free_coin, = self.fund_lock(wallet)
        processed = wallet.walletprocesspsbt(node.createpsbt(inputs=[{"txid": free_coin[0], "vout": free_coin[1]}], outputs=[{dest: 1}], version=3))
        assert processed["complete"]
        self.generateblock(node, output=dest, transactions=[processed["hex"]])
        node.syncwithvalidationinterfacequeue()
        assert_equal(wallet.getpqsbinfo()["signed"], [])
        # The search replaces the locktime, so one that still delays the transaction would be lost.
        delayed = node.createpsbt(inputs=[{"txid": coin[0], "vout": coin[1]}], outputs=[{dest: 0.999}], locktime=node.getblockcount() + 100)
        assert_raises_rpc_error(-4, "The signature of a PQSB input chooses the locktime", wallet.walletprocesspsbt, delayed)
        # It replaces the sequence number of the input as well, and a relative lock time with it.
        relative = node.createpsbt(inputs=[{"txid": coin[0], "vout": coin[1], "sequence": 10}], outputs=[{dest: 0.999}])
        assert_raises_rpc_error(-4, "The signature of a PQSB input chooses its sequence number", wallet.walletprocesspsbt, relative)
        reached = node.createpsbt(inputs=[{"txid": coin[0], "vout": coin[1]}], outputs=[{dest: 0.999}], locktime=node.getblockcount())
        assert_raises_rpc_error(-4, "A PQSB input is signed with the sighash type ALL", wallet.walletprocesspsbt, psbt=reached, sighashtype="NONE")
        early = self.funder.walletprocesspsbt(psbt=psbt, finalize=False)["psbt"]
        assert_raises_rpc_error(-4, "The PQSB input has to be signed before the other inputs", wallet.walletprocesspsbt, early)
        psbt = wallet.walletcreatefundedpsbt(inputs=[{"txid": coin[0], "vout": coin[1]}], outputs=[{dest: 1.2}], options={"add_inputs": True})["psbt"]
        added, = [{"txid": txin["previous_txid"], "vout": txin["previous_vout"]} for txin in node.decodepsbt(psbt)["inputs"] if txin["previous_txid"] != coin[0]]
        # Nor does it sign if the wallet has spent another input in the meantime.
        wallet.sendall(recipients=[wallet.getnewaddress()], inputs=[added])
        assert_raises_rpc_error(-4, "The inputs of a transaction with a PQSB input have to be confirmed and unspent", wallet.walletprocesspsbt, psbt)
        self.generate(node, 1)
        psbt = wallet.walletcreatefundedpsbt(inputs=[{"txid": coin[0], "vout": coin[1]}], outputs=[{dest: 1.2}], options={"add_inputs": True})["psbt"]
        added, = [{"txid": txin["previous_txid"], "vout": txin["previous_vout"]} for txin in node.decodepsbt(psbt)["inputs"] if txin["previous_txid"] != coin[0]]
        processed = wallet.walletprocesspsbt(psbt)
        assert processed["complete"]
        self.check_nonce(node.decoderawtransaction(processed["hex"]))
        # Until the wallet has the transaction, its inputs are locked and no other lock signs for them.
        assert_equal(len(wallet.listlockunspent()), 2)
        other_coin, = self.fund_lock(wallet)
        other_lock = {"txid": other_coin[0], "vout": other_coin[1]}
        txid = node.decoderawtransaction(processed["hex"])["txid"]
        assert_raises_rpc_error(-4, f"Transaction {txid}, which a PQSB lock has signed, spends an input of the transaction", wallet.sendall, recipients=[dest], inputs=[other_lock, added])
        node.sendrawtransaction(processed["hex"])
        self.generate(node, 1)
        node.syncwithvalidationinterfacequeue()
        assert_equal(wallet.listlockunspent(), [])

        self.log.info("A signed transaction that cannot confirm does not keep the output of its lock")
        stuck, = self.fund_lock(wallet)
        psbt = wallet.walletcreatefundedpsbt(inputs=[{"txid": stuck[0], "vout": stuck[1]}], outputs=[{dest: 1.2}], options={"add_inputs": True})["psbt"]
        added, = [{"txid": txin["previous_txid"], "vout": txin["previous_vout"]} for txin in node.decodepsbt(psbt)["inputs"] if txin["previous_txid"] != stuck[0]]
        txid = node.decoderawtransaction(wallet.walletprocesspsbt(psbt)["hex"])["txid"]
        wallet.lockunspent(True, [added])
        wallet.sendall(recipients=[wallet.getnewaddress()], inputs=[added])
        # Not while the transaction that spends its other input is unconfirmed.
        pending = f"Transaction {txid}, which the key of this PQSB lock has signed, has fewer than 6 confirmations"
        assert_raises_rpc_error(-4, pending, spend_lock, wallet, stuck, [dest], allow_key_reuse=True)
        tip = self.generate(node, 1)[0]
        assert_equal(wallet.getpqsbinfo()["signed"], [])
        assert_raises_rpc_error(-4, f"The key of this PQSB lock has signed transaction {txid}", spend_lock, wallet, stuck, [dest])
        # Nor after a reorganization that removes that transaction, with which the signed one can confirm again.
        node.invalidateblock(tip)
        node.syncwithvalidationinterfacequeue()
        assert_equal([tx["txid"] for tx in wallet.getpqsbinfo()["signed"]], [txid])
        assert_raises_rpc_error(-4, pending, spend_lock, wallet, stuck, [dest], allow_key_reuse=True)
        node.reconsiderblock(tip)
        node.syncwithvalidationinterfacequeue()
        assert spend_lock(wallet, stuck, [dest], allow_key_reuse=True)["txid"] in node.getrawmempool()
        assert_equal(wallet.listlockunspent(), [])
        # The same goes for a signed transaction in the wallet that conflicts with a confirmed one.
        stuck, = self.fund_lock(wallet)
        sent = wallet.send(outputs={dest: 1.2}, options={"inputs": [{"txid": stuck[0], "vout": stuck[1]}], "add_inputs": True})
        added, = [{"txid": txin["txid"], "vout": txin["vout"]} for txin in wallet.gettransaction(txid=sent["txid"], verbose=True)["decoded"]["vin"] if txin["txid"] != stuck[0]]
        value = node.gettxout(added["txid"], added["vout"], include_mempool=False)["value"]
        conflict = wallet.signrawtransactionwithwallet(node.createrawtransaction([added], [{dest: value - Decimal("0.0001")}]))["hex"]
        self.generateblock(node, output=dest, transactions=[conflict])
        assert_equal(wallet.gettransaction(sent["txid"])["confirmations"], -1)
        assert spend_lock(wallet, stuck, [dest], allow_key_reuse=True)["txid"] in node.getrawmempool()

        self.log.info("A spend is known by its inputs and outputs, as a scriptSig of another input changes its id")
        self.funder.sendtoaddress(wallet.getnewaddress(address_type="legacy"), 1)
        coin, = self.fund_lock(wallet)
        legacy, = [{"txid": utxo["txid"], "vout": utxo["vout"]} for utxo in wallet.listunspent() if utxo["desc"].startswith("pkh(")]
        sent = wallet.sendall(recipients=[dest], inputs=[{"txid": coin[0], "vout": coin[1]}, legacy])
        assert sent["complete"] and sent["txid"] in node.getrawmempool()
        assert_equal(wallet.getpqsbinfo()["signed"], [])
        self.generate(node, 1)

        self.log.info("A lock does not sign with an input that needs another locktime than its search chooses")
        tprv = wallet.gethdkeys(private=True)[0]["xprv"]
        assert_equal(wallet.importdescriptors([{"desc": descsum_create(f"wsh(and_v(v:pk({tprv}/0h/0),after(10)))"), "timestamp": "now"}])[0]["success"], True)
        timelocked, = [desc["desc"] for desc in wallet.listdescriptors()["descriptors"] if "after(10)" in desc["desc"]]
        self.funder.sendtoaddress(wallet.deriveaddresses(timelocked)[0], 1)
        self.generate(node, 1)
        timelocked_coin, = [{"txid": utxo["txid"], "vout": utxo["vout"]} for utxo in wallet.listunspent() if "after(10)" in utxo["desc"]]
        assert_raises_rpc_error(-4, "The wallet cannot sign the other inputs", wallet.send, outputs={dest: 1.5}, options={"inputs": [other_lock, timelocked_coin]})
        assert wallet.send(outputs={dest: 0.5}, options={"inputs": [timelocked_coin]})["complete"]
        assert spend_lock(wallet, other_coin, [dest])["txid"] in node.getrawmempool()
        self.generate(node, 1)

        self.log.info("A wallet without private keys prepares a PSBT for the wallet that signs")
        coin, = self.fund_lock(wallet)
        node.createwallet("watch", disable_private_keys=True)
        watch = node.get_wallet_rpc("watch")
        lock_descriptor = wallet.getaddressinfo(node.gettxout(*coin)["scriptPubKey"]["address"])["parent_desc"]
        assert_equal(watch.importdescriptors([{"desc": lock_descriptor, "timestamp": 0}])[0]["success"], True)
        prepared = watch.send(outputs={dest: 1}, options={"inputs": [{"txid": coin[0], "vout": coin[1]}], "subtract_fee_from_outputs": [0]})
        assert not prepared["complete"]
        assert not watch.walletprocesspsbt(prepared["psbt"])["complete"]
        processed = wallet.walletprocesspsbt(prepared["psbt"])
        assert processed["complete"]
        self.check_nonce(node.decoderawtransaction(processed["hex"]))
        node.sendrawtransaction(processed["hex"])
        self.generate(node, 1)
        self.log.info("A search for a signature reports its progress and can be stopped")
        for level, sig_len in [(80, 56), (88, 55), (96, 54)]:
            address = wallet.createpqsbaddress(level=level)["address"]
            descriptor = wallet.getaddressinfo(address)["parent_desc"]
            assert descriptor.startswith(f"wsh(pqsb({sig_len},")
            assert_equal(len(descriptor.split(",")[1]), 40 * 113)
        self.funder.sendtoaddress(address, 1)
        self.generate(node, 1)
        coin, = [(utxo["txid"], utxo["vout"]) for utxo in wallet.listunspent(addresses=[address])]
        assert_equal(wallet.getpqsbinfo(), {"signing": [], "signed": []})
        other_connection = node.create_new_rpc_connection(client_timeout=600)
        other_connection = other_connection("-rpcwallet=pqsb") if node.use_cli else other_connection / "wallet/pqsb"
        with ThreadPoolExecutor(max_workers=1) as executor:
            search = executor.submit(assert_raises_rpc_error, -4, "Signing was interrupted", spend_lock, other_connection, coin, [dest], threads=1)
            self.wait_until(lambda: wallet.getpqsbinfo()["signing"] and wallet.getpqsbinfo()["signing"][0]["nonces"] > 0)
            info, = wallet.getpqsbinfo()["signing"]
            assert_equal((info["txid"], info["vout"], info["level"]), (*coin, 96))
            assert_raises_rpc_error(-4, "The key of this PQSB lock is signing another transaction", spend_lock, wallet, coin, [dest])
            with node.assert_debug_log([f"The search for the signature of PQSB input {coin[0]}:{coin[1]} was interrupted after"]):
                assert_equal(wallet.abortpqsb(), {"aborted": 1})
                search.result()
        assert_equal(wallet.getpqsbinfo()["signing"], [])
        assert_equal(wallet.listlockunspent(), [])
        assert_equal(wallet.abortpqsb(), {"aborted": 0})
        # Unloading the wallet stops a search as well.
        with ThreadPoolExecutor(max_workers=1) as executor:
            search = executor.submit(assert_raises_rpc_error, -4, "Signing was interrupted", spend_lock, other_connection, coin, [dest], threads=1)
            self.wait_until(lambda: wallet.getpqsbinfo()["signing"])
            wallet.unloadwallet()
            search.result()
        node.loadwallet("pqsb")
        assert_equal(wallet.listlockunspent(), [])

        self.log.info("A backup has the locks that are created after it")
        backup = self.nodes[0].datadir_path / "pqsb.bak"
        wallet.backupwallet(backup)
        wallet.createpqsbaddress(level=LEVEL)
        coins = [coin for _ in range(2) for coin in self.fund_lock(wallet)]
        node.restorewallet("restored", backup)
        restored = node.get_wallet_rpc("restored")
        restored_coins = [(utxo["txid"], utxo["vout"]) for utxo in restored.listunspent()]
        assert all(coin in restored_coins for coin in coins)
        # The restored wallet knows from the payments that three locks were handed out, of which the first was not paid.
        assert_equal(restored.createpqsbaddress(level=LEVEL), wallet.createpqsbaddress(level=LEVEL))
        assert spend_lock(restored, coins[0], [dest])["txid"] in node.getrawmempool()
        self.generate(node, 1)

        self.log.info("A restored backup finds the locks that it does not have through the ones that it finds paid")
        # The backup has the locks up to the one that is paid first here. Four of them were handed out above.
        for _ in range(LOOKAHEAD - 5):
            wallet.createpqsbaddress(level=LEVEL)
        self.fund_lock(wallet)
        # The next payment is to a lock that the backup does not have.
        for _ in range(LOOKAHEAD // 2):
            wallet.createpqsbaddress(level=LEVEL)
        late_coin, = self.fund_lock(wallet)
        node.restorewallet("restored_late", backup)
        restored_late = node.get_wallet_rpc("restored_late")
        assert late_coin not in [(utxo["txid"], utxo["vout"]) for utxo in restored_late.listunspent()]
        assert_equal(restored_late.createpqsbaddress(level=LEVEL), wallet.createpqsbaddress(level=LEVEL))
        assert late_coin in [(utxo["txid"], utxo["vout"]) for utxo in restored_late.listunspent()]

        self.log.info("A restored backup finds the first locks of a level that it did not hand out any of")
        level_locks = [wallet.createpqsbaddress(level=64)["address"] for _ in range(2)]
        for address in level_locks:
            self.funder.sendtoaddress(address, 1)
        self.generate(node, 1)
        utxo, = wallet.listunspent(addresses=level_locks[:1])
        spend_lock(wallet, (utxo["txid"], utxo["vout"]), [dest])
        self.generate(node, 1)
        node.restorewallet("restored_level", backup)
        restored_level = node.get_wallet_rpc("restored_level")
        assert_equal(restored_level.createpqsbaddress(level=64), wallet.createpqsbaddress(level=64))
        # It knows that the key of the first lock has signed.
        self.funder.sendtoaddress(level_locks[0], 1)
        self.generate(node, 1)
        utxo, = restored_level.listunspent(addresses=level_locks[:1])
        assert_equal(utxo["reused"], True)
        assert_raises_rpc_error(-4, "The key of this PQSB lock has signed transaction", spend_lock, restored_level, (utxo["txid"], utxo["vout"]), [dest])

        self.log.info("A backup from after a change of the HD key finds the locks of the new key")
        node.createwallet("rekeyed")
        rekeyed = node.get_wallet_rpc("rekeyed")
        rekeyed.createpqsbaddress(level=LEVEL)
        # A wallet gets a new HD key when it is encrypted. The backup has no locks of that key.
        rekeyed.encryptwallet("passphrase")
        rekeyed_backup = self.nodes[0].datadir_path / "rekeyed.bak"
        rekeyed.backupwallet(rekeyed_backup)
        with WalletUnlock(rekeyed, "passphrase"):
            key_locks = [rekeyed.createpqsbaddress(level=LEVEL)["address"] for _ in range(2)]
            for address in key_locks:
                self.funder.sendtoaddress(address, 1)
            self.generate(node, 1)
            utxo, = rekeyed.listunspent(addresses=key_locks[:1])
            spend_lock(rekeyed, (utxo["txid"], utxo["vout"]), [dest])
            self.generate(node, 1)
            node.restorewallet("rekeyed_restored", rekeyed_backup)
            rekeyed_restored = node.get_wallet_rpc("rekeyed_restored")
            with WalletUnlock(rekeyed_restored, "passphrase"):
                # The call rescans from the time of the key before it hands out the first lock of that key.
                assert_equal(rekeyed_restored.createpqsbaddress(level=LEVEL), rekeyed.createpqsbaddress(level=LEVEL))
                self.funder.sendtoaddress(key_locks[0], 1)
                self.generate(node, 1)
                utxo, = rekeyed_restored.listunspent(addresses=key_locks[:1])
                assert_raises_rpc_error(-4, "The key of this PQSB lock has signed transaction", spend_lock, rekeyed_restored, (utxo["txid"], utxo["vout"]), [dest])

        self.log.info("A wallet with two active HD keys has none that its locks derive from")
        node.createwallet("two_keys")
        two_keys = node.get_wallet_rpc("two_keys")
        two_keys.createwalletdescriptor(type="bech32", hdkey=two_keys.addhdkey()["xpub"])
        assert_raises_rpc_error(-4, "needs to have exactly one active HD key with its private key", two_keys.createpqsbaddress)

        self.log.info("A lock needs the secrets of its wallet, which its descriptor does not have")
        commitments = wallet.getaddressinfo(node.gettxout(*coins[1])["scriptPubKey"]["address"])["parent_desc"].split(",")[1]
        descriptor, = [desc["desc"] for desc in wallet.listdescriptors(private=True)["descriptors"] if commitments in desc["desc"]]
        node.createwallet("other")
        other = node.get_wallet_rpc("other")
        assert_equal(other.importdescriptors([{"desc": descriptor, "timestamp": 0}])[0]["success"], True)
        assert_raises_rpc_error(-4, "The PQSB lock does not derive from secrets of this wallet", spend_lock, other, coins[1], [dest])
        # Neither does a lock with the same keys and other parameters.
        weaker = descsum_create(descriptor.split("#")[0].replace("wsh(pqsb(59,", "wsh(pqsb(58,"))
        assert_equal(wallet.importdescriptors([{"desc": weaker, "timestamp": "now"}])[0]["success"], True)
        self.funder.sendtoaddress(wallet.deriveaddresses(weaker)[0], 1)
        self.generate(node, 1)
        weak_coin, = [(utxo["txid"], utxo["vout"]) for utxo in wallet.listunspent(addresses=wallet.deriveaddresses(weaker))]
        assert_raises_rpc_error(-4, "The PQSB lock does not derive from secrets of this wallet", spend_lock, wallet, weak_coin, [dest])
        # A descriptor can claim any origin. The wallet only counts the locks that it derives.
        last = descsum_create(re.sub(r"/\d+h\]", "/2147483647h]", descriptor.split("#")[0]))
        assert_equal(wallet.importdescriptors([{"desc": last, "timestamp": "now"}])[0]["success"], True)
        assert wallet.createpqsbaddress(level=LEVEL)["address"]
        wallet.unloadwallet()
        node.loadwallet("pqsb")
        assert spend_lock(wallet, coins[1], [dest])["txid"] in node.getrawmempool()
        node.createwallet("blank", blank=True)
        assert_raises_rpc_error(-4, "PQSB locks derive from the HD key of the wallet", node.get_wallet_rpc("blank").createpqsbaddress)

        self.log.info("An encrypted wallet has to be unlocked")
        node.createwallet(wallet_name="encrypted", passphrase="passphrase")
        encrypted = node.get_wallet_rpc("encrypted")
        assert_raises_rpc_error(-13, "Please enter the wallet passphrase", encrypted.createpqsbaddress)
        with WalletUnlock(encrypted, "passphrase"):
            coin, = self.fund_lock(encrypted)
        assert_raises_rpc_error(-13, "Please enter the wallet passphrase", spend_lock, encrypted, coin, [dest])
        with WalletUnlock(encrypted, "passphrase"):
            assert spend_lock(encrypted, coin, [dest])["txid"] in node.getrawmempool()
            # Locking the wallet stops a search, which has secrets of the wallet.
            address = encrypted.createpqsbaddress(level=96)["address"]
            self.funder.sendtoaddress(address, 1)
            self.generate(node, 1)
            coin, = [(utxo["txid"], utxo["vout"]) for utxo in encrypted.listunspent(addresses=[address])]
            other_connection = node.create_new_rpc_connection(client_timeout=600)
            other_connection = other_connection("-rpcwallet=encrypted") if node.use_cli else other_connection / "wallet/encrypted"
            with ThreadPoolExecutor(max_workers=1) as executor:
                search = executor.submit(assert_raises_rpc_error, -4, "Signing was interrupted, the wallet was locked", spend_lock, other_connection, coin, [dest], threads=1)
                self.wait_until(lambda: encrypted.getpqsbinfo()["signing"])
                encrypted.walletlock()
                search.result()
        assert_equal(encrypted.getpqsbinfo()["signing"], [])
        # The file of the wallet only has the secret of its locks in encrypted form.
        data = self.wallet_file(encrypted)
        assert b"\x09pqsbcroot" in data and b"\x08pqsbroot" not in data
        # A wallet that is encrypted later encrypts the secret, and its locks sign as before.
        node.createwallet("encrypted_later")
        encrypted_later = node.get_wallet_rpc("encrypted_later")
        coin, = self.fund_lock(encrypted_later)
        data = self.wallet_file(encrypted_later)
        assert b"\x09pqsbcroot" not in data
        # The file has the key of the record in its table and in its index. In the table the types of the key and
        # of the value come before it and the value after it, which is the length of the secret and its 32 bytes.
        record = b"\x03\x1e\x4e\x08pqsbroot\x20"
        secret = data[data.index(record) + len(record):][:32]
        assert_equal(len(secret), 32)
        encrypted_later.encryptwallet("passphrase")
        data = self.wallet_file(encrypted_later)
        assert b"\x09pqsbcroot" in data and b"\x08pqsbroot" not in data and secret not in data
        assert_raises_rpc_error(-13, "Please enter the wallet passphrase", spend_lock, encrypted_later, coin, [dest])
        with WalletUnlock(encrypted_later, "passphrase"):
            assert spend_lock(encrypted_later, coin, [dest])["txid"] in node.getrawmempool()
            assert encrypted_later.createpqsbaddress(level=LEVEL)["address"]

        self.log.info("A spend that was abandoned is still the one signature of its lock")
        self.funder.sendtoaddress(wallet.getnewaddress(address_type="legacy"), 1)
        with_legacy = [{"txid": txid, "vout": vout} for txid, vout in self.fund_lock(wallet)]
        with_legacy += [{"txid": utxo["txid"], "vout": utxo["vout"]} for utxo in wallet.listunspent() if utxo["desc"].startswith("pkh(")]
        coin, = self.fund_lock(wallet)
        self.restart_node(0, extra_args=self.extra_args[0] + ["-walletbroadcast=0"])
        node.loadwallet("pqsb")
        wallet = node.get_wallet_rpc("pqsb")
        abandoned = spend_lock(wallet, coin, [dest], fee_rate=FEE_RATE)["txid"]
        wallet.abandontransaction(abandoned)
        assert coin in [(utxo["txid"], utxo["vout"]) for utxo in wallet.listunspent()]
        assert_raises_rpc_error(-4, f"The key of this PQSB lock has signed transaction {abandoned}", spend_lock, wallet, coin, [dest], fee_rate=2 * FEE_RATE)
        # Reuse does not replace it either, as it may still confirm.
        assert_raises_rpc_error(-4, f"Transaction {abandoned}, which the key of this PQSB lock has signed, has fewer than 6 confirmations", spend_lock, wallet, coin, [dest], fee_rate=2 * FEE_RATE, allow_key_reuse=True)
        # The same transaction is for the user to send again.
        assert_raises_rpc_error(-4, f"The wallet has transaction {abandoned}", spend_lock, wallet, coin, [dest], fee_rate=FEE_RATE)
        node.sendrawtransaction(wallet.gettransaction(abandoned)["hex"])
        node.syncwithvalidationinterfacequeue()
        assert coin not in [(utxo["txid"], utxo["vout"]) for utxo in wallet.listunspent()]
        # The wallet also knows the transaction if a scriptSig changed its id after the lock had signed.
        abandoned = wallet.sendall(recipients=[dest], inputs=with_legacy, fee_rate=FEE_RATE)["txid"]
        wallet.abandontransaction(abandoned)
        assert_raises_rpc_error(-4, f"The wallet has transaction {abandoned}", wallet.sendall, recipients=[dest], inputs=with_legacy, fee_rate=FEE_RATE)

        self.log.info("A wallet with locks hands out none while the node is syncing, as it may not know of their payments")
        self.restart_node(0, extra_args=self.extra_args[0] + [f"-mocktime={int(time.time()) + 2 * 24 * 60 * 60}"])
        node.loadwallet("pqsb")
        wallet = node.get_wallet_rpc("pqsb")
        assert node.getblockchaininfo()["initialblockdownload"]
        assert_raises_rpc_error(-4, "The wallet does not know which of its PQSB locks are paid while the node is syncing", wallet.createpqsbaddress, level=LEVEL)
        node.createwallet("first")
        assert node.get_wallet_rpc("first").createpqsbaddress(level=LEVEL)["address"]
        self.generate(node, 1)
        assert wallet.createpqsbaddress(level=LEVEL)["address"]

if __name__ == '__main__':
    WalletPQSBTest(__file__).main()
