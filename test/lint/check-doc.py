#!/usr/bin/env python3
# Copyright (c) 2015-present The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

'''
This checks if all command line args are documented.
Return value is 0 to indicate no error.
'''

from subprocess import check_output
import os
import re

# Settings can be registered and retrieved either by calling ArgsManager methods
# with the setting name, or through Setting types declared in settings
# namespaces in _settings.h files. Both forms can be used in the same program,
# so both are checked, after mapping Setting types to setting names.
REGEX_ARG = r'\b(?:GetArg|GetArgs|GetBoolArg|GetIntArg|GetPathArg|IsArgSet|get_net)(?:<[^()]*>)?\("(-[^"]+)"'
REGEX_DOC = r'AddArg\("(-[^"=]+?)(?:=|")'
# Declaration of a Setting type, capturing the type name and the setting name.
# The name may have no leading dash, as for bitcoin-tx commands. The summary
# can also be a constant, captured in the third group.
REGEX_SETTING = r'\busing (\w+) = common::Setting<\s*(?:"([^"=(]+)|(\w+),)'
# Definition of a constant used as a Setting summary in place of a literal.
REGEX_SUMMARY_CONSTANT = r'\bconstexpr char {}\[\]\{{"([^"=(]+)'
# Retrieval through Get() or Value(), directly or through an As<T> accessor.
REGEX_SETTING_ARG = r'\bsettings::(\w+)::(?:As\w*(?:<[^()]*>)?::)?(?:Get|Value)\('
REGEX_SETTING_DOC = r'\bsettings::(\w+)(?:::Hidden)?::Register\('
CMD_ROOT_DIR = "src"
CMD_GREP = r"git grep --perl-regexp '{}' -- {}"
CMD_GREP_WALLET_ARGS = r"git grep --function-context 'void WalletInit::AddWalletOptions' -- {}".format(CMD_ROOT_DIR)
CMD_GREP_WALLET_HIDDEN_ARGS = r"git grep --function-context 'void DummyWalletInit::AddWalletOptions' -- {}".format(CMD_ROOT_DIR)
# list unsupported, deprecated and duplicate args as they need no documentation
SET_DOC_OPTIONAL = set(['-h', '-?', '-dbcrashratio', '-forcecompactdb', '-ipcconnect', '-ipcchild'])


def grep(regex, exclude_tests=False):
    cmd = CMD_GREP.format(regex, CMD_ROOT_DIR) + (" ':(exclude)src/test/'" if exclude_tests else "")
    return check_output(cmd + " || true", shell=True, text=True)


def setting_names():
    """Return map of Setting type name -> set of setting names it is declared
    with. The same type name can be declared in more than one _settings.h
    file, for programs that have a setting in common."""
    names = {}
    for path in check_output("git ls-files -- '{}/*_settings.h'".format(CMD_ROOT_DIR), shell=True, text=True).splitlines():
        with open(path, encoding="utf8") as f:
            for type_name, setting_name, constant in re.findall(REGEX_SETTING, f.read()):
                if constant:
                    # The summary is a constant, not a literal. Look up the
                    # values it is defined with.
                    for value in set(re.findall(REGEX_SUMMARY_CONSTANT.format(constant), grep(REGEX_SUMMARY_CONSTANT.format(constant)))):
                        names.setdefault(type_name, set()).add(value)
                    assert type_name in names, "No definition found for {} used by settings::{}".format(constant, type_name)
                else:
                    names.setdefault(type_name, set()).add(setting_name)
    return names


def find_args(text, regex, setting_regex, names):
    """Return setting names found in text, from ArgsManager calls matching
    regex and Setting type uses matching setting_regex."""
    args = set(re.findall(regex, text))
    for type_name in re.findall(setting_regex, text):
        assert type_name in names, "No declaration found for settings::{}".format(type_name)
        args.update(names[type_name])
    return args


def lint_missing_argument_documentation():
    names = setting_names()
    used = grep(REGEX_ARG, exclude_tests=True) + grep(REGEX_SETTING_ARG, exclude_tests=True)
    docd = grep(REGEX_DOC) + grep(REGEX_SETTING_DOC)

    args_used = find_args(used, REGEX_ARG, REGEX_SETTING_ARG, names)
    args_docd = find_args(docd, REGEX_DOC, REGEX_SETTING_DOC, names).union(SET_DOC_OPTIONAL)
    args_need_doc = args_used.difference(args_docd)
    args_unknown = args_docd.difference(args_used)

    print("Args used        : {}".format(len(args_used)))
    print("Args documented  : {}".format(len(args_docd)))
    print("Args undocumented: {}".format(len(args_need_doc)))
    print(sorted(args_need_doc))
    print("Args unknown     : {}".format(len(args_unknown)))
    print(sorted(args_unknown))

    assert 0 == len(args_need_doc), "Please document the following arguments: {}".format(args_need_doc)


def lint_missing_hidden_wallet_args():
    names = setting_names()
    wallet_args = check_output(CMD_GREP_WALLET_ARGS, shell=True, text=True)
    wallet_hidden_args = check_output(CMD_GREP_WALLET_HIDDEN_ARGS, shell=True, text=True)

    wallet_args = find_args(wallet_args, REGEX_DOC, REGEX_SETTING_DOC, names)
    wallet_hidden_args = find_args(wallet_hidden_args, r'    "([^"=]+)', REGEX_SETTING_DOC, names)

    hidden_missing = wallet_args.difference(wallet_hidden_args)
    if hidden_missing:
        assert 0, "Please add {} to the hidden args in DummyWalletInit::AddWalletOptions".format(hidden_missing)


def main():
    os.chdir(check_output(["git", "rev-parse", "--show-toplevel"], text=True).rstrip("\n"))
    lint_missing_argument_documentation()
    lint_missing_hidden_wallet_args()


if __name__ == "__main__":
    main()
