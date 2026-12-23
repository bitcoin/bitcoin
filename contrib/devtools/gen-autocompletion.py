#!/usr/bin/env python3
# Copyright (c) 2017-present The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Generate the Bash completion file for bitcoin-cli.

The list of RPC methods and their parameters is taken from the OpenRPC
document returned by the getopenrpcinfo RPC of a temporary regtest
bitcoind; the global options are parsed from "bitcoin-cli -help".

The script is run during the release process to include the completion
file with the release; it can also be run by users to generate the file
locally. See contrib/devtools/README.md.
"""

import argparse
import json
import os
import re
import socket
import subprocess
import sys
import tempfile
import textwrap
from enum import Enum, auto

def ind(n: int, s: str) -> str:
    """Return s indented by n levels of 4 spaces."""
    indent = " " * 4 * n
    return f"{indent}{s}"


def bash_block(text: str) -> list[str]:
    """Return the lines of a multi-line template, without the common
    indentation and without the leading and trailing empty lines."""
    return textwrap.dedent(text).strip("\n").split("\n")


class ParamType(Enum):
    """Kind of value an RPC parameter takes, as far as completion is concerned."""
    OTHER = auto()        # no schema, or a type with no completion (object, array...)
    STRING = auto()
    NUMBER = auto()
    BOOL = auto()
    FILE = auto()         # path to a file
    DIR = auto()          # path to a directory
    FILE_OR_DIR = auto()  # path to a file or a directory
    METHOD = auto()       # name of an RPC method


class Param:
    """An RPC parameter: its name and the type of its value."""

    # Param description regexps to guess file and/or directory path types.
    # Match "file", "files", "filename(s)" or "filepath(s)" as whole words.
    file_pattern = re.compile(r"\bfile(?:name|path)?s?\b", re.IGNORECASE)
    # Match "directory" or "path" as whole words, but not "derivation path"
    # (a BIP 32 key derivation path, not a filesystem path).
    directory_pattern = re.compile(r"\b(?:directory|(?<!derivation )path)\b", re.IGNORECASE)

    # (method, parameter) whose value is the name of an RPC method. The
    # OpenRPC document cannot tell, and the parameter name is not enough:
    # the "command" of addnode and setban is not a method name.
    method_name_params = {("help", "command")}

    def __init__(self, method_name: str, param_json: dict) -> None:
        self.name: str = param_json["name"]
        self.type = Param.infer_type(method_name, param_json)

    @staticmethod
    def infer_type(method_name: str, param_json: dict) -> ParamType:
        """Return the type of a parameter of the given method in the OpenRPC
        document.

        File and directory paths are plain strings in the schema: they are
        guessed from the words used in the parameter description.
        """
        if (method_name, param_json["name"]) in Param.method_name_params:
            return ParamType.METHOD
        schema_json = param_json.get("schema", {})
        type_val = schema_json.get("type", "")
        if type_val == "string":
            description = param_json.get("description", "")
            is_file = Param.file_pattern.search(description) is not None
            is_dir = Param.directory_pattern.search(description) is not None
            if is_file and is_dir:
                return ParamType.FILE_OR_DIR
            if is_file:
                return ParamType.FILE
            if is_dir:
                return ParamType.DIR
            return ParamType.STRING
        if type_val == "number":
            return ParamType.NUMBER
        if type_val == "boolean":
            return ParamType.BOOL
        # todo: enums, once the OpenRPC document provides the allowed values
        return ParamType.OTHER


class BashCompletion:
    """Bash completion script for bitcoin-cli, built from the OpenRPC document
    and from the "bitcoin-cli -help" output.

    The bash_* attributes are fixed parts of the script; the bash_* methods
    generate the parts that depend on the RPC methods and their parameters.
    """

    # RPC categories left out of the completion
    skip_categories = ("zmq",)
    # Options listed by "bitcoin-cli -help", with their trailing "=" if any
    help_option_pattern = r"^  (-[^=\s]+=?)"

    # Bash code that completes the value of a parameter, by parameter type.
    # Types not listed here get no value completion.
    value_completion: dict[ParamType, str] = {
        ParamType.BOOL: 'COMPREPLY=( $( compgen -W "true false" -- "$cur" ) )',
        ParamType.FILE: "_bitcoin_cli_filedir",
        ParamType.FILE_OR_DIR: "_bitcoin_cli_filedir",
        ParamType.DIR: "_bitcoin_cli_filedir -d",
        ParamType.METHOD: 'COMPREPLY=( $( compgen -W "${_bitcoin_cli_methods[*]}" -- "$cur" ) )',
    }

    bash_header = bash_block("""
        # bash programmable completion for bitcoin-cli(1)
        # Copyright (c) 2012-present The Bitcoin Core developers
        # Generated by contrib/devtools/gen-autocompletion.py.
        # Do NOT modify this file by hand: re-run the script instead.
        #
        # Distributed under the MIT software license, see the accompanying
        # file COPYING or http://www.opensource.org/licenses/mit-license.php.
    """)

    bash_named_helper = bash_block("""
        _bitcoin_cli_is_named() {
            # check if -named option has been requested
            for opt in ${COMP_LINE}; do
                [[ "$opt" == "-named" ]] && return 0
            done
            return 1
        }
    """)

    bash_method_helper = bash_block("""
        _bitcoin_cli_method() {
            # return rpc method (first non option argument)
            local arg
            for arg in "${words[@]:1}"; do
                [[ $arg != -* ]] && {
                    echo "$arg"
                    return 0
                }
            done
            return 1
        }
    """)

    bash_filedir_helper = bash_block("""
        _bitcoin_cli_filedir() {
            # file (or, with -d, directory) completion of $cur; bash still
            # splits words at ":", so drop what is before the last ":"
            _filedir "$@"
            __ltrim_colon_completions "$cur"
        }
    """)

    # _bitcoin_cli_positional is made of these two parts, with a case branch
    # for each method in between (see bash_positional)
    bash_positional_head = bash_block("""
        _bitcoin_cli_positional() {
            # complete the value of the positional parameter being typed:
            # every word after the method is one of its parameters, so the
            # position is the number of words between the method and $cur
            local i pos
            for ((i = 1; i < cword; i++)); do
                [[ ${words[i]} != -* ]] && break
            done
            # no method before the word being typed
            ((i < cword)) || return 1
            pos=$((cword - i - 1))
            case "${words[i]}" in
    """)

    bash_positional_tail = bash_block("""
            esac
            return 1
        }
    """)

    bash_bitcoin_cli = bash_block("""
        _bitcoin_cli() {
            # main handler
            local cur words=() cword
            COMPREPLY=()
            _get_comp_words_by_ref -n =: cur words cword
            local method
            method=$(_bitcoin_cli_method)

            if _bitcoin_cli_is_named; then
                # Named mode: typing named parameters for the method
                if [[ -n "$method" && "$cur" != "$method" && "$cur" != -* ]]; then
                    _bitcoin_cli_named
                    [[ $COMPREPLY == *= ]] && compopt -o nospace
                    return
                fi
            else
                # Positional mode: delegate to positional handler
                _bitcoin_cli_positional
                [[ ${#COMPREPLY[@]} -gt 0 || (-n "$method" && "$method" != "$cur") ]] && return
            fi

            # Both modes: global options and the method name
            case "$cur" in
                -conf=*)
                    cur="${cur#*=}"
                    _bitcoin_cli_filedir
                    return 0
                    ;;
                -datadir=*)
                    cur="${cur#*=}"
                    _bitcoin_cli_filedir -d
                    return 0
                    ;;
                -*=*) # prevent nonsense completions
                    return 0
                    ;;
                *)
                    COMPREPLY=( $( compgen -W "${_bitcoin_cli_helpopts[*]} ${_bitcoin_cli_methods[*]}" -- "$cur" ) )
                    # Prevent space if an argument is desired
                    if [[ $COMPREPLY == *= ]]; then
                        compopt -o nospace
                    fi
                    return 0
                    ;;
            esac
        } &&
        complete -F _bitcoin_cli bitcoin-cli
    """)

    def __init__(self, openrpc: dict, bcli_help: str) -> None:
        self.methods: list[dict] = [
            method
            for method in openrpc.get("methods", [])
            if method.get("x-bitcoin-category") not in self.skip_categories
        ]
        self.method_names: list[str] = [method.get("name", "") for method in self.methods]
        self.help_options: list[str] = re.findall(self.help_option_pattern, bcli_help, re.MULTILINE)

    def get_bash(self, version: str) -> list[str]:
        """Return the lines of the whole completion script."""
        return [
            *self.bash_header,
            "",
            f"# RPC methods and options of Bitcoin Core {version}",
            f"_bitcoin_cli_methods=({' '.join(self.method_names)})",
            f"_bitcoin_cli_helpopts=({' '.join(self.help_options)})",
            "",
            *self.bash_named_helper,
            "",
            *self.bash_method_helper,
            "",
            *self.bash_filedir_helper,
            "",
            *self.bash_positional(),
            "",
            *self.bash_named(),
            "",
            *self.bash_bitcoin_cli,
        ]

    @staticmethod
    def bash_named_value(indent: int, param: Param) -> list[str]:
        """Return the "name=*)" case branch completing the value of a named
        parameter. The parameter type must be in value_completion."""
        return [
            ind(indent, param.name + "=*)"),
            # strip the "name=" prefix, so that only the value is completed
            ind(indent+1, "cur=\"${cur#*=}\""),
            ind(indent+1, BashCompletion.value_completion[param.type]),
            ind(indent+1, "return 0"),
            ind(indent+1, ";;"),
        ]

    @staticmethod
    def bash_named_params(indent: int, method: dict) -> list[str]:
        """Return the body of the case branch of a method in _bitcoin_cli_named:
        completion of the parameter names, and of the values of the parameters
        that have a value completion."""
        has_value_branches = False
        outlines: list[str] = []
        param_names: list[str] = []
        for param_json in method.get("params", []):
            param = Param(method.get("name", ""), param_json)
            param_names.append(f"{param.name}=")
            if param.type not in BashCompletion.value_completion:
                continue
            if not has_value_branches:
                outlines.append(ind(indent, 'case "$cur" in'))
                has_value_branches = True
            outlines.extend(BashCompletion.bash_named_value(indent+1, param))
        # Completion of the parameter names: inside a "*)" branch of the
        # inner case if there is one, directly in the method branch otherwise.
        # Names are only offered while no "=" has been typed: after "name=",
        # a value is expected, and there is nothing to suggest for it here.
        if has_value_branches:
            outlines.append(ind(indent+1, "*)"))
            body_indent = indent + 2
        else:
            body_indent = indent
        outlines.extend([
            ind(body_indent, "[[ \"$cur\" == *=* ]] || COMPREPLY=( $( compgen -W \"" + " ".join(param_names) + "\" -- \"$cur\" ) )"),
            ind(body_indent, "return 0"),
            ind(body_indent, ";;"),
        ])
        if has_value_branches:
            outlines.extend([
                ind(indent, "esac"),
                ind(indent, ";;"),
            ])
        return outlines

    @staticmethod
    def bash_named_method(indent: int, method: dict) -> list[str]:
        """Return the case branch of a method in _bitcoin_cli_named, or nothing
        if the method has no parameters."""
        if not method.get("params", []):
            return []
        return [
            ind(indent, f"{method.get('name', '')})"),
            *BashCompletion.bash_named_params(indent+1, method),
        ]

    def bash_named(self) -> list[str]:
        """Return the _bitcoin_cli_named function, which completes the
        parameters of the method in named mode (-named)."""
        outlines = [
            "_bitcoin_cli_named() {",
            ind(1, "case \"$(_bitcoin_cli_method)\" in"),
        ]
        for method in self.methods:
            outlines.extend(BashCompletion.bash_named_method(2, method))
        outlines.extend([
            ind(2, "*)"),
            ind(3, "# No method found, skip"),
            ind(3, "return 0"),
            ind(3, ";;"),
            ind(1, "esac"),
            "}",
        ])
        return outlines

    def bash_positional_method(self, method: dict) -> list[str]:
        """Return the case branch of a method in _bitcoin_cli_positional, or
        nothing if none of its parameters has a value completion."""
        # Positions (0-based) of the parameters with a value completion,
        # grouped by the bash code completing them, in the order of
        # value_completion
        groups: dict[str, list[str]] = {code: [] for code in self.value_completion.values()}
        for pos, param_json in enumerate(method.get("params", [])):
            code = self.value_completion.get(Param(method.get("name", ""), param_json).type)
            if code is not None:
                groups[code].append(str(pos))
        groups = {code: positions for code, positions in groups.items() if positions}
        if not groups:
            return []
        outlines = [
            ind(2, f"{method.get('name', '')})"),
            ind(3, "case $pos in"),
        ]
        for code, positions in groups.items():
            outlines.extend([
                ind(4, f"{'|'.join(positions)})"),
                ind(5, code),
                ind(5, "return 0"),
                ind(5, ";;"),
            ])
        outlines.extend([
            ind(3, "esac"),
            ind(3, ";;"),
        ])
        return outlines

    def bash_positional(self) -> list[str]:
        """Return the _bitcoin_cli_positional function, which completes the
        parameters of the method in positional mode. It returns 1 (failure)
        when it has nothing to complete."""
        return [
            *self.bash_positional_head,
            *(line for method in self.methods for line in self.bash_positional_method(method)),
            *self.bash_positional_tail,
        ]


# Arguments that keep the temporary node isolated from the network.
NODE_ARGS = [
    "-regtest",
    "-server=1",
    "-listen=0",
    "-connect=0",
    "-dnsseed=0",
    "-fixedseeds=0",
    "-discover=0",
    "-natpmp=0",
    "-listenonion=0",
    "-printtoconsole=0",
]
RPC_WAIT_TIMEOUT = 60  # seconds


def free_port() -> int:
    """Ask the OS for a free local TCP port for the node's RPC server."""
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def run(cmd: list[str]) -> str:
    """Run a command and return its stdout; exit with a short message on failure.
    """
    try:
        return subprocess.run(cmd, stdout=subprocess.PIPE, check=True, text=True).stdout
    except OSError as e:
        sys.exit(f"Unable to run {cmd[0]}: {e}")
    except subprocess.CalledProcessError as e:
        sys.exit(f"{' '.join(cmd)} failed with exit code {e.returncode}")


