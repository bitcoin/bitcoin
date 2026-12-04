#!/usr/bin/env python3
# Copyright (c) 2024-present The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Test utxo-to-sqlite conversion tool"""
from itertools import product
import os
import platform
try:
    import sqlite3
except ImportError:
    pass
import subprocess
import sys

from test_framework.key import ECKey
from test_framework.messages import (
    COutPoint,
    CTxOut,
    uint256_from_str,
)
from test_framework.crypto.muhash import MuHash3072
from test_framework.script import (
    CScript,
    CScriptOp,
)
from test_framework.script_util import (
    PAY_TO_ANCHOR,
    key_to_p2pk_script,
    key_to_p2pkh_script,
    key_to_p2wpkh_script,
    keys_to_multisig_script,
    output_key_to_p2tr_script,
    script_to_p2sh_script,
    script_to_p2wsh_script,
)
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import (
    assert_equal,
)
from test_framework.wallet import MiniWallet


def calculate_muhash_from_sqlite_utxos(filename, txid_format, spk_format):
    muhash = MuHash3072()
    con = sqlite3.connect(filename)
    cur = con.cursor()
    for (txid, vout, value, coinbase, height, spk) in cur.execute("SELECT * FROM utxos"):
        match txid_format:
            case "hex":
                assert type(txid) is str
                txid_bytes = bytes.fromhex(txid)[::-1]
            case "raw":
                assert type(txid) is bytes
                txid_bytes = txid
            case "rawle":
                assert type(txid) is bytes
                txid_bytes = txid[::-1]
        match spk_format:
            case "hex":
                assert type(spk) is str
                spk_bytes = bytes.fromhex(spk)
            case "raw":
                assert type(spk) is bytes
                spk_bytes = spk

        # serialize UTXO for MuHash (see function `TxOutSer` in the  coinstats module)
        utxo_ser = COutPoint(uint256_from_str(txid_bytes), vout).serialize()
        utxo_ser += (height * 2 + coinbase).to_bytes(4, 'little')
        utxo_ser += CTxOut(value, spk_bytes).serialize()
        muhash.insert(utxo_ser)
    con.close()
    return muhash.digest()[::-1].hex()


class UtxoToSqliteTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 1
        # we want to create some UTXOs with non-standard output scripts
        self.extra_args = [['-acceptnonstdtxn=1', '-coinstatsindex=1']]

    def skip_test_if_missing_module(self):
        self.skip_if_no_py_sqlite3()

    def assert_truncated_snapshot(self, utxo_to_sqlite_path, name, snapshot):
        input_filename = os.path.join(self.options.tmpdir, f'truncated_{name}.dat')
        output_filename = os.path.join(self.options.tmpdir, f'truncated_{name}.sqlite')
        with open(input_filename, 'wb') as f:
            f.write(snapshot)
        result = subprocess.run(
            [sys.executable, utxo_to_sqlite_path, input_filename, output_filename],
            capture_output=True, text=True, check=False,
        )
        assert result.returncode == 1, f'{name}: expected exit status 1, got {result.returncode}\n{result.stdout}\n{result.stderr}'
        assert 'Unexpected end of snapshot' in result.stderr, f'{name}: {result.stderr}'

    def test_truncated_header(self, utxo_to_sqlite_path, header_fields):
        """Reject a header ending inside any metadata field or before the UTXO count."""
        prefix = b''
        for name, field in header_fields:
            if name == 'utxo_count':
                # An absent count used to decode as zero and allow conversion to succeed.
                self.assert_truncated_snapshot(utxo_to_sqlite_path, 'missing_utxo_count', prefix)
            self.assert_truncated_snapshot(utxo_to_sqlite_path, f'header_{name}', prefix + field[:-1])
            prefix += field

    def test_truncated_coin_fields(self, utxo_to_sqlite_path, header):
        """Remove the last byte of each field in a single OP_TRUE coin."""
        coin_fields = (
            ('txid', bytes(32)),
            ('output_count', b'\x01'),  # One output for this transaction.
            ('vout', b'\x00'),
            ('height', b'\x02'),  # Height 1, not coinbase.
            ('amount', b'\x01'),  # Compressed encoding of one satoshi.
            ('script_size', b'\x07'),  # One script byte plus the compression offset of 6.
            ('script_bytes', b'\x51'),  # OP_TRUE.
        )
        prefix = header
        for name, field in coin_fields:
            self.assert_truncated_snapshot(utxo_to_sqlite_path, f'coin_{name}', prefix + field[:-1])
            prefix += field

    def test_truncated_compactsize(self, utxo_to_sqlite_path, header):
        """Reject short 2-, 4-, and 8-byte CompactSize payloads in both count and index."""
        txid = bytes(32)
        output_count = b'\x01'
        for name, prefix in (('output_count', header + txid), ('vout', header + txid + output_count)):
            for marker, size in ((253, 2), (254, 4), (255, 8)):
                snapshot = prefix + bytes([marker]) + bytes(size - 1)
                self.assert_truncated_snapshot(utxo_to_sqlite_path, f'compactsize_{name}_{marker}', snapshot)

    def test_truncated_varints(self, utxo_to_sqlite_path, header):
        """End each VarInt after a byte indicating that another byte must follow."""
        txid = bytes(32)
        output_count = b'\x01'
        vout = b'\x00'
        prefix = header + txid + output_count + vout
        for name, valid_field in (('height', b'\x02'), ('amount', b'\x01'), ('script_size', b'\x07')):
            self.assert_truncated_snapshot(utxo_to_sqlite_path, f'varint_{name}', prefix + b'\x80')
            prefix += valid_field

    def test_truncated_scripts(self, utxo_to_sqlite_path, header):
        """Remove one payload byte from every compressed script type and a plain script."""
        txid = bytes(32)
        output_count = b'\x01'
        vout = b'\x00'
        height = b'\x02'
        amount = b'\x01'
        prefix = header + txid + output_count + vout + height + amount
        script_types = (
            (0, 20),  # P2PKH.
            (1, 20),  # P2SH.
            (2, 32), (3, 32),  # P2PK with a compressed public key.
            (4, 32), (5, 32),  # P2PK with an uncompressed public key.
            (10, 4),  # Four uncompressed script bytes plus the compression offset of 6.
        )
        for script_type, size in script_types:
            snapshot = prefix + bytes([script_type]) + bytes(size - 1)
            self.assert_truncated_snapshot(utxo_to_sqlite_path, f'script_type_{script_type}', snapshot)

    def test_truncated_snapshots(self, utxo_to_sqlite_path):
        header_fields = (
            ('magic', b'utxo\xff'),
            ('version', (2).to_bytes(2, 'little')),
            ('network', bytes.fromhex('fabfb5da')),  # Regtest.
            ('block_hash', bytes(32)),
            ('utxo_count', (1).to_bytes(8, 'little')),
        )
        header = b''.join(field for _, field in header_fields)
        self.test_truncated_header(utxo_to_sqlite_path, header_fields)
        self.test_truncated_coin_fields(utxo_to_sqlite_path, header)
        self.test_truncated_compactsize(utxo_to_sqlite_path, header)
        self.test_truncated_varints(utxo_to_sqlite_path, header)
        self.test_truncated_scripts(utxo_to_sqlite_path, header)

    def run_test(self):
        node = self.nodes[0]
        wallet = MiniWallet(node)
        key = ECKey()

        self.log.info('Create UTXOs with various output script types')
        for i in range(1, 10+1):
            key.generate(compressed=False)
            uncompressed_pubkey = key.get_pubkey().get_bytes()
            key.generate(compressed=True)
            pubkey = key.get_pubkey().get_bytes()

            # add output scripts for compressed script type 0 (P2PKH), type 1 (P2SH),
            # types 2-3 (P2PK compressed), types 4-5 (P2PK uncompressed) and
            # for uncompressed scripts (bare multisig, segwit, etc.)
            output_scripts = (
                key_to_p2pkh_script(pubkey),
                script_to_p2sh_script(key_to_p2pkh_script(pubkey)),
                key_to_p2pk_script(pubkey),
                key_to_p2pk_script(uncompressed_pubkey),

                keys_to_multisig_script([pubkey]*i),
                keys_to_multisig_script([uncompressed_pubkey]*i),
                key_to_p2wpkh_script(pubkey),
                script_to_p2wsh_script(key_to_p2pkh_script(pubkey)),
                output_key_to_p2tr_script(pubkey[1:]),
                PAY_TO_ANCHOR,
                CScript([CScriptOp.encode_op_n(i)]*(1000*i)),  # large script (up to 10000 bytes)
            )

            # create outputs and mine them in a block
            for output_script in output_scripts:
                wallet.send_to(from_node=node, scriptPubKey=output_script, amount=i, fee=20000)
            self.generate(wallet, 1)

        self.log.info('Dump UTXO set via `dumptxoutset` RPC')
        input_filename = os.path.join(self.options.tmpdir, "utxos.dat")
        node.dumptxoutset(input_filename, "latest")

        for i, (txid_format, spk_format) in enumerate(product(["hex", "raw", "rawle"], ["hex", "raw"])):
            self.log.info(f'Test utxo-to-sqlite script using txid format "{txid_format}" and spk format "{spk_format}" ({i+1})')
            self.log.info('-> Convert UTXO set from compact-serialized format to sqlite format')
            output_filename = os.path.join(self.options.tmpdir, f"utxos_{i+1}.sqlite")
            base_dir = self.config["environment"]["SRCDIR"]
            utxo_to_sqlite_path = os.path.join(base_dir, "contrib", "utxo-tools", "utxo_to_sqlite.py")
            arguments = [input_filename, output_filename, f'--txid={txid_format}', f'--spk={spk_format}']
            subprocess.run([sys.executable, utxo_to_sqlite_path] + arguments, check=True, stderr=subprocess.STDOUT)

            self.log.info('-> Verify that both UTXO sets match by comparing their MuHash')
            muhash_sqlite = calculate_muhash_from_sqlite_utxos(output_filename, txid_format, spk_format)
            muhash_compact_serialized = node.gettxoutsetinfo('muhash')['muhash']
            assert_equal(muhash_sqlite, muhash_compact_serialized)
            self.log.info('')

        if platform.system() != "Windows":  # FIFOs are not available on Windows
            self.log.info('Convert UTXO set directly (without intermediate dump) via named pipe')
            fifo_filename = os.path.join(self.options.tmpdir, "utxos.fifo")
            os.mkfifo(fifo_filename)
            output_direct_filename = os.path.join(self.options.tmpdir, "utxos_direct.sqlite")
            p = subprocess.Popen([sys.executable, utxo_to_sqlite_path, fifo_filename, output_direct_filename],
                                 stderr=subprocess.STDOUT)
            target_height = node.getblockcount() - 10
            node.dumptxoutset(fifo_filename, "rollback", {"rollback": target_height})
            p.wait(timeout=10)
            muhash_direct_sqlite = calculate_muhash_from_sqlite_utxos(output_direct_filename, "hex", "hex")
            muhash_index = node.gettxoutsetinfo('muhash', target_height)['muhash']
            assert_equal(muhash_index, muhash_direct_sqlite)
            os.remove(fifo_filename)

        self.test_truncated_snapshots(utxo_to_sqlite_path)


if __name__ == "__main__":
    UtxoToSqliteTest(__file__).main()
