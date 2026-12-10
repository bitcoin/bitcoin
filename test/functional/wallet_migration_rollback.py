#!/usr/bin/env python3
# Copyright (c) 2026-present The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Test rollback after an auxiliary wallet fails to load during migration."""

import json
import struct

from test_framework.key import ECKey
from test_framework.messages import hash256, ser_string
from test_framework.script_util import keyhash_to_p2pkh_script
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error


PAGE_SIZE = 4096


def make_meta_page(page_num, root_page):
    buf = bytearray(PAGE_SIZE)
    struct.pack_into("<IIIIIIBBBBIIIIII", buf, 0, 0, 1, page_num, 0x00053162, 9, PAGE_SIZE, 0, 9, 0, 0, 0, 3, 0, 0, 0, 0x20)
    struct.pack_into("<IIIII", buf, 72, 0, 2, 0, 0, root_page)
    return bytes(buf)


def make_leaf_page(page_num, kv_pairs):
    buf = bytearray(PAGE_SIZE)
    items = [item for kv in kv_pairs for item in kv]
    cursor = PAGE_SIZE
    for i, item in enumerate(items):
        rec = struct.pack("<HB", len(item), 1) + item
        cursor -= len(rec)
        buf[cursor:cursor + len(rec)] = rec
        struct.pack_into("<H", buf, 26 + 2 * i, cursor)
    struct.pack_into("<IIIIIHHBB", buf, 0, 0, 1, page_num, 0, 0, len(items), cursor, 1, 5)
    return bytes(buf)


def make_legacy_wallet():
    """Build a minimal 4-page BDB v9 non-HD wallet with one recent key and one timestamp-less watched script."""
    key = ECKey()
    key.set((1).to_bytes(32, "big"), compressed=True)
    pub = key.get_pubkey().get_bytes()
    priv_der = bytes.fromhex("308106020101040101")  # Minimal ECPrivateKey accepted by ec_seckey_import_der for secret=1
    watch_spk = bytes(keyhash_to_p2pkh_script(b"\x01" * 20))
    records = [
        (ser_string(b"key") + ser_string(pub), ser_string(priv_der) + hash256(pub + priv_der)),
        (ser_string(b"keymeta") + ser_string(pub), struct.pack("<iq", 1, 1_700_150_000)),
        (ser_string(b"watchs") + ser_string(watch_spk), b"1"),
    ]
    return (
        make_meta_page(0, root_page=1)
        + make_leaf_page(1, [(b"main", struct.pack(">I", 2))])
        + make_meta_page(2, root_page=3)
        + make_leaf_page(3, records)
    )


class MigrationRollback(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 1
        self.setup_clean_chain = True
        self.extra_args = [["-prune=1", "-fastprune"]]

    def skip_test_if_missing_module(self):
        self.skip_if_no_wallet()

    def run_test(self):
        node = self.nodes[0]
        # Prune the first 400 blocks so the recent key loads while the timestamp-less watched script fails.
        node.setmocktime(1_700_000_000)
        self.generate(node, 400, sync_fun=self.no_op)
        node.setmocktime(1_700_100_000)
        self.generate(node, 300, sync_fun=self.no_op)
        node.pruneblockchain(400)

        legacy_wallet = make_legacy_wallet()
        for load_on_startup in (True, False):
            wallet_name = f"legacy_{load_on_startup}"
            auxiliary_name = f"{wallet_name}_watchonly"
            # Establish the original startup setting before replacing the unloaded wallet with BDB.
            node.createwallet(wallet_name=wallet_name, blank=True, load_on_startup=load_on_startup)
            node.unloadwallet(wallet_name)
            path = node.wallets_path / wallet_name / "wallet.dat"
            path.write_bytes(legacy_wallet)

            with (node.chain_path / "settings.json").open(encoding="utf8") as settings_file:
                startup_wallets_before = json.load(settings_file).get("wallet", [])
            assert_equal(wallet_name in startup_wallets_before, load_on_startup)

            assert_raises_rpc_error(-4, "Prune: last wallet synchronisation goes beyond pruned data", node.migratewallet, wallet_name)
            assert_equal(path.read_bytes(), legacy_wallet)
            assert wallet_name not in node.listwallets()
            assert auxiliary_name not in node.listwallets()
            assert not (node.wallets_path / auxiliary_name).exists()
            with (node.chain_path / "settings.json").open(encoding="utf8") as settings_file:
                startup_wallets_after = json.load(settings_file).get("wallet", [])
            assert_equal(startup_wallets_after, startup_wallets_before)
            assert auxiliary_name not in startup_wallets_after


if __name__ == "__main__":
    MigrationRollback(__file__).main()
