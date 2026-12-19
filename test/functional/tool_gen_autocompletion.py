#!/usr/bin/env python3
# Copyright (c) The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Test contrib/devtools/gen-autocompletion.py.

Generate the bash completion script for bitcoin-cli from the OpenRPC document
of the test node and from "bitcoin-cli -help".
Script under testing is contrib/devtools/gen-autocompletion.py. Since the
script runs a regtest node by itself without using the functional test
framework, this test imports the generator functions directly.
"""
import importlib.util
import os
import re
import shutil
import subprocess

from test_framework.test_framework import BitcoinTestFramework, SkipTest
from test_framework.util import assert_equal

# Bash code completing the value of a parameter, as written in the script
BOOL = 'COMPREPLY=( $( compgen -W "true false" -- "$cur" ) )'
FILE = "_bitcoin_cli_filedir"
DIR = "_bitcoin_cli_filedir -d"
METHOD = 'COMPREPLY=( $( compgen -W "${_bitcoin_cli_methods[*]}" -- "$cur" ) )'

# A few RPCs, with all their parameters in order, and the completion expected
# for the value of each one (None: no completion)
EXPECTED_RPCS = {
    "getblockcount": {},
    "getblockheader": {"blockhash": None, "verbose": BOOL},
    "help": {"command": METHOD},
    "importmempool": {"filepath": FILE, "options": None},
    "loadwallet": {"filename": DIR, "load_on_startup": BOOL},
}


class GenAutocompletionTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 1

    def skip_test_if_missing_module(self):
        self.skip_if_no_cli()
        # loadwallet, and the wallet RPCs are part of a release anyway
        self.skip_if_no_wallet()
        self.skip_if_platform_not_posix()
        if shutil.which("bash") is None:
            raise SkipTest("bash not found")

    def load_generator(self):
        """Load the generator script as a module"""
        path = os.path.join(self.config["environment"]["SRCDIR"], "contrib", "devtools", "gen-autocompletion.py")
        spec = importlib.util.spec_from_file_location("gen_autocompletion", path)
        assert spec is not None and spec.loader is not None
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        return module

    def run_test(self):
        gen = self.load_generator()
        openrpc = self.nodes[0].getopenrpcinfo()
        bcli_help = self.nodes[0].cli("-help").send_cli()

        self.log.info("Generate the completion script")
        self.lines = gen.BashCompletion(openrpc, bcli_help).get_bash("test")
        path = os.path.join(self.options.tmpdir, "bitcoin-cli.bash")
        with open(path, "w", encoding="utf-8") as f:
            f.write("\n".join(self.lines) + "\n")

        self.log.info("Check that the script is valid bash")
        subprocess.run(["bash", "-n", path], check=True)

        self.log.info("Check that all the methods and options are listed")
        methods = [m["name"] for m in openrpc["methods"] if m["x-bitcoin-category"] != "zmq"]
        assert_equal(self.bash_array("_bitcoin_cli_methods"), methods)
        # each "  -name" or "  -name=<value>" line of the help gives "-name" or "-name="
        options = [re.sub("=.*", "=", line.split()[0]) for line in bcli_help.splitlines() if line.startswith("  -")]
        assert_equal(self.bash_array("_bitcoin_cli_helpopts"), options)

        params = {m["name"]: [p["name"] for p in m["params"]] for m in openrpc["methods"]}
        positional = self.parse_cases("_bitcoin_cli_positional")
        named = self.parse_cases("_bitcoin_cli_named")
        for method, expected in EXPECTED_RPCS.items():
            self.log.info(f"Check the completion of the parameters of {method}")
            # if this fails, the parameters of the RPC changed: update EXPECTED_RPCS
            assert_equal(list(expected), params[method])
            self.check_positional(positional.get(method), expected)
            self.check_named(named.get(method), expected)

    def bash_array(self, name):
        """Return the words of a bash array defined in the script."""
        line = next(line for line in self.lines if line.startswith(f"{name}=("))
        return line[len(name) + 2:-1].split()

    def parse_cases(self, function):
        """Parse a function of the script made of nested case statements, as
        the generator writes them, at fixed indentation levels of 4 spaces:

            case "$(_bitcoin_cli_method)" in     level 1
                loadwallet)                      level 2: method
                    case $pos in                 level 3
                        0)                       level 4: pattern
                            _bitcoin_cli_filedir -d    level 5: code
                            return 0
                            ;;

        Return {method: {pattern: [code lines]}}. A method branch without an
        inner case runs its code for any word: its code lines (level 3) are
        stored under the pattern "*", as if they were in a "*)" case."""
        start = self.lines.index(f"{function}() {{")
        end = self.lines.index("}", start)
        cases = {}
        for line in self.lines[start + 1:end]:
            level = (len(line) - len(line.lstrip())) // 4
            text = line.strip()
            if text in ("return 0", ";;", "esac") or text.startswith(("case ", "#")):
                continue
            if level == 2 and text.endswith(")"):
                branch = cases[text[:-1]] = {}
            elif level == 4 and text.endswith(")"):
                code = branch[text[:-1]] = []
            elif level == 3:
                branch.setdefault("*", []).append(text)
            elif level == 5:
                code.append(text)
        return cases

    def check_positional(self, branch, expected):
        """Check the branch of a method in _bitcoin_cli_positional, as returned
        by parse_cases (None if the method has no branch). For loadwallet,
        whose parameters are filename (DIR) and load_on_startup (BOOL):

            1)
                COMPREPLY=( $( compgen -W "true false" -- "$cur" ) )
            0)
                _bitcoin_cli_filedir -d

        There is a case for the position (from 0) of each parameter whose value
        is completed. Positions completed by the same code share a case, such
        as "1|2|4|5|6|7)" for the booleans of createwallet."""
        want = {}
        for position, code in enumerate(expected.values()):
            if code is not None:
                want[position] = [code]
        if not want:
            # a method without value completions has no branch
            assert_equal(branch, None)
            return
        assert branch is not None, "the method has value completions, but no branch"
        got = {}
        for pattern, code in branch.items():
            # "1|2|4" is the case of the positions 1, 2 and 4
            for position in pattern.split("|"):
                got[int(position)] = code
        assert_equal(got, want)

    def check_named(self, branch, expected):
        """Check the branch of a method in _bitcoin_cli_named, as returned by
        parse_cases (None if the method has no branch). For getblockheader,
        whose parameters are blockhash (no completion) and verbose (BOOL):

            verbose=*)
                cur="${cur#*=}"
                COMPREPLY=( $( compgen -W "true false" -- "$cur" ) )
            *)
                [[ "$cur" == *=* ]] || COMPREPLY=( $( compgen -W "blockhash= verbose=" -- "$cur" ) )

        There is a "name=*)" case for each parameter whose value is completed:
        it drops "name=" from the word, then completes the value. The "*)" case
        completes the names of all the parameters."""
        if not expected:
            # a method without parameters has no branch
            assert_equal(branch, None)
            return
        want = {}
        for name, code in expected.items():
            if code is not None:
                want[f"{name}=*"] = ['cur="${cur#*=}"', code]
        names = " ".join(f"{name}=" for name in expected)
        want["*"] = [f'[[ "$cur" == *=* ]] || COMPREPLY=( $( compgen -W "{names}" -- "$cur" ) )']
        assert_equal(branch, want)


if __name__ == "__main__":
    GenAutocompletionTest(__file__).main()
