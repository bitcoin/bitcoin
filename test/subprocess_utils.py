# Copyright (c) The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or https://opensource.org/license/mit/.

import shlex
import subprocess
import sys


def run(cmd, *, check=True, **kwargs):
    print("+", cmd if isinstance(cmd, str) else shlex.join(map(str, cmd)), flush=True)
    try:
        return subprocess.run(cmd, check=check, **kwargs)
    except Exception as e:
        sys.exit(str(e))
