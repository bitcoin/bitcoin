import argparse
import subprocess
import unittest
from types import SimpleNamespace
from unittest.mock import patch

import monitor


def chain(tip="a", height=1, downloading=False):
    return {
        "chain": "americoin",
        "blocks": height,
        "bestblockhash": tip,
        "initialblockdownload": downloading,
    }


class MonitorTests(unittest.TestCase):
    @patch("monitor.rpc")
    def test_isolated_node_is_reported(self, rpc):
        rpc.side_effect = [chain(), []]
        result = monitor.sample("cli", None, None)
        self.assertEqual(result["height"], 1)
        self.assertEqual(result["peer_count"], 0)
        self.assertIn("No peers connected", result["alerts"][0])

    @patch("monitor.rpc")
    def test_normal_extension_is_not_a_reorganization(self, rpc):
        rpc.side_effect = [chain("b", 2), [{}], {"confirmations": 2}]
        result = monitor.sample("cli", None, "a")
        self.assertEqual(result["alerts"], [])
        self.assertEqual(rpc.call_args.args[2:], ("getblockheader", "a"))

    @patch("monitor.rpc")
    def test_reorganization_and_initial_sync_are_reported(self, rpc):
        rpc.side_effect = [chain("b", 2, True), [{}], {"confirmations": -1}]
        result = monitor.sample("cli", None, "a")
        self.assertTrue(any("reorganization" in alert for alert in result["alerts"]))
        self.assertTrue(any("initial block download" in alert for alert in result["alerts"]))

    @patch("monitor.rpc")
    def test_rejects_wrong_chain_or_invalid_header(self, rpc):
        rpc.side_effect = [{**chain(), "chain": "main"}, []]
        with self.assertRaises(monitor.MonitorError):
            monitor.sample("cli", None, None)
        rpc.side_effect = [chain("b"), [{}], {}]
        with self.assertRaises(monitor.MonitorError):
            monitor.sample("cli", None, "a")

    def test_rejects_invalid_interval(self):
        for value in ("0", "-1", "nan", "inf", "abc"):
            with self.subTest(value=value), self.assertRaises(argparse.ArgumentTypeError):
                monitor.positive_seconds(value)

    @patch("monitor.subprocess.run")
    def test_rpc_uses_americoin_and_reports_failures(self, run):
        run.return_value = SimpleNamespace(stdout="[]")
        self.assertEqual(monitor.rpc("cli", "/node", "getpeerinfo"), [])
        self.assertEqual(run.call_args.args[0], ["cli", "-chain=americoin", "-datadir=/node", "getpeerinfo"])
        run.side_effect = subprocess.CalledProcessError(1, "cli", stderr="node unavailable")
        with self.assertRaisesRegex(monitor.MonitorError, "node unavailable"):
            monitor.rpc("cli", None, "getpeerinfo")


if __name__ == "__main__":
    unittest.main()
