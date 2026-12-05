#!/usr/bin/env python3
# Copyright (c) The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Test creating and spending PQSB locks with the wallet."""

from concurrent.futures import ThreadPoolExecutor
from decimal import Decimal
import re

from test_framework.descriptors import descsum_create
from test_framework.messages import COIN
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import (
    assert_equal,
    assert_greater_than_or_equal,
    assert_raises_rpc_error,
)
from test_framework.wallet_util import WalletUnlock

# The weakest lock, which takes a few hundred nonces to sign.
LEVEL = 56
# Number of locks that a wallet has beyond those that it handed out.
LOOKAHEAD = 20
FEE_RATE = 10


def spend_lock(wallet, coin, recipients, **kwargs):
    """Spend one output of a lock."""
    return wallet.spendpqsb([{"txid": coin[0], "vout": coin[1]}], recipients, **kwargs)[0]


class WalletPQSBTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 1
        # The spends have to be standard.
        self.extra_args = [["-acceptnonstdtxn=0"]]

    def skip_test_if_missing_module(self):
        self.skip_if_no_wallet()

    def fund_lock(self, wallet, amounts=(1,)):
        address = wallet.createpqsbaddress(level=LEVEL)["address"]
        for amount in amounts:
            self.funder.sendtoaddress(address, amount)
        self.generate(self.nodes[0], 1)
        return [(utxo["txid"], utxo["vout"]) for utxo in wallet.listunspent(addresses=[address])]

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
        assert info["parent_desc"].startswith("wsh(pqsb(9,4,59,")
        assert_equal(info["labels"], ["lock"])
        self.funder.sendtoaddress(address, 1)
        self.generate(node, 1)
        utxo = wallet.listunspent()[0]
        assert_equal(utxo["address"], address)
        assert_equal(wallet.getbalance(), 1)

        self.log.info("The lock is only spent on request")
        assert_raises_rpc_error(-6, "Insufficient funds", wallet.sendtoaddress, dest, 0.5)
        assert_raises_rpc_error(-6, "Total value of UTXO pool too low", wallet.sendall, [dest])

        self.log.info("Spend the lock to an address and to a new lock for the rest")
        change = wallet.createpqsbaddress(level=LEVEL)["address"]
        spend_args = [utxo["txid"], utxo["vout"]]
        for recipients in [[{dest: 0.25}], [dest, change]]:
            assert_raises_rpc_error(-8, "Must provide exactly one address without a specified amount", spend_lock, wallet, spend_args, recipients)
        for threads in [0, 100_000]:
            assert_raises_rpc_error(-8, "Invalid number of threads", spend_lock, wallet, spend_args, [dest], threads=threads)
        assert_raises_rpc_error(-6, "Insufficient funds for fees", spend_lock, wallet, spend_args, [{dest: 1}, change])
        assert_raises_rpc_error(-6, "below dust threshold", spend_lock, wallet, spend_args, [{dest: 0.000001}, change])
        funder_utxo = self.funder.listunspent()[0]
        assert_raises_rpc_error(-8, "does not belong to a PQSB lock", spend_lock, self.funder, (funder_utxo["txid"], funder_utxo["vout"]), [dest])

        spend = spend_lock(wallet, spend_args, [{dest: 0.25}, change], fee_rate=FEE_RATE, threads=2)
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
        spends = wallet.spendpqsb(inputs, [dest])
        assert_equal([node.getrawtransaction(spend["txid"], True)["vin"][0]["txid"] for spend in spends], [coin[0] for coin in coins])
        self.generate(node, 1)

        self.log.info("A lock signs for a confirmed output only")
        address = wallet.createpqsbaddress(level=LEVEL)["address"]
        unconfirmed = {"txid": self.funder.sendtoaddress(address, 1), "vout": 0}
        unconfirmed["vout"] = [out["n"] for out in node.getrawtransaction(unconfirmed["txid"], True)["vout"] if out["scriptPubKey"].get("address") == address][0]
        assert_raises_rpc_error(-8, "is not a confirmed and spendable output of this wallet", wallet.spendpqsb, [unconfirmed], [dest])
        assert_raises_rpc_error(-4, "The output of a PQSB lock has to be confirmed before its key signs", wallet.sendall, recipients=[dest], inputs=[unconfirmed])
        self.generate(node, 1)
        assert wallet.spendpqsb([unconfirmed], [dest])[0]["txid"] in node.getrawmempool()

        self.log.info("The key of a lock signs one transaction")
        first, second = self.fund_lock(wallet, amounts=(1, 2))
        signed = spend_lock(wallet, first, [dest])["txid"]
        assert_raises_rpc_error(-4, f"The key of this PQSB lock has signed transaction {signed}", spend_lock, wallet, second, [dest])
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
        assert_raises_rpc_error(-8, "The signature of a PQSB input chooses the locktime", wallet.send, outputs={dest: 1.5}, options={"inputs": coins[1:2], "add_inputs": True, "locktime": 1})
        sent = wallet.send(outputs={dest: 1.5}, options={"inputs": coins[1:2], "add_inputs": True})
        assert sent["complete"] and sent["txid"] in node.getrawmempool()
        decoded = wallet.gettransaction(txid=sent["txid"], verbose=True)["decoded"]
        assert_equal(len(decoded["vin"]), 2)
        assert_equal(wallet.listlockunspent(), [])
        self.check_nonce(decoded)
        assert_equal(wallet.listunspent(addresses=[node.gettxout(coins[2]["txid"], coins[2]["vout"])["scriptPubKey"]["address"]])[0]["solvable"], True)
        self.generate(node, 1)

        self.log.info("A signature leaves the wallet in a PSBT and is given again for the same transaction only")
        coin, = self.fund_lock(wallet)
        signed = wallet.sendall(recipients=[dest], inputs=[{"txid": coin[0], "vout": coin[1]}], psbt=True)
        assert signed["complete"] and signed["txid"] not in node.getrawmempool()
        assert_equal([tx["txid"] for tx in wallet.getpqsbinfo()["signed"]], [signed["txid"]])
        assert_equal(wallet.sendall(recipients=[dest], inputs=[{"txid": coin[0], "vout": coin[1]}], psbt=True)["hex"], signed["hex"])
        assert_raises_rpc_error(-4, f"The key of this PQSB lock has signed transaction {signed['txid']}", spend_lock, wallet, coin, [dest], fee_rate=FEE_RATE)
        wallet.unloadwallet()
        node.loadwallet("pqsb")
        assert_raises_rpc_error(-4, f"The key of this PQSB lock has signed transaction {signed['txid']}", spend_lock, wallet, coin, [dest], fee_rate=FEE_RATE)
        assert_equal(node.sendrawtransaction(signed["hex"]), signed["txid"])
        node.syncwithvalidationinterfacequeue()
        assert_equal(wallet.getpqsbinfo()["signed"], [])
        self.check_nonce(node.decoderawtransaction(signed["hex"]))

        self.log.info("The lock signs first in a PSBT, and only if the wallet can sign the other inputs")
        coin, = self.fund_lock(wallet)
        other = self.funder.listunspent()[0]
        psbt = node.createpsbt(inputs=[{"txid": other["txid"], "vout": other["vout"]}, {"txid": coin[0], "vout": coin[1]}], outputs=[{dest: other["amount"] + Decimal("0.999")}])
        assert_raises_rpc_error(-4, "The wallet cannot sign the other inputs", wallet.walletprocesspsbt, psbt)
        too_much = node.createpsbt(inputs=[{"txid": coin[0], "vout": coin[1]}], outputs=[{dest: 2}])
        assert_raises_rpc_error(-4, "The outputs of the transaction are larger than its inputs", wallet.walletprocesspsbt, too_much)
        early = self.funder.walletprocesspsbt(psbt=psbt, finalize=False)["psbt"]
        assert_raises_rpc_error(-4, "The PQSB input has to be signed before the other inputs", wallet.walletprocesspsbt, early)
        psbt = wallet.walletcreatefundedpsbt(inputs=[{"txid": coin[0], "vout": coin[1]}], outputs=[{dest: 1.2}], options={"add_inputs": True})["psbt"]
        assert_equal(len(node.decodepsbt(psbt)["inputs"]), 2)
        processed = wallet.walletprocesspsbt(psbt)
        assert processed["complete"]
        self.check_nonce(node.decoderawtransaction(processed["hex"]))
        node.sendrawtransaction(processed["hex"])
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
        address = wallet.createpqsbaddress(level=88)["address"]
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
            assert_equal((info["txid"], info["vout"]), coin)
            assert_raises_rpc_error(-4, "The key of this PQSB lock is signing another transaction", spend_lock, wallet, coin, [dest])
            assert_equal(wallet.abortpqsb(), {"aborted": 1})
            search.result()
        assert_equal(wallet.getpqsbinfo()["signing"], [])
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

        self.log.info("A restored backup asks for a rescan when all locks that it knew were paid")
        # The backup has the locks up to the one that is paid here. Four of them were handed out above.
        for _ in range(LOOKAHEAD - 5):
            wallet.createpqsbaddress(level=LEVEL)
        self.fund_lock(wallet)
        node.restorewallet("restored_late", backup)
        restored_late = node.get_wallet_rpc("restored_late")
        assert_raises_rpc_error(-4, "Rescan the blockchain and call again", restored_late.createpqsbaddress, level=LEVEL)
        restored_late.rescanblockchain()
        assert_equal(restored_late.createpqsbaddress(level=LEVEL), wallet.createpqsbaddress(level=LEVEL))

        self.log.info("A lock needs the HD key of its wallet")
        commitments = wallet.getaddressinfo(node.gettxout(*coins[1])["scriptPubKey"]["address"])["parent_desc"].split(",")[3]
        descriptor, = [desc["desc"] for desc in wallet.listdescriptors(private=True)["descriptors"] if commitments in desc["desc"]]
        node.createwallet("other")
        other = node.get_wallet_rpc("other")
        assert_equal(other.importdescriptors([{"desc": descriptor, "timestamp": 0}])[0]["success"], True)
        assert_raises_rpc_error(-4, "The PQSB lock does not derive from an HD key of this wallet", spend_lock, other, coins[1], [dest])
        # Neither does a lock with the same keys and other parameters.
        weaker = descsum_create(descriptor.split("#")[0].replace("wsh(pqsb(9,4,59,", "wsh(pqsb(9,4,58,"))
        assert_equal(wallet.importdescriptors([{"desc": weaker, "timestamp": "now"}])[0]["success"], True)
        self.funder.sendtoaddress(wallet.deriveaddresses(weaker)[0], 1)
        self.generate(node, 1)
        weak_coin, = [(utxo["txid"], utxo["vout"]) for utxo in wallet.listunspent() if "wsh(pqsb(9,4,58," in utxo["desc"]]
        assert_raises_rpc_error(-4, "The PQSB lock does not derive from an HD key of this wallet", spend_lock, wallet, weak_coin, [dest])
        # A descriptor can claim any origin. The wallet only counts the locks that it derives.
        last = descsum_create(re.sub(r"/\d+h\]", "/2147483647h]", descriptor.split("#")[0]))
        assert_equal(wallet.importdescriptors([{"desc": last, "timestamp": "now"}])[0]["success"], True)
        assert wallet.createpqsbaddress(level=LEVEL)["address"]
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
        self.log.info("A wallet with locks does not show the xpub of its HD key, from which a quantum computer gets their secrets")
        xpub = wallet.gethdkeys(private=True)[0]["xpub"]
        assert_raises_rpc_error(-4, "It is only shown with the private keys", wallet.gethdkeys)
        assert_raises_rpc_error(-4, "It is only shown with the private keys", wallet.derivehdkey, "m/1347507010h/1h")
        assert wallet.derivehdkey("m/84h/1h/0h")["xpub"] != xpub
        assert xpub not in str(wallet.listdescriptors())
        assert xpub not in str(wallet.getaddressinfo(wallet.getnewaddress()))
        # A descriptor that only holds an HD key would show its xpub.
        wallet.addhdkey()
        assert_raises_rpc_error(-4, "It is only listed with the private keys", wallet.listdescriptors)
        assert wallet.listdescriptors(private=True)["descriptors"]
        # A lock that was imported counts as well.
        assert_raises_rpc_error(-4, "It is only shown with the private keys", other.gethdkeys)
        # A wallet without locks shows it.
        assert self.funder.gethdkeys()[0]["xpub"].startswith("tpub")

if __name__ == '__main__':
    WalletPQSBTest(__file__).main()
