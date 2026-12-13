#!/usr/bin/env python3
"""Local, read-only status monitor for the experimental Americoin chain."""

import argparse
import json
import math
import subprocess
import sys
import time
from datetime import datetime, timezone
from pathlib import Path


DEFAULT_CLI = Path(__file__).resolve().parents[2] / "build" / "bin" / "bitcoin-cli"


class MonitorError(Exception):
    pass


def rpc(cli, datadir, method, *args):
    command = [str(cli), "-chain=americoin"]
    if datadir is not None:
        command.append(f"-datadir={datadir}")
    command.extend((method, *args))
    try:
        result = subprocess.run(command, capture_output=True, text=True, timeout=30, check=True)
    except FileNotFoundError as exc:
        raise MonitorError(f"Cannot find bitcoin-cli: {cli}") from exc
    except subprocess.TimeoutExpired as exc:
        raise MonitorError(f"{method} timed out") from exc
    except subprocess.CalledProcessError as exc:
        raise MonitorError(f"{method} failed: {exc.stderr.strip() or 'unknown RPC error'}") from exc
    except OSError as exc:
        raise MonitorError(f"Could not run bitcoin-cli: {exc}") from exc
    try:
        return json.loads(result.stdout)
    except json.JSONDecodeError as exc:
        raise MonitorError(f"{method} returned invalid JSON") from exc


def sample(cli, datadir, previous_tip):
    chain = rpc(cli, datadir, "getblockchaininfo")
    peers = rpc(cli, datadir, "getpeerinfo")
    if (
        not isinstance(chain, dict)
        or chain.get("chain") != "americoin"
        or type(chain.get("blocks")) is not int
        or chain["blocks"] < 0
        or not isinstance(chain.get("bestblockhash"), str)
        or not isinstance(chain.get("initialblockdownload"), bool)
        or not isinstance(peers, list)
    ):
        raise MonitorError("Unexpected response or network; expected Americoin node data")

    tip = chain["bestblockhash"]
    alerts = []
    if not peers:
        alerts.append("No peers connected (normal for a single-node experiment).")
    if chain["initialblockdownload"]:
        alerts.append("Node reports initial block download.")
    if previous_tip is not None and previous_tip != tip:
        header = rpc(cli, datadir, "getblockheader", previous_tip)
        if not isinstance(header, dict) or type(header.get("confirmations")) is not int:
            raise MonitorError("getblockheader returned an unexpected response")
        if header["confirmations"] == -1:
            alerts.append("Chain reorganization detected: the previous tip is no longer active.")

    return {
        "height": chain["blocks"],
        "tip": tip,
        "peer_count": len(peers),
        "alerts": alerts,
    }


def positive_seconds(value):
    try:
        seconds = float(value)
    except ValueError as exc:
        raise argparse.ArgumentTypeError("interval must be a positive number") from exc
    if not math.isfinite(seconds) or seconds <= 0:
        raise argparse.ArgumentTypeError("interval must be a positive finite number")
    return seconds


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cli", type=Path, default=DEFAULT_CLI, help="path to bitcoin-cli")
    parser.add_argument("--datadir", type=Path, help="node data directory, if not using the default")
    parser.add_argument("--watch", action="store_true", help="keep checking until Ctrl+C")
    parser.add_argument("--interval", type=positive_seconds, default=30, help="seconds between checks (default: 30)")
    args = parser.parse_args()

    previous_tip = None
    try:
        while True:
            result = sample(args.cli, args.datadir, previous_tip)
            timestamp = datetime.now(timezone.utc).strftime("%Y-%m-%d %H:%M:%S UTC")
            print(f"{timestamp} | height: {result['height']} | peers: {result['peer_count']}", flush=True)
            for alert in result["alerts"]:
                print(f"  ALERT: {alert}", flush=True)
            previous_tip = result["tip"]
            if not args.watch:
                return 0
            time.sleep(args.interval)
    except MonitorError as exc:
        print(f"Monitor error: {exc}", file=sys.stderr)
        return 1
    except KeyboardInterrupt:
        print("\nMonitor stopped.")
        return 0


if __name__ == "__main__":
    sys.exit(main())
