#!/usr/bin/env python3
# Copyright (c) 2014-present The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Test the rawtransaction RPCs.

Test the following RPCs:
   - getrawtransaction
   - createrawtransaction
   - signrawtransactionwithwallet
   - sendrawtransaction
   - decoderawtransaction
"""

from collections import OrderedDict
from decimal import Decimal
from itertools import product

from test_framework.address import (
    address_to_scriptpubkey,
    create_deterministic_address_bcrt1_p2tr_op_true,
)
from test_framework.descriptors import descsum_create

from test_framework.messages import (
    MAX_BIP125_RBF_SEQUENCE,
    COIN,
    TX_MAX_STANDARD_VERSION,
    TX_MIN_STANDARD_VERSION,
    COutPoint,
    CTransaction,
    CTxIn,
    CTxInWitness,
    CTxOut,
    tx_from_hex,
)
from test_framework.script import (
    CScript,
    OP_FALSE,
    OP_INVALIDOPCODE,
    OP_RETURN,
    OP_TRUE,
)
from test_framework.script_util import (
    script_to_p2sh_script,
    script_to_p2wsh_script,
)
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import (
    assert_equal,
    assert_greater_than,
    assert_raises_rpc_error,
)
from test_framework.wallet import (
    getnewdestination,
    MiniWallet,
)
from test_framework.wallet_util import generate_keypair, get_generate_key

TXID = "1d1d4e24ed99057e84c3f80fd8fbec79ed9e1acee37da269356ecea000000000"


class multidict(dict):
    """Dictionary that allows duplicate keys.

    Constructed with a list of (key, value) tuples. When dumped by the json module,
    will output invalid json with repeated keys, eg:
    >>> json.dumps(multidict([(1,2),(1,2)])
    '{"1": 2, "1": 2}'

    Used to test calls to rpc methods with repeated keys in the json object."""

    def __init__(self, x):
        dict.__init__(self, x)
        self.x = x

    def items(self):
        return self.x


class RawTransactionsTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 3
        self.extra_args = [
            ["-txindex"],
            [],
            ["-fastprune", "-prune=1"],
        ]
        self.noban_tx_relay = True  # faster tx relay
        self.supports_cli = False

    def setup_network(self):
        super().setup_network()
        self.connect_nodes(0, 2)

    def run_test(self):
        self.wallet = MiniWallet(self.nodes[0])

        self.test_getrawtransaction_block_data_errors()
        self.getrawtransaction_tests()
        self.createrawtransaction_tests()
        self.sendrawtransaction_tests()
        self.sendrawtransaction_testmempoolaccept_tests()
        self.decoderawtransaction_tests()
        self.transaction_version_number_tests()
        self.getrawtransaction_verbosity_tests()
        self.test_empty_redeem_and_witness_scripts()

    def test_getrawtransaction_block_data_errors(self):
        node = self.nodes[0]
        self.log.info("Test getrawtransaction with a header-only block")
        block = self.generateblock(node, output="raw(55)", transactions=[], submit=False)
        node.submitheader(block["hex"][:160])

        assert_raises_rpc_error(-1, "Block not available (not fully downloaded)", node.getrawtransaction, txid="a" * 64, blockhash=block["hash"])

        self.log.info("Test getrawtransaction when block data cannot be read")
        blk_dat = node.blocks_path / "blk00000.dat"
        blk_dat_moved = node.blocks_path / "blk00000.dat.moved"
        blk_dat.rename(blk_dat_moved)
        assert_raises_rpc_error(-1, "I/O error reading block data", node.getrawtransaction, txid="a" * 64, blockhash=node.getblockhash(1))
        blk_dat_moved.rename(blk_dat)


    def getrawtransaction_tests(self):
        tx = self.wallet.send_self_transfer(from_node=self.nodes[0])
        self.generate(self.nodes[0], 1)
        txId = tx['txid']
        err_msg = (
            "No such mempool transaction. Use -txindex or provide a block hash to enable"
            " blockchain transaction queries. Use gettransaction for wallet transactions."
        )

        for node, txindex_enabled in [(self.nodes[0], True), (self.nodes[2], False)]:
            self.log.info(f"Test getrawtransaction {'with' if txindex_enabled else 'without'} -txindex")

            if txindex_enabled:
                # With -txindex.
                # 1. valid parameters - only supply txid
                assert_equal(node.getrawtransaction(txId), tx['hex'])

                # 2. valid parameters - supply txid and 0 for non-verbose
                assert_equal(node.getrawtransaction(txId, 0), tx['hex'])

                # 3. valid parameters - supply txid and False for non-verbose
                assert_equal(node.getrawtransaction(txId, False), tx['hex'])

                # 4. valid parameters - supply txid and 1 for verbose.
                # We only check the "hex" field of the output so we don't need to update this test every time the output format changes.
                assert_equal(node.getrawtransaction(txId, 1)["hex"], tx['hex'])
                assert_equal(node.getrawtransaction(txId, 2)["hex"], tx['hex'])

                # 5. valid parameters - supply txid and True for non-verbose
                assert_equal(node.getrawtransaction(txId, True)["hex"], tx['hex'])
            else:
                # Without -txindex, expect to raise.
                for verbose in [None, 0, False, 1, True]:
                    assert_raises_rpc_error(-5, err_msg, node.getrawtransaction, txId, verbose)

            # 6. invalid parameters - supply txid and invalid boolean values (strings) for verbose
            for value in ["True", "False"]:
                assert_raises_rpc_error(-3, "not of expected type number", node.getrawtransaction, txid=txId, verbose=value)
                assert_raises_rpc_error(-3, "not of expected type number", node.getrawtransaction, txid=txId, verbosity=value)

            # 7. invalid parameters - supply txid and empty array
            assert_raises_rpc_error(-3, "not of expected type number", node.getrawtransaction, txId, [])

            # 8. invalid parameters - supply txid and empty dict
            assert_raises_rpc_error(-3, "not of expected type number", node.getrawtransaction, txId, {})

        # Make a tx by sending, then generate 2 blocks; block1 has the tx in it
        tx = self.wallet.send_self_transfer(from_node=self.nodes[2])['txid']
        block1, block2 = self.generate(self.nodes[2], 2)
        stale_coinbase = self.nodes[0].getblock(block1)['tx'][0]
        for node, txindex_enabled in [(self.nodes[0], True), (self.nodes[2], False)]:
            self.log.info(f"Test getrawtransaction {'with' if txindex_enabled else 'without'} -txindex, with blockhash")
            # We should be able to get the raw transaction by providing the correct block
            gottx = node.getrawtransaction(txid=tx, verbose=True, blockhash=block1)
            assert_equal(gottx['txid'], tx)
            assert_equal(gottx['in_active_chain'], True)
            if txindex_enabled:
                self.log.info("Test getrawtransaction with -txindex, without blockhash: 'in_active_chain' should be absent")
                for v in [1,2]:
                    gottx = node.getrawtransaction(txid=tx, verbosity=v)
                    assert_equal(gottx['txid'], tx)
                    assert 'in_active_chain' not in gottx
            else:
                self.log.info("Test getrawtransaction without -txindex, without blockhash: expect the call to raise")
                assert_raises_rpc_error(-5, err_msg, node.getrawtransaction, txid=tx, verbose=True)
            # We should not get the tx if we provide an unrelated block
            assert_raises_rpc_error(-5, "No such transaction found", node.getrawtransaction, txid=tx, blockhash=block2)
            # An invalid block hash should raise the correct errors
            assert_raises_rpc_error(-3, "JSON value of type bool is not of expected type string", node.getrawtransaction, txid=tx, blockhash=True)
            assert_raises_rpc_error(-8, "parameter 3 must be of length 64 (not 6, for 'foobar')", node.getrawtransaction, txid=tx, blockhash="foobar")
            assert_raises_rpc_error(-8, "parameter 3 must be of length 64 (not 8, for 'abcd1234')", node.getrawtransaction, txid=tx, blockhash="abcd1234")
            foo = "ZZZ0000000000000000000000000000000000000000000000000000000000000"
            assert_raises_rpc_error(-8, f"parameter 3 must be hexadecimal string (not '{foo}')", node.getrawtransaction, txid=tx, blockhash=foo)
            bar = "0000000000000000000000000000000000000000000000000000000000000000"
            assert_raises_rpc_error(-5, "Block hash not found", node.getrawtransaction, txid=tx, blockhash=bar)
            # Undo the blocks and verify that "in_active_chain" is false.
            node.invalidateblock(block1)
            gottx = node.getrawtransaction(txid=tx, verbose=True, blockhash=block1)
            assert_equal(gottx['in_active_chain'], False)
            self.log.info(f"Test getrawtransaction {'with' if txindex_enabled else 'without'} -txindex on a stale block, without blockhash")
            if txindex_enabled:
                gottx = node.getrawtransaction(txid=stale_coinbase, verbose=True)
                assert_equal({key: gottx[key] for key in gottx.keys() & {'blockhash', 'confirmations', 'time', 'blocktime'}}, {'blockhash': block1, 'confirmations': 0})
            else:
                assert_raises_rpc_error(-5, err_msg, node.getrawtransaction, txid=stale_coinbase, verbose=True)
            node.reconsiderblock(block1)
            assert_equal(node.getbestblockhash(), block2)

        self.log.info("Test getrawtransaction on genesis block coinbase returns an error")
        block = self.nodes[0].getblock(self.nodes[0].getblockhash(0))
        assert_raises_rpc_error(-5, "The genesis block coinbase is not considered an ordinary transaction", self.nodes[0].getrawtransaction, block['merkleroot'])

    def getrawtransaction_verbosity_tests(self):
        tx = self.wallet.send_self_transfer(from_node=self.nodes[1])['txid']
        [block1] = self.generate(self.nodes[1], 1)
        fields = [
            'blockhash',
            'blocktime',
            'confirmations',
            'hash',
            'hex',
            'in_active_chain',
            'locktime',
            'size',
            'time',
            'txid',
            'vin',
            'vout',
            'vsize',
            'weight',
        ]
        prevout_fields = [
            'generated',
            'height',
            'value',
            'scriptPubKey',
        ]
        script_pub_key_fields = [
            'address',
            'asm',
            'hex',
            'type',
        ]
        # node 0 & 2 with verbosity 1 & 2
        for (node, txindex_enabled), v in product([(self.nodes[0], True), (self.nodes[2], False)], [1, 2]):
            self.log.info(f"Test getrawtransaction_verbosity {v} {'with' if txindex_enabled else 'without'} -txindex, with blockhash")
            gottx = node.getrawtransaction(txid=tx, verbosity=v, blockhash=block1)
            missing_fields = set(fields).difference(gottx.keys())
            if missing_fields:
                raise AssertionError(f"fields {', '.join(missing_fields)} are not in transaction")

            assert len(gottx['vin']) > 0
            if v == 1:
                assert 'fee' not in gottx
                assert 'prevout' not in gottx['vin'][0]
            if v == 2:
                assert isinstance(gottx['fee'], Decimal)
                assert 'prevout' in gottx['vin'][0]
                prevout = gottx['vin'][0]['prevout']
                script_pub_key = prevout['scriptPubKey']

                missing_fields = set(prevout_fields).difference(prevout.keys())
                if missing_fields:
                    raise AssertionError(f"fields {', '.join(missing_fields)} are not in transaction")

                missing_fields = set(script_pub_key_fields).difference(script_pub_key.keys())
                if missing_fields:
                    raise AssertionError(f"fields {', '.join(missing_fields)} are not in transaction")

        # check verbosity 2 without blockhash but with txindex
        assert 'fee' in self.nodes[0].getrawtransaction(txid=tx, verbosity=2)
        # check that coinbase has no fee or does not throw any errors for verbosity 2
        coin_base = self.nodes[1].getblock(block1)['tx'][0]
        gottx = self.nodes[1].getrawtransaction(txid=coin_base, verbosity=2, blockhash=block1)
        assert 'fee' not in gottx

        # check that verbosity 2 for a mempool tx will fallback to verbosity 1
        # Do this with a pruned chain, as a regression test for https://github.com/bitcoin/bitcoin/pull/29003
        self.generate(self.nodes[2], 400)
        assert_greater_than(self.nodes[2].pruneblockchain(250), 0)
        mempool_tx = self.wallet.send_self_transfer(from_node=self.nodes[2])['txid']
        gottx = self.nodes[2].getrawtransaction(txid=mempool_tx, verbosity=2)
        assert 'fee' not in gottx
        # verbosity 2 fields that require undo data should also be absent after fallback
        assert 'prevout' not in gottx['vin'][0]
        assert 'redeemScript' not in gottx['vin'][0]
        assert 'witnessScript' not in gottx['vin'][0]

        self.log.info("Test that P2SH, P2WSH, and P2SH-P2WSH transactions show the redeem and witness scripts when verbosity is 2")
        node = self.nodes[0]
        # Generate three keypairs
        pub_keys, priv_keys = [], []
        for _ in range(3):
            privkey, pubkey = generate_keypair(wif=True)
            pub_keys.append(pubkey.hex())
            priv_keys.append(privkey)

        nsigs = 2
        # Construct the expected descriptor
        desc = 'multi({},{})'.format(nsigs, ','.join(pub_keys))
        p2sh_desc = descsum_create('sh({})'.format(desc))
        p2wsh_desc = descsum_create('wsh({})'.format(desc))
        p2sh_p2wsh_desc = descsum_create('sh(wsh({}))'.format(desc))

        p2sh_msig = node.createmultisig(nsigs, pub_keys, 'legacy')
        p2wsh_msig = node.createmultisig(nsigs, pub_keys, 'bech32')
        p2sh_p2wsh_msig = node.createmultisig(nsigs, pub_keys, 'p2sh-segwit')

        # Fund multisig addresses
        assert 'warnings' not in p2sh_msig
        p2sh_madd = p2sh_msig["address"]
        p2sh_mredeem = p2sh_msig["redeemScript"]
        assert_equal(p2sh_desc, p2sh_msig['descriptor'])

        assert 'warnings' not in p2wsh_msig
        p2wsh_madd = p2wsh_msig["address"]
        p2wsh_mredeem = p2wsh_msig["redeemScript"]
        assert_equal(p2wsh_desc, p2wsh_msig['descriptor'])

        assert 'warnings' not in p2sh_p2wsh_msig
        p2sh_p2wsh_madd = p2sh_p2wsh_msig["address"]
        assert_equal(p2sh_p2wsh_desc, p2sh_p2wsh_msig['descriptor'])

        p2sh_spk = address_to_scriptpubkey(p2sh_madd)
        p2wsh_spk = address_to_scriptpubkey(p2wsh_madd)
        p2sh_p2wsh_spk = address_to_scriptpubkey(p2sh_p2wsh_madd)
        p2sh_p2wsh_mredeem = p2wsh_spk.hex()
        p2sh_p2wsh_mwitness = p2sh_p2wsh_msig["redeemScript"]
        value = Decimal("0.00004000")
        p2sh_fund = self.wallet.send_to(from_node=node, scriptPubKey=p2sh_spk, amount=int(value * COIN))
        p2wsh_fund = self.wallet.send_to(from_node=node, scriptPubKey=p2wsh_spk, amount=int(value * COIN))
        p2sh_p2wsh_fund = self.wallet.send_to(from_node=node, scriptPubKey=p2sh_p2wsh_spk, amount=int(value * COIN))
        p2sh_prevtxs = [{"txid": p2sh_fund["txid"], "vout": p2sh_fund["sent_vout"], "scriptPubKey": p2sh_spk.hex(), "redeemScript": p2sh_mredeem, "amount": value}]
        p2wsh_prevtxs = [{"txid": p2wsh_fund["txid"], "vout": p2wsh_fund["sent_vout"], "scriptPubKey": p2wsh_spk.hex(), "witnessScript": p2wsh_mredeem, "amount": value}]
        p2sh_p2wsh_prevtxs = [{"txid": p2sh_p2wsh_fund["txid"], "vout": p2sh_p2wsh_fund["sent_vout"], "scriptPubKey": p2sh_p2wsh_spk.hex(), "redeemScript": p2sh_p2wsh_mredeem, "witnessScript": p2sh_p2wsh_mwitness, "amount": value}]
        self.generate(node, 1)

        outval = value - Decimal("0.00002000")
        out_addr = getnewdestination('bech32')[2]
        p2sh_rawtx = node.createrawtransaction([{"txid": p2sh_fund["txid"], "vout": p2sh_fund["sent_vout"]}], [{out_addr: outval}])
        p2wsh_rawtx = node.createrawtransaction([{"txid": p2wsh_fund["txid"], "vout": p2wsh_fund["sent_vout"]}], [{out_addr: outval}])
        p2sh_p2wsh_rawtx = node.createrawtransaction([{"txid": p2sh_p2wsh_fund["txid"], "vout": p2sh_p2wsh_fund["sent_vout"]}], [{out_addr: outval}])

        p2sh_rawtx = node.signrawtransactionwithkey(p2sh_rawtx, priv_keys, p2sh_prevtxs)['hex']
        p2wsh_rawtx = node.signrawtransactionwithkey(p2wsh_rawtx, priv_keys, p2wsh_prevtxs)['hex']
        p2sh_p2wsh_rawtx = node.signrawtransactionwithkey(p2sh_p2wsh_rawtx, priv_keys, p2sh_p2wsh_prevtxs)['hex']

        p2sh_txid = node.sendrawtransaction(p2sh_rawtx, 0)
        p2wsh_txid = node.sendrawtransaction(p2wsh_rawtx, 0)
        p2sh_p2wsh_txid = node.sendrawtransaction(p2sh_p2wsh_rawtx, 0)
        blk = self.generate(node, 1)[0]
        # Make sure the transactions are included in the block
        assert p2sh_txid in node.getblock(blk)["tx"]
        assert p2wsh_txid in node.getblock(blk)["tx"]
        assert p2sh_p2wsh_txid in node.getblock(blk)["tx"]

        # Check that getrawtransaction correctly shows the redeem script for P2SH
        res_p2sh_tx = node.getrawtransaction(txid=p2sh_txid, verbosity=2, blockhash=blk)
        assert_equal(res_p2sh_tx['vin'][0]['redeemScript'], {
            'asm': node.decodescript(p2sh_mredeem)['asm'],
            'hex': p2sh_mredeem,
        })
        assert 'witnessScript' not in res_p2sh_tx['vin'][0]

        # Check that getrawtransaction correctly shows the witness script for P2WSH
        res_p2wsh_tx = node.getrawtransaction(txid=p2wsh_txid, verbosity=2, blockhash=blk)
        assert_equal(res_p2wsh_tx['vin'][0]['witnessScript'], {
            'asm': node.decodescript(p2wsh_mredeem)['asm'],
            'hex': p2wsh_mredeem,
        })
        assert 'redeemScript' not in res_p2wsh_tx['vin'][0]

        # Check that getrawtransaction correctly shows both redeem and witness script for P2SH-P2WSH
        res_p2sh_p2wsh_tx = node.getrawtransaction(txid=p2sh_p2wsh_txid, verbosity=2, blockhash=blk)
        # The redeem script is the P2WSH program (OP_0 <32-byte hash>)
        assert_equal(res_p2sh_p2wsh_tx['vin'][0]['redeemScript'], {
            'asm': node.decodescript(p2wsh_spk.hex())['asm'],
            'hex': p2wsh_spk.hex(),
        })
        # The witness script is the actual multisig script
        assert_equal(res_p2sh_p2wsh_tx['vin'][0]['witnessScript'], {
            'asm': node.decodescript(p2sh_p2wsh_mwitness)['asm'],
            'hex': p2sh_p2wsh_mwitness,
        })

        # Check that redeemScript and witnessScript are absent for verbosity 1
        res_v1 = node.getrawtransaction(txid=p2sh_txid, verbosity=1, blockhash=blk)
        assert 'redeemScript' not in res_v1['vin'][0]
        assert 'witnessScript' not in res_v1['vin'][0]

        # Check that redeemScript and witnessScript are absent for P2TR script-path spends
        p2tr_addr, p2tr_info = create_deterministic_address_bcrt1_p2tr_op_true()
        p2tr_spk = address_to_scriptpubkey(p2tr_addr)
        p2tr_fund = self.wallet.send_to(from_node=node, scriptPubKey=p2tr_spk, amount=int(value * COIN))
        self.generate(node, 1)
        p2tr_rawtx = node.createrawtransaction(
            [{"txid": p2tr_fund["txid"], "vout": p2tr_fund["sent_vout"]}],
            [{out_addr: outval}],
        )
        p2tr_tx = tx_from_hex(p2tr_rawtx)
        # Spend via the OP_TRUE script path
        leaf = list(p2tr_info.leaves.values())[0]
        p2tr_tx.wit.vtxinwit.append(CTxInWitness())
        p2tr_tx.wit.vtxinwit[0].scriptWitness.stack = [
            leaf.script,
            bytes([leaf.version | p2tr_info.negflag]) + p2tr_info.internal_pubkey + leaf.merklebranch,
        ]
        p2tr_txid = node.sendrawtransaction(p2tr_tx.serialize().hex(), 0)
        p2tr_blk = self.generate(node, 1)[0]
        res_p2tr = node.getrawtransaction(txid=p2tr_txid, verbosity=2, blockhash=p2tr_blk)
        assert 'redeemScript' not in res_p2tr['vin'][0]
        assert 'witnessScript' not in res_p2tr['vin'][0]

        # Native P2WPKH: no redeem or witness script (nothing is pushed in the scriptSig
        # and the witness stack only holds a signature and a pubkey)
        key = get_generate_key()
        p2wpkh_spk = bytes.fromhex(key.p2wpkh_script)
        p2wpkh_fund = self.wallet.send_to(from_node=node, scriptPubKey=p2wpkh_spk, amount=int(value * COIN))
        self.generate(node, 1)
        p2wpkh_rawtx = node.createrawtransaction(
            [{"txid": p2wpkh_fund["txid"], "vout": p2wpkh_fund["sent_vout"]}],
            [{out_addr: outval}],
        )
        p2wpkh_prevtxs = [{"txid": p2wpkh_fund["txid"], "vout": p2wpkh_fund["sent_vout"],
                           "scriptPubKey": key.p2wpkh_script, "amount": value}]
        p2wpkh_rawtx = node.signrawtransactionwithkey(p2wpkh_rawtx, [key.privkey], p2wpkh_prevtxs)['hex']
        p2wpkh_txid = node.sendrawtransaction(p2wpkh_rawtx, 0)
        p2wpkh_blk = self.generate(node, 1)[0]
        res_p2wpkh = node.getrawtransaction(txid=p2wpkh_txid, verbosity=2, blockhash=p2wpkh_blk)
        assert 'redeemScript' not in res_p2wpkh['vin'][0]
        assert 'witnessScript' not in res_p2wpkh['vin'][0]

        # P2SH-P2WPKH: the redeem script is the P2WPKH witness program itself
        # (OP_0 <20-byte keyhash>), as per BIP 141, and no witness script exists for keyhash inputs
        p2sh_p2wpkh_spk = bytes.fromhex(key.p2sh_p2wpkh_script)
        p2sh_p2wpkh_fund = self.wallet.send_to(from_node=node, scriptPubKey=p2sh_p2wpkh_spk, amount=int(value * COIN))
        self.generate(node, 1)
        p2sh_p2wpkh_rawtx = node.createrawtransaction(
            [{"txid": p2sh_p2wpkh_fund["txid"], "vout": p2sh_p2wpkh_fund["sent_vout"]}],
            [{out_addr: outval}],
        )
        p2sh_p2wpkh_prevtxs = [{"txid": p2sh_p2wpkh_fund["txid"], "vout": p2sh_p2wpkh_fund["sent_vout"],
                                "scriptPubKey": key.p2sh_p2wpkh_script,
                                "redeemScript": key.p2sh_p2wpkh_redeem_script,
                                "amount": value}]
        p2sh_p2wpkh_rawtx = node.signrawtransactionwithkey(p2sh_p2wpkh_rawtx, [key.privkey], p2sh_p2wpkh_prevtxs)['hex']
        p2sh_p2wpkh_txid = node.sendrawtransaction(p2sh_p2wpkh_rawtx, 0)
        p2sh_p2wpkh_blk = self.generate(node, 1)[0]
        res_p2sh_p2wpkh = node.getrawtransaction(txid=p2sh_p2wpkh_txid, verbosity=2, blockhash=p2sh_p2wpkh_blk)
        # The redeem script is the P2WPKH witness program (OP_0 <20-byte keyhash>)
        assert_equal(res_p2sh_p2wpkh['vin'][0]['redeemScript'], {
            'asm': node.decodescript(key.p2sh_p2wpkh_redeem_script)['asm'],
            'hex': key.p2sh_p2wpkh_redeem_script,
        })
        assert 'witnessScript' not in res_p2sh_p2wpkh['vin'][0]

    def test_empty_redeem_and_witness_scripts(self):
        self.log.info("Test that getrawtransaction distinguishes empty scripts from absent scripts")
        node = self.nodes[0]
        p2wsh = script_to_p2wsh_script(b"")
        fund = self.wallet.create_self_transfer_multi(num_outputs=3, confirmed_only=True)["tx"]
        fund.vout[0].scriptPubKey = script_to_p2sh_script(b"")
        fund.vout[1].scriptPubKey = p2wsh
        fund.vout[2].scriptPubKey = script_to_p2sh_script(p2wsh)

        # Each empty script leaves a single true value on the stack.
        spend = CTransaction()
        spend.vin = [
            CTxIn(COutPoint(fund.txid_int, 0), CScript([OP_TRUE, OP_FALSE])),
            CTxIn(COutPoint(fund.txid_int, 1)),
            CTxIn(COutPoint(fund.txid_int, 2), CScript([p2wsh])),
        ]
        spend.wit.vtxinwit = [CTxInWitness() for _ in spend.vin]
        for witness in spend.wit.vtxinwit[1:]:
            witness.scriptWitness.stack = [b"\x01", b""]
        spend.vout = [CTxOut(sum(out.nValue for out in fund.vout), self.wallet.get_output_script())]

        block = self.generateblock(node, self.wallet.get_address(), [fund.serialize().hex(), spend.serialize().hex()])
        vin = node.getrawtransaction(spend.txid_hex, 2, block["hash"])["vin"]
        empty_script = {"asm": "", "hex": ""}
        assert_equal(vin[0]["redeemScript"], empty_script)
        assert "witnessScript" not in vin[0]
        assert "redeemScript" not in vin[1]
        assert_equal(vin[1]["witnessScript"], empty_script)
        assert_equal(vin[2]["redeemScript"]["hex"], p2wsh.hex())
        assert_equal(vin[2]["witnessScript"], empty_script)

    def createrawtransaction_tests(self):
        self.log.info("Test createrawtransaction")
        # Test `createrawtransaction` required parameters
        assert_raises_rpc_error(-1, "createrawtransaction", self.nodes[0].createrawtransaction)
        assert_raises_rpc_error(-1, "createrawtransaction", self.nodes[0].createrawtransaction, [])

        # Test `createrawtransaction` invalid extra parameters
        assert_raises_rpc_error(-1, "createrawtransaction", self.nodes[0].createrawtransaction, [], {}, 0, False, 2, 3, 'foo')

        # Test `createrawtransaction` invalid version parameters
        assert_raises_rpc_error(-8, f"Invalid parameter, version out of range({TX_MIN_STANDARD_VERSION}~{TX_MAX_STANDARD_VERSION})", self.nodes[0].createrawtransaction, [], {}, 0, False, TX_MIN_STANDARD_VERSION - 1)
        assert_raises_rpc_error(-8, f"Invalid parameter, version out of range({TX_MIN_STANDARD_VERSION}~{TX_MAX_STANDARD_VERSION})", self.nodes[0].createrawtransaction, [], {}, 0, False, TX_MAX_STANDARD_VERSION + 1)

        # Test `createrawtransaction` invalid `inputs`
        assert_raises_rpc_error(-3, "JSON value of type string is not of expected type array", self.nodes[0].createrawtransaction, 'foo', {})
        assert_raises_rpc_error(-3, "JSON value of type string is not of expected type object", self.nodes[0].createrawtransaction, ['foo'], {})
        assert_raises_rpc_error(-3, "JSON value of type null is not of expected type string", self.nodes[0].createrawtransaction, [{}], {})
        assert_raises_rpc_error(-8, "txid must be of length 64 (not 3, for 'foo')", self.nodes[0].createrawtransaction, [{'txid': 'foo'}], {})
        txid = "ZZZ7bb8b1697ea987f3b223ba7819250cae33efacb068d23dc24859824a77844"
        assert_raises_rpc_error(-8, f"txid must be hexadecimal string (not '{txid}')", self.nodes[0].createrawtransaction, [{'txid': txid}], {})
        assert_raises_rpc_error(-8, "Invalid parameter, missing vout key", self.nodes[0].createrawtransaction, [{'txid': TXID}], {})
        assert_raises_rpc_error(-8, "Invalid parameter, missing vout key", self.nodes[0].createrawtransaction, [{'txid': TXID, 'vout': 'foo'}], {})
        assert_raises_rpc_error(-8, "Invalid parameter, vout cannot be negative", self.nodes[0].createrawtransaction, [{'txid': TXID, 'vout': -1}], {})
        # sequence number out of range
        for invalid_seq in [-1, 4294967296]:
            inputs = [{'txid': TXID, 'vout': 1, 'sequence': invalid_seq}]
            address = getnewdestination()[2]
            outputs = {address: 1}
            assert_raises_rpc_error(-8, 'Invalid parameter, sequence number is out of range',
                                    self.nodes[0].createrawtransaction, inputs, outputs)
        # with valid sequence number
        for valid_seq in [1000, 4294967294]:
            inputs = [{'txid': TXID, 'vout': 1, 'sequence': valid_seq}]
            address = getnewdestination()[2]
            outputs = {address: 1}
            rawtx = self.nodes[0].createrawtransaction(inputs, outputs)
            decrawtx = self.nodes[0].decoderawtransaction(rawtx)
            assert_equal(decrawtx['vin'][0]['sequence'], valid_seq)

        # Test `createrawtransaction` invalid `outputs`
        address = getnewdestination()[2]
        assert_raises_rpc_error(-3, "JSON value of type string is not of expected type array", self.nodes[0].createrawtransaction, [], 'foo')
        self.nodes[0].createrawtransaction(inputs=[], outputs={})  # Should not throw for backwards compatibility
        self.nodes[0].createrawtransaction(inputs=[], outputs=[])
        assert_raises_rpc_error(-8, "Data must be hexadecimal string", self.nodes[0].createrawtransaction, [], {'data': 'foo'})
        assert_raises_rpc_error(-5, "Invalid Bitcoin address", self.nodes[0].createrawtransaction, [], {'foo': 0})
        assert_raises_rpc_error(-3, "Invalid amount", self.nodes[0].createrawtransaction, [], {address: 'foo'})
        assert_raises_rpc_error(-3, "Amount out of range", self.nodes[0].createrawtransaction, [], {address: -1})
        assert_raises_rpc_error(-8, "Invalid parameter, duplicated address: %s" % address, self.nodes[0].createrawtransaction, [], multidict([(address, 1), (address, 1)]))
        assert_raises_rpc_error(-8, "Invalid parameter, duplicated address: %s" % address, self.nodes[0].createrawtransaction, [], [{address: 1}, {address: 1}])
        assert_raises_rpc_error(-8, "Invalid parameter, duplicate key: data", self.nodes[0].createrawtransaction, [], [{"data": 'aa'}, {"data": "bb"}])
        assert_raises_rpc_error(-8, "Invalid parameter, duplicate key: data", self.nodes[0].createrawtransaction, [], multidict([("data", 'aa'), ("data", "bb")]))
        assert_raises_rpc_error(-8, "Invalid parameter, key-value pair must contain exactly one key", self.nodes[0].createrawtransaction, [], [{'a': 1, 'b': 2}])
        assert_raises_rpc_error(-8, "Invalid parameter, key-value pair not an object as expected", self.nodes[0].createrawtransaction, [], [['key-value pair1'], ['2']])

        # Test `createrawtransaction` mismatch between sequence number(s) and `replaceable` option
        assert_raises_rpc_error(-8, "Invalid parameter combination: Sequence number(s) contradict replaceable option",
                                self.nodes[0].createrawtransaction, [{'txid': TXID, 'vout': 0, 'sequence': MAX_BIP125_RBF_SEQUENCE+1}], {}, 0, True)

        # Test `createrawtransaction` invalid `locktime`
        assert_raises_rpc_error(-3, "JSON value of type string is not of expected type number", self.nodes[0].createrawtransaction, [], {}, 'foo')
        assert_raises_rpc_error(-8, "Invalid parameter, locktime out of range", self.nodes[0].createrawtransaction, [], {}, -1)
        assert_raises_rpc_error(-8, "Invalid parameter, locktime out of range", self.nodes[0].createrawtransaction, [], {}, 4294967296)

        # Test `createrawtransaction` invalid `replaceable`
        assert_raises_rpc_error(-3, "JSON value of type string is not of expected type bool", self.nodes[0].createrawtransaction, [], {}, 0, 'foo')

        # Test that createrawtransaction accepts an array and object as outputs
        # One output
        tx = tx_from_hex(self.nodes[2].createrawtransaction(inputs=[{'txid': TXID, 'vout': 9}], outputs={address: 99}))
        assert_equal(len(tx.vout), 1)
        assert_equal(
            tx.serialize().hex(),
            self.nodes[2].createrawtransaction(inputs=[{'txid': TXID, 'vout': 9}], outputs=[{address: 99}]),
        )
        # Two outputs
        address2 = getnewdestination()[2]
        tx = tx_from_hex(self.nodes[2].createrawtransaction(inputs=[{'txid': TXID, 'vout': 9}], outputs=OrderedDict([(address, 99), (address2, 99)])))
        assert_equal(len(tx.vout), 2)
        assert_equal(
            tx.serialize().hex(),
            self.nodes[2].createrawtransaction(inputs=[{'txid': TXID, 'vout': 9}], outputs=[{address: 99}, {address2: 99}]),
        )
        # Multiple mixed outputs
        tx = tx_from_hex(self.nodes[2].createrawtransaction(inputs=[{'txid': TXID, 'vout': 9}], outputs=multidict([(address, 99), (address2, 99), ('data', '99')])))
        assert_equal(len(tx.vout), 3)
        assert_equal(
            tx.serialize().hex(),
            self.nodes[2].createrawtransaction(inputs=[{'txid': TXID, 'vout': 9}], outputs=[{address: 99}, {address2: 99}, {'data': '99'}]),
        )

        for version in range(TX_MIN_STANDARD_VERSION, TX_MAX_STANDARD_VERSION + 1):
            rawtx = self.nodes[2].createrawtransaction(inputs=[{'txid': TXID, 'vout': 9}], outputs=OrderedDict([(address, 99), (address2, 99)]), version=version)
            tx = tx_from_hex(rawtx)
            assert_equal(tx.version, version)

    def sendrawtransaction_tests(self):
        self.log.info("Test sendrawtransaction with missing input")
        inputs = [{'txid': TXID, 'vout': 1}]  # won't exist
        address = getnewdestination()[2]
        outputs = {address: 4.998}
        rawtx = self.nodes[2].createrawtransaction(inputs, outputs)
        assert_raises_rpc_error(-25, "bad-txns-inputs-missingorspent", self.nodes[2].sendrawtransaction, rawtx)

        self.log.info("Test sendrawtransaction exceeding, falling short of, and equaling maxburnamount")
        max_burn_exceeded = "Unspendable output exceeds maximum configured by user (maxburnamount)"


        # Test that spendable transaction with default maxburnamount (0) gets sent
        tx = self.wallet.create_self_transfer()['tx']
        tx_hex = tx.serialize().hex()
        self.nodes[2].sendrawtransaction(hexstring=tx_hex)

        # Test that datacarrier transaction with default maxburnamount (0) does not get sent
        tx = self.wallet.create_self_transfer()['tx']
        tx_val = 0.001
        tx.vout = [CTxOut(int(Decimal(tx_val) * COIN), CScript([OP_RETURN] + [OP_FALSE] * 30))]
        tx_hex = tx.serialize().hex()
        assert_raises_rpc_error(-25, max_burn_exceeded, self.nodes[2].sendrawtransaction, tx_hex)

        # Test that oversized script gets rejected by sendrawtransaction
        tx = self.wallet.create_self_transfer()['tx']
        tx_val = 0.001
        tx.vout = [CTxOut(int(Decimal(tx_val) * COIN), CScript([OP_FALSE] * 10001))]
        tx_hex = tx.serialize().hex()
        assert_raises_rpc_error(-25, max_burn_exceeded, self.nodes[2].sendrawtransaction, tx_hex)

        # Test that script containing invalid opcode gets rejected by sendrawtransaction
        tx = self.wallet.create_self_transfer()['tx']
        tx_val = 0.01
        tx.vout = [CTxOut(int(Decimal(tx_val) * COIN), CScript([OP_INVALIDOPCODE]))]
        tx_hex = tx.serialize().hex()
        assert_raises_rpc_error(-25, max_burn_exceeded, self.nodes[2].sendrawtransaction, tx_hex)

        # Test a transaction where our burn exceeds maxburnamount
        tx = self.wallet.create_self_transfer()['tx']
        tx_val = 0.001
        tx.vout = [CTxOut(int(Decimal(tx_val) * COIN), CScript([OP_RETURN] + [OP_FALSE] * 30))]
        tx_hex = tx.serialize().hex()
        assert_raises_rpc_error(-25, max_burn_exceeded, self.nodes[2].sendrawtransaction, tx_hex, 0, 0.0009)

        # Test a transaction where our burn falls short of maxburnamount
        tx = self.wallet.create_self_transfer()['tx']
        tx_val = 0.001
        tx.vout = [CTxOut(int(Decimal(tx_val) * COIN), CScript([OP_RETURN] + [OP_FALSE] * 30))]
        tx_hex = tx.serialize().hex()
        self.nodes[2].sendrawtransaction(hexstring=tx_hex, maxfeerate='0', maxburnamount='0.0011')

        # Test a transaction where our burn equals maxburnamount
        tx = self.wallet.create_self_transfer()['tx']
        tx_val = 0.001
        tx.vout = [CTxOut(int(Decimal(tx_val) * COIN), CScript([OP_RETURN] + [OP_FALSE] * 30))]
        tx_hex = tx.serialize().hex()
        self.nodes[2].sendrawtransaction(hexstring=tx_hex, maxfeerate='0', maxburnamount='0.001')

    def sendrawtransaction_testmempoolaccept_tests(self):
        self.log.info("Test sendrawtransaction/testmempoolaccept with maxfeerate")
        fee_rate_exceeds_max = "Fee rate exceeds maximum configured by user (maxfeerate)"

        # Test a transaction with a small fee.
        # Fee rate is 0.00100000 BTC/kvB
        tx = self.wallet.create_self_transfer(fee_rate=Decimal('0.00100000'))
        # Thus, testmempoolaccept should reject
        testres = self.nodes[2].testmempoolaccept([tx['hex']], 0.00001000)[0]
        assert_equal(testres['allowed'], False)
        assert_equal(testres['reject-reason'], 'max-fee-exceeded')
        # and sendrawtransaction should throw
        assert_raises_rpc_error(-25, fee_rate_exceeds_max, self.nodes[2].sendrawtransaction, tx['hex'], 0.00001000)
        # and the following calls should both succeed
        testres = self.nodes[2].testmempoolaccept(rawtxs=[tx['hex']])[0]
        assert_equal(testres['allowed'], True)
        self.nodes[2].sendrawtransaction(hexstring=tx['hex'])

        # Test a transaction with a large fee.
        # Fee rate is 0.20000000 BTC/kvB
        tx = self.wallet.create_self_transfer(fee_rate=Decimal("0.20000000"))
        # Thus, testmempoolaccept should reject
        testres = self.nodes[2].testmempoolaccept([tx['hex']])[0]
        assert_equal(testres['allowed'], False)
        assert_equal(testres['reject-reason'], 'max-fee-exceeded')
        # and sendrawtransaction should throw
        assert_raises_rpc_error(-25, fee_rate_exceeds_max, self.nodes[2].sendrawtransaction, tx['hex'])
        # and the following calls should both succeed
        testres = self.nodes[2].testmempoolaccept(rawtxs=[tx['hex']], maxfeerate='0.20000000')[0]
        assert_equal(testres['allowed'], True)
        self.nodes[2].sendrawtransaction(hexstring=tx['hex'], maxfeerate='0.20000000')

        self.log.info("Test sendrawtransaction/testmempoolaccept maxfeerate rounding")
        tx = self.wallet.create_self_transfer(fee=Decimal("0.00000105"))
        testres = self.nodes[2].testmempoolaccept(rawtxs=[tx['hex']], maxfeerate=Decimal("0.00001009"))[0]
        assert_equal(testres['allowed'], True)
        self.nodes[2].sendrawtransaction(hexstring=tx['hex'], maxfeerate=Decimal("0.00001009"))

        self.log.info("Test sendrawtransaction/testmempoolaccept with tx outputs already in the utxo set")
        self.generate(self.nodes[2], 1)
        for node in self.nodes:
            testres = node.testmempoolaccept([tx['hex']])[0]
            assert_equal(testres['allowed'], False)
            assert_equal(testres['reject-reason'], 'txn-already-known')
            assert_raises_rpc_error(-27, 'Transaction outputs already in utxo set', node.sendrawtransaction, tx['hex'])

    def decoderawtransaction_tests(self):
        self.log.info("Test decoderawtransaction")
        # witness transaction
        encrawtx = "010000000001010000000000000072c1a6a246ae63f74f931e8365e15a089c68d61900000000000000000000ffffffff0100e1f50500000000000102616100000000"
        decrawtx = self.nodes[0].decoderawtransaction(encrawtx, True)  # decode as witness transaction
        assert_equal(decrawtx['vout'][0]['value'], Decimal('1.00000000'))
        assert_raises_rpc_error(-22, 'TX decode failed', self.nodes[0].decoderawtransaction, encrawtx, False) # force decode as non-witness transaction
        # non-witness transaction
        encrawtx = "01000000010000000000000072c1a6a246ae63f74f931e8365e15a089c68d61900000000000000000000ffffffff0100e1f505000000000000000000"
        decrawtx = self.nodes[0].decoderawtransaction(encrawtx, False)  # decode as non-witness transaction
        assert_equal(decrawtx['vout'][0]['value'], Decimal('1.00000000'))
        # known ambiguous transaction in the chain (see https://github.com/bitcoin/bitcoin/issues/20579)
        coinbase = "03c68708046ff8415c622f4254432e434f4d2ffabe6d6de1965d02c68f928e5b244ab1965115a36f56eb997633c7f690124bbf43644e23080000000ca3d3af6d005a65ff0200fd00000000"
        encrawtx = f"020000000001010000000000000000000000000000000000000000000000000000000000000000ffffffff4b{coinbase}" \
                   "ffffffff03f4c1fb4b0000000016001497cfc76442fe717f2a3f0cc9c175f7561b6619970000000000000000266a24aa21a9ed957d1036a80343e0d1b659497e1b48a38ebe876a056d45965fac4a85cda84e1900000000000000002952534b424c4f434b3a8e092581ab01986cbadc84f4b43f4fa4bb9e7a2e2a0caf9b7cf64d939028e22c0120000000000000000000000000000000000000000000000000000000000000000000000000"
        decrawtx = self.nodes[0].decoderawtransaction(encrawtx)
        decrawtx_wit = self.nodes[0].decoderawtransaction(encrawtx, True)
        assert_raises_rpc_error(-22, 'TX decode failed', self.nodes[0].decoderawtransaction, encrawtx, False)  # fails to decode as non-witness transaction
        assert_equal(decrawtx, decrawtx_wit)  # the witness interpretation should be chosen
        assert_equal(decrawtx['vin'][0]['coinbase'], coinbase)

    def transaction_version_number_tests(self):
        self.log.info("Test transaction version numbers")

        # Test the minimum transaction version number that fits in a signed 32-bit integer.
        # As transaction version is serialized unsigned, this should convert to its unsigned equivalent.
        tx = CTransaction()
        tx.version = 0x80000000
        rawtx = tx.serialize().hex()
        decrawtx = self.nodes[0].decoderawtransaction(rawtx)
        assert_equal(decrawtx['version'], 0x80000000)

        # Test the maximum transaction version number that fits in a signed 32-bit integer.
        tx = CTransaction()
        tx.version = 0x7fffffff
        rawtx = tx.serialize().hex()
        decrawtx = self.nodes[0].decoderawtransaction(rawtx)
        assert_equal(decrawtx['version'], 0x7fffffff)

        # Test the minimum transaction version number that fits in an unsigned 32-bit integer.
        tx = CTransaction()
        tx.version = 0
        rawtx = tx.serialize().hex()
        decrawtx = self.nodes[0].decoderawtransaction(rawtx)
        assert_equal(decrawtx['version'], 0)

        # Test the maximum transaction version number that fits in an unsigned 32-bit integer.
        tx = CTransaction()
        tx.version = 0xffffffff
        rawtx = tx.serialize().hex()
        decrawtx = self.nodes[0].decoderawtransaction(rawtx)
        assert_equal(decrawtx['version'], 0xffffffff)

if __name__ == '__main__':
    RawTransactionsTest(__file__).main()
