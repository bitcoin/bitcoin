#!/usr/bin/env python3
# Copyright (c) 2018-present The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Test RPC help output."""

from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import assert_equal, assert_raises, assert_raises_rpc_error

from collections import defaultdict
import json
import os
import re
import shlex


JSON_TYPES = {
    "array": (list,),
    "boolean": (bool,),
    "integer": (int,),
    "number": (int, float),
    "object": (dict,),
    "string": (str,),
}


def parse_string(s):
    assert_equal(s[0], '"')
    assert_equal(s[-1], '"')
    return s[1:-1]

def process_mapping(fname):
    """Find and parse conversion table in implementation file `fname`."""
    cmds = []
    string_params = []
    in_rpcs = False
    with open(fname, "r") as f:
        for line in f:
            line = line.rstrip()
            if not in_rpcs:
                if re.match(r'static const CRPCConvertParam vRPCConvertParams\[] =', line):
                    in_rpcs = True
            else:
                if line.startswith('};'):
                    in_rpcs = False
                elif '{' in line and '"' in line:
                    # Match lines with ParamFormat::STRING
                    m_string = re.search(r'{ *("[^"]*") *, *([0-9]+) *, *("[^"]*") *, *ParamFormat::STRING *},?', line)
                    if m_string:
                        name = parse_string(m_string.group(1))
                        idx = int(m_string.group(2))
                        argname = parse_string(m_string.group(3))
                        string_params.append((name, idx, argname))
                        continue

                    # Match lines with ParamFormat::JSON and ParamFormat::JSON_OR_STRING
                    m_json = re.search(r'{ *("[^"]*") *, *([0-9]+) *, *("[^"]*") *(?:, *ParamFormat::(JSON_OR_STRING|JSON))? *},?', line)
                    if m_json:
                        name = parse_string(m_json.group(1))
                        idx = int(m_json.group(2))
                        argname = parse_string(m_json.group(3))
                        cmds.append((name, idx, argname))

    assert not in_rpcs
    return cmds, string_params


def example_type_errors(example, methods):
    """Check argument types without executing examples that contain placeholders or change state."""
    method = example["method"]
    params = methods[method]
    values = example["params"]
    if isinstance(values, dict):
        # Named arguments can also be passed as individual fields of an options object.
        schemas = {p["name"]: p["schema"] for p in params}
        for param in params:
            for name, schema in param["schema"].get("properties", {}).items():
                schemas.setdefault(name, schema)
        arguments = ((name, value, schemas[name]) for name, value in values.items())
    else:
        assert len(values) <= len(params), f"Too many arguments in {example}"
        arguments = ((param["name"], value, param["schema"]) for param, value in zip(params, values))

    for name, value, schema in arguments:
        types = [option.get("type") for option in schema.get("oneOf", [schema])]
        # Skip null placeholders and schemas without a type constraint.
        if None in types or value is None:
            continue
        # Use exact types because bool is a subclass of int in Python.
        if not any(type(value) in JSON_TYPES[kind] for kind in types):
            yield f"{method}.{name} expects {' or '.join(types)}, got {type(value).__name__}"


class HelpRpcTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 1
        self.uses_wallet = None

    def run_test(self):
        self.test_client_conversion_table()
        self.test_client_string_conversion_table()
        self.test_categories()
        self.dump_help()
        if self.is_wallet_compiled():
            self.wallet_help()

    def test_client_conversion_table(self):
        file_conversion_table = os.path.join(self.config["environment"]["SRCDIR"], 'src', 'rpc', 'client.cpp')
        mapping_client, _ = process_mapping(file_conversion_table)
        # Ignore echojson in client table
        mapping_client = [m for m in mapping_client if m[0] != 'echojson']

        mapping_server = self.nodes[0].help("dump_all_command_conversions")
        # Filter all RPCs whether they need conversion
        mapping_server_conversion = [tuple(m[:3]) for m in mapping_server if not m[3]]

        # Only check if all RPC methods have been compiled (i.e. wallet is enabled)
        if self.is_wallet_compiled() and sorted(mapping_client) != sorted(mapping_server_conversion):
            raise AssertionError("RPC client conversion table ({}) and RPC server named arguments mismatch!\n{}".format(
                file_conversion_table,
                set(mapping_client).symmetric_difference(mapping_server_conversion),
            ))

        # Check for conversion difference by argument name.
        # It is preferable for API consistency that arguments with the same name
        # have the same conversion, so bin by argument name.
        all_methods_by_argname = defaultdict(list)
        converts_by_argname = defaultdict(list)
        for m in mapping_server:
            all_methods_by_argname[m[2]].append(m[0])
            converts_by_argname[m[2]].append(m[3])

        for argname, convert in converts_by_argname.items():
            if all(convert) != any(convert):
                # Only allow dummy and psbt to fail consistency check
                assert argname in ['dummy', "psbt"], ('WARNING: conversion mismatch for argument named %s (%s)' % (argname, list(zip(all_methods_by_argname[argname], converts_by_argname[argname]))))

    def test_client_string_conversion_table(self):
        file_conversion_table = os.path.join(self.config["environment"]["SRCDIR"], 'src', 'rpc', 'client.cpp')
        _, string_params_client = process_mapping(file_conversion_table)
        mapping_server = self.nodes[0].help("dump_all_command_conversions")
        server_tuples = {tuple(m[:3]) for m in mapping_server}

        # Filter string parameters based on wallet compilation status
        if self.is_wallet_compiled():
            # Check that every entry in string parameters exists on the server
            stale_entries = [entry for entry in string_params_client if entry not in server_tuples]
            if stale_entries:
                raise AssertionError(f"String parameters contains entries not present on the server: {stale_entries}")
            filtered_string_params = string_params_client
        else:
            available_string_params = [entry for entry in string_params_client if entry in server_tuples]
            filtered_string_params = available_string_params

        # Validate that all entries are legitimate server parameters
        server_method_param_tuples = {(m[0], m[1], m[2]) for m in mapping_server}
        invalid_entries = [entry for entry in filtered_string_params if entry not in server_method_param_tuples]
        if invalid_entries:
            raise AssertionError(f"String parameters contains invalid entries: {invalid_entries}")

    def test_categories(self):
        node = self.nodes[0]

        # wrong argument count
        assert_raises_rpc_error(-1, 'help', node.help, 'foo', 'bar')

        # invalid argument
        if not self.options.usecli:
            assert_raises_rpc_error(-3, "JSON value of type number is not of expected type string", node.help, 0)

        # help of unknown command
        assert_equal(node.help('foo'), 'help: unknown command: foo')

        # command titles
        titles = [line[3:-3] for line in node.help().splitlines() if line.startswith('==')]

        components = ['Blockchain', 'Control', 'Mining', 'Network', 'Rawtransactions', 'Util']

        if self.is_wallet_compiled():
            components.append('Wallet')

        if self.is_external_signer_compiled():
            components.append('Signer')

        if self.is_zmq_compiled():
            components.append('Zmq')

        assert_equal(titles, sorted(components))

    def dump_help(self):
        dump_dir = os.path.join(self.options.tmpdir, 'rpc_help_dump')
        os.mkdir(dump_dir)
        cli_examples = ("joinpsbts", "simulaterawtransaction")
        errors = []
        methods = {m["name"]: m["params"] for m in self.nodes[0].getopenrpcinfo(True)["methods"]}
        calls = [line.split(' ', 1)[0] for line in self.nodes[0].help().splitlines() if line and not line.startswith('==')]
        for call in calls:
            help_text = self.nodes[0].help(call)
            with open(os.path.join(dump_dir, call), 'w') as f:
                # Make sure the node can generate the help at runtime without crashing
                f.write(help_text)
            if call in cli_examples:
                prefix = f"> bitcoin-cli {call} "
                args = next(line.removeprefix(prefix) for line in help_text.splitlines() if line.startswith(prefix))
                [arg] = shlex.split(args)
                assert_raises(json.JSONDecodeError, json.loads, arg)  # TODO: Pass a single JSON array through the shell.

            # Check the JSON syntax and argument types in curl examples.
            for match in re.finditer(r"--data-binary '(.*)' -H", help_text):
                payload = match.group(1)
                try:
                    example = json.loads(payload)
                except json.JSONDecodeError as e:
                    raise AssertionError(f"HelpExampleRpc for '{call}' is not valid JSON: {payload!r}\n{e}")
                errors.extend(example_type_errors(example, methods))
        expected = [
            "gettxspendingprevout.outputs expects array, got str",  # TODO: Pass the outpoints as an array.
            "createrawtransaction.inputs expects array, got str",  # TODO: Pass the inputs as an array.
            "createrawtransaction.outputs expects array or object, got str",  # TODO: Pass the address output as an array.
            "createrawtransaction.inputs expects array, got str",  # TODO: Pass the inputs as an array.
            "createrawtransaction.outputs expects array or object, got str",  # TODO: Pass the data output as an array.
            "signrawtransactionwithkey.privkeys expects array, got str",  # TODO: Pass the keys as an array.
            "deriveaddresses.range expects number or array, got str",  # TODO: Pass the range as an array.
        ]
        if self.is_wallet_compiled():
            expected.extend([
                "derivehdkey.private expects boolean, got str",  # TODO: Pass a JSON boolean.
                "gethdkeys.active_only expects boolean, got str",  # TODO: Pass a JSON boolean.
                "gethdkeys.private expects boolean, got str",  # TODO: Pass a JSON boolean.
                "lockunspent.transactions expects array, got str",  # TODO: Pass the outpoints as an array.
            ])
        assert_equal(errors, expected)

    def wallet_help(self):
        assert 'getnewaddress ( "label" "address_type" )' in self.nodes[0].help('getnewaddress')
        self.restart_node(0, extra_args=['-nowallet=1'])
        assert 'getnewaddress ( "label" "address_type" )' in self.nodes[0].help('getnewaddress')

if __name__ == '__main__':
    HelpRpcTest(__file__).main()