def get_openrpc(bitcoind: str, bitcoincli: str) -> dict:
    """Start a temporary regtest node, fetch getopenrpcinfo, stop the node."""
    with tempfile.TemporaryDirectory(prefix="gen-autocompletion_") as datadir:
        common = [f"-datadir={datadir}", f"-rpcport={free_port()}"]
        cli = [bitcoincli, *common, "-regtest"]
        node = subprocess.Popen([bitcoind, *common, *NODE_ARGS])
        try:
            out = run([*cli, "-rpcwait", f"-rpcwaittimeout={RPC_WAIT_TIMEOUT}", "getopenrpcinfo"])
        except SystemExit:
            # run() failed: if the node died, report that as the cause instead
            if node.poll() is not None:
                sys.exit(f"bitcoind exited early with code {node.returncode}")
            raise
        finally:
            if node.poll() is None:
                subprocess.run([*cli, "stop"], stdout=subprocess.DEVNULL, check=False)
                try:
                    node.wait(timeout=RPC_WAIT_TIMEOUT)
                except subprocess.TimeoutExpired:
                    node.kill()
                    node.wait()
    return json.loads(out)


def main() -> None:
    argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter,
    ).parse_args()

    # Paths to external utilities.
    git = os.getenv("GIT", "git")

    # If not otherwise specified, get top directory from git.
    topdir = os.getenv("TOPDIR")
    if not topdir:
        topdir = run([git, "rev-parse", "--show-toplevel"]).rstrip()

    # Get input binaries and output file.
    builddir = os.getenv("BUILDDIR", os.path.join(topdir, "build"))
    bindir = os.getenv("BINDIR", os.path.join(builddir, "bin"))
    bitcoind = os.getenv("BITCOIND", os.path.join(bindir, "bitcoind"))
    bitcoincli = os.getenv("BITCOINCLI", os.path.join(bindir, "bitcoin-cli"))
    completionsdir = os.getenv("COMPLETIONSDIR", os.path.join(topdir, "contrib", "completions", "bash"))
    outfile = os.path.join(completionsdir, "bitcoin-cli.bash")

    for binary in (bitcoind, bitcoincli):
        if not os.access(binary, os.X_OK):
            sys.exit(f"{binary} not found or not an executable. "
                     "Build first, or set another build path using the BUILDDIR env variable.")

    # Find the version e.g. v30.99.0-ce771726f3e7, written into the generated file.
    search = re.search(r"v[0-9]\S+", run([bitcoind, "--version"]).splitlines()[0])
    assert search
    version = search.group(0)
    if version.endswith("-dirty"):
        print("WARNING: Binaries were built from a dirty tree.")
        print("A completion file generated from dirty binaries should NOT be committed.")
        print("To properly generate it, please commit your changes (or discard them), rebuild, then run this script again.")
        print()

    bcli_help = run([bitcoincli, "-help"])
    openrpc = get_openrpc(bitcoind, bitcoincli)

    # The generated file must not depend on how bitcoind was configured.
    if not any(m.get("x-bitcoin-category") == "wallet" for m in openrpc.get("methods", [])):
        sys.exit("No wallet RPCs found: bitcoind must be built with the wallet enabled "
                 "(-DENABLE_WALLET=ON).")

    # Generate the whole text first, so that a failure here cannot leave
    # the existing file truncated.
    generated = "\n".join(BashCompletion(openrpc, bcli_help).get_bash(version)) + "\n"

    print(f"Generating {outfile}…")
    os.makedirs(completionsdir, exist_ok=True)
    with open(outfile, "w", encoding="utf-8") as f:
        f.write(generated)


if __name__ == "__main__":
    main()
