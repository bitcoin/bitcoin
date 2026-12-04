#!/usr/bin/env python3
# Copyright (c) 2026 The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or https://opensource.org/license/mit/.
"""Exercise the native ML-DSA-65 witness program across regtest activation."""

from decimal import Decimal
from hashlib import sha512
import hmac
from pathlib import Path
import secrets
import subprocess

from test_framework.address import address_to_scriptpubkey, program_to_witness
from test_framework.descriptors import descsum_create
from test_framework.key import sign_schnorr
from test_framework.messages import (
    COIN,
    COutPoint,
    CTransaction,
    CTxIn,
    CTxInWitness,
    CTxOut,
)
from test_framework.script import TaprootSignatureHash, SIGHASH_DEFAULT
from test_framework.test_framework import BitcoinTestFramework, SkipTest
from test_framework.util import assert_equal, assert_raises_rpc_error
from test_framework.wallet import MiniWallet


ACTIVATION_HEIGHT = 106
AMOUNT = COIN
FEE = 10_000


class ExperimentalPQTest(BitcoinTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 3
        self.extra_args = [[f'-regtestpqheight={ACTIVATION_HEIGHT}', '-acceptnonstdtxn=0'] for _ in range(2)]
        self.extra_args.append(['-acceptnonstdtxn=1'])  # Models a node without the upgrade.

    def skip_test_if_missing_module(self):
        self.skip_if_no_wallet()
        build_dir = Path(self.config['environment']['BUILDDIR'])
        self.signer = build_dir / 'bin' / f"test_mldsa65_signer{self.config['environment']['EXEEXT']}"
        if not self.signer.is_file():
            raise SkipTest('requires the test-only ML-DSA signer from BUILD_TESTS')

    def signer_result(self, operation, payload):
        result = subprocess.run([self.signer, operation], input=payload, capture_output=True, check=True, timeout=30)
        return bytes.fromhex(result.stdout.decode('ascii'))

    def make_funding(self, wallet, script):
        funding = wallet.create_self_transfer(fee_rate=0)['tx']
        funding.vout[0].nValue -= AMOUNT + FEE
        funding.vout.append(CTxOut(AMOUNT, script))
        return funding

    def make_spend(self, funding, recipient_script):
        spend = CTransaction()
        spend.vin = [CTxIn(COutPoint(int(funding.txid_hex, 16), 1), nSequence=0xFFFFFFFD)]
        spend.vout = [CTxOut(AMOUNT - FEE, recipient_script)]
        return spend

    @staticmethod
    def witness(tx, items):
        candidate = CTransaction(tx)
        candidate.wit.vtxinwit = [CTxInWitness()]
        candidate.wit.vtxinwit[0].scriptWitness.stack = items
        return candidate

    def run_test(self):
        first, second, old = self.nodes
        miner = MiniWallet(first)
        self.generate(miner, 101)

        # Re-derive the same key after restoring the seed in a fresh test-signer process.
        def derive(seed):
            return hmac.digest(seed, b'BitcoinRegtestMLDSA65TestWallet/v1\x00' + bytes(4), 'sha512')[:32]

        seed = secrets.token_bytes(32)
        key = self.signer_result('pubkey', derive(seed))
        assert_equal(len(key), 1952)
        commitment = sha512(b'BitcoinRegtestMLDSA65Key/v1\x00' + key).digest()[:40]
        address = program_to_witness(2, commitment)
        script = address_to_scriptpubkey(address)
        assert_equal(script, bytes.fromhex('5228') + commitment)

        first.createwallet(wallet_name='migration')
        migration = first.get_wallet_rpc('migration')
        legacy_address = migration.getnewaddress(address_type='bech32')
        miner.send_to(from_node=first, scriptPubKey=address_to_scriptpubkey(legacy_address), amount=2 * COIN)
        self.generate(miner, 1)
        assert_raises_rpc_error(-4, 'Experimental post-quantum payments require an active regtest tip',
                                migration.sendtoaddress, address, Decimal('0.5'))

        pre_funding = self.make_funding(miner, script)
        assert_equal(first.testmempoolaccept([pre_funding.serialize().hex()])[0]['reject-reason'], 'experimental-pq-inactive')
        first.generateblock(miner.get_address(), [pre_funding.serialize().hex()])
        self.sync_blocks()
        pre_spend = self.make_spend(pre_funding, miner.get_output_script())
        assert_equal(first.testmempoolaccept([pre_spend.serialize().hex()])[0]['reject-reason'], 'experimental-pq-inactive')
        first.generateblock(miner.get_address(), [pre_spend.serialize().hex()])
        self.sync_blocks()
        assert_equal(first.getblockcount(), 104)
        assert first.gettxout(pre_spend.txid_hex, 0)

        self.generate(miner, ACTIVATION_HEIGHT - 1 - first.getblockcount())
        boundary = first.getbestblockhash()
        funding = self.make_funding(miner, script)
        funding_hex = funding.serialize().hex()
        first.sendrawtransaction(funding_hex)
        first.invalidateblock(boundary)
        assert_equal(first.getrawmempool(), [])
        assert_equal(first.testmempoolaccept([funding_hex])[0]['reject-reason'], 'experimental-pq-inactive')
        first.reconsiderblock(boundary)
        assert_equal(first.getblockcount(), ACTIVATION_HEIGHT - 1)
        first.sendrawtransaction(funding_hex)
        self.generate(miner, 1)
        assert_equal(first.getblockcount(), ACTIVATION_HEIGHT)

        second.createwallet(wallet_name='pq_watch', disable_private_keys=True, blank=True)
        watch = second.get_wallet_rpc('pq_watch')
        desc = descsum_create(f'raw({script.hex()})')
        assert watch.importdescriptors([{'desc': desc, 'timestamp': 0}])[0]['success']
        assert_equal(watch.listunspent()[0]['txid'], funding.txid_hex)

        watch_backup = str(Path(self.options.tmpdir) / 'pq-watch.dat')
        watch.backupwallet(watch_backup)
        second.unloadwallet('pq_watch')
        second.restorewallet('pq_watch_restored', watch_backup)
        watch = second.get_wallet_rpc('pq_watch_restored')
        assert_equal(watch.listunspent()[0]['txid'], funding.txid_hex)

        first.createwallet(wallet_name='recipient')
        recipient = first.get_wallet_rpc('recipient')
        spend = self.make_spend(funding, address_to_scriptpubkey(recipient.getnewaddress()))
        restored = derive(bytes.fromhex(seed.hex()))
        assert_equal(self.signer_result('pubkey', restored), key)
        message = TaprootSignatureHash(spend, [funding.vout[1]], SIGHASH_DEFAULT)
        signature = self.signer_result('sign', restored + message + secrets.token_bytes(32))
        assert_equal(len(signature), 3309)
        valid = self.witness(spend, [signature, key])

        bad_sig = bytes([signature[0] ^ 1]) + signature[1:]
        bad_key = bytes([key[0] ^ 1]) + key[1:]
        changed_output = CTransaction(spend)
        changed_output.vout[0].nValue -= 1
        changed_sequence = CTransaction(spend)
        changed_sequence.vin[0].nSequence -= 1
        candidates = [spend, self.witness(spend, [signature]), self.witness(spend, [signature + b'\x00', key]),
                      self.witness(spend, [bad_sig, key]), self.witness(spend, [signature, bad_key]),
                      self.witness(spend, [sign_schnorr((1).to_bytes(32, 'big'), message), key]),
                      self.witness(spend, [signature, key, b'\x50']),
                      self.witness(changed_output, [signature, key]), self.witness(changed_sequence, [signature, key])]
        for node in [first, second]:
            for candidate in candidates:
                result = node.testmempoolaccept([candidate.serialize().hex()])[0]
                assert_equal(result['allowed'], False)
                assert 'script-verify-flag-failed' in result['reject-reason'], result
            assert node.testmempoolaccept([valid.serialize().hex()])[0]['allowed']

        # An older node accepts the same block with an unauthorized witness. Check consensus separately from relay.
        bad_block = old.generateblock(miner.get_address(), [candidates[3].serialize().hex()], submit=False)['hex']
        for node in [first, second]:
            result = node.submitblock(bad_block)
            assert 'Invalid experimental ML-DSA-65 signature' in result, result

        tx_hex = valid.serialize().hex()
        decoded = first.decoderawtransaction(tx_hex)
        self.log.info('PQ spend measured at %d bytes, %d WU, %d vB', decoded['size'], decoded['weight'], decoded['vsize'])
        assert_equal(decoded['weight'], 4 * len(valid.serialize_without_witness()) + 5270)
        txid = first.sendrawtransaction(tx_hex)
        self.sync_mempools()
        self.generate(miner, 1)
        assert_equal(recipient.getbalance(), Decimal(AMOUNT - FEE) / COIN)
        assert_equal(watch.listunspent(), [])

        confirmed_tip = first.getbestblockhash()
        first.invalidateblock(boundary)
        assert_equal(first.getrawmempool(), [])
        assert_equal(first.gettxout(txid, 0), None)
        first.reconsiderblock(boundary)
        assert_equal(first.getbestblockhash(), confirmed_tip)
        assert_equal(recipient.getbalance(), Decimal(AMOUNT - FEE) / COIN)

        migration_txid = migration.sendtoaddress(address, Decimal('0.5'))
        self.generate(miner, 1)
        assert_equal(watch.listunspent()[0]['txid'], migration_txid)
        assert_equal(watch.listunspent()[0]['amount'], Decimal('0.5'))


if __name__ == '__main__':
    ExperimentalPQTest(__file__).main()
