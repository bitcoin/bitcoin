// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#ifndef BITCOIN_BITCOIN_TX_SETTINGS_H
#define BITCOIN_BITCOIN_TX_SETTINGS_H

#include <common/setting.h>

#include <string>
#include <vector>

namespace settings {

using Version = common::Setting<
    "-version", bool, common::SettingOptions{.legacy = true},
    "Print version and exit">;

using Create = common::Setting<
    "-create", bool, common::SettingOptions{.legacy = true},
    "Create new, empty TX.">;

using Json = common::Setting<
    "-json", bool, common::SettingOptions{.legacy = true},
    "Select JSON output">;

using TxId = common::Setting<
    "-txid", bool, common::SettingOptions{.legacy = true},
    "Output only the hex-encoded transaction id of the resultant transaction.">;

using DelIn = common::Setting<
    "delin=N", common::Unused, common::SettingOptions{.legacy = true},
    "Delete input N from TX">
    ::Category<OptionsCategory::COMMANDS>;

using DelOut = common::Setting<
    "delout=N", common::Unused, common::SettingOptions{.legacy = true},
    "Delete output N from TX">
    ::Category<OptionsCategory::COMMANDS>;

using In = common::Setting<
    "in=TXID:VOUT[:SEQUENCE_NUMBER]", common::Unused, common::SettingOptions{.legacy = true},
    "Add input to TX">
    ::Category<OptionsCategory::COMMANDS>;

using LockTime = common::Setting<
    "locktime=N", common::Unused, common::SettingOptions{.legacy = true},
    "Set TX lock time to N">
    ::Category<OptionsCategory::COMMANDS>;

using NVersion = common::Setting<
    "nversion=N", common::Unused, common::SettingOptions{.legacy = true},
    "Set TX version to N">
    ::Category<OptionsCategory::COMMANDS>;

using OutAddr = common::Setting<
    "outaddr=VALUE:ADDRESS", common::Unused, common::SettingOptions{.legacy = true},
    "Add address-based output to TX">
    ::Category<OptionsCategory::COMMANDS>;

using OutData = common::Setting<
    "outdata=[VALUE:]DATA", common::Unused, common::SettingOptions{.legacy = true},
    "Add data-based output to TX">
    ::Category<OptionsCategory::COMMANDS>;

using OutMultiSig = common::Setting<
    "outmultisig=VALUE:REQUIRED:PUBKEYS:PUBKEY1:PUBKEY2:....[:FLAGS]", common::Unused, common::SettingOptions{.legacy = true},
    "Add Pay To n-of-m Multi-sig output to TX. n = REQUIRED, m = PUBKEYS. "
        "Optionally add the \"W\" flag to produce a pay-to-witness-script-hash output. "
        "Optionally add the \"S\" flag to wrap the output in a pay-to-script-hash.">
    ::Category<OptionsCategory::COMMANDS>;

using OutPubKey = common::Setting<
    "outpubkey=VALUE:PUBKEY[:FLAGS]", common::Unused, common::SettingOptions{.legacy = true},
    "Add pay-to-pubkey output to TX. "
        "Optionally add the \"W\" flag to produce a pay-to-witness-pubkey-hash output. "
        "Optionally add the \"S\" flag to wrap the output in a pay-to-script-hash.">
    ::Category<OptionsCategory::COMMANDS>;

using OutScript = common::Setting<
    "outscript=VALUE:SCRIPT[:FLAGS]", common::Unused, common::SettingOptions{.legacy = true},
    "Add raw script output to TX. "
        "Optionally add the \"W\" flag to produce a pay-to-witness-script-hash output. "
        "Optionally add the \"S\" flag to wrap the output in a pay-to-script-hash.">
    ::Category<OptionsCategory::COMMANDS>;

using Replaceable = common::Setting<
    "replaceable(=N)", common::Unused, common::SettingOptions{.legacy = true},
    "Sets Replace-By-Fee (RBF) opt-in sequence number for input N. "
        "If N is not provided, the command attempts to opt-in all available inputs for RBF. "
        "If the transaction has no inputs, this option is ignored.">
    ::Category<OptionsCategory::COMMANDS>;

using Sign = common::Setting<
    "sign=SIGHASH-FLAGS", common::Unused, common::SettingOptions{.legacy = true},
    "Add zero or more signatures to transaction. "
        "This command requires JSON registers:"
        "prevtxs=JSON object, "
        "privatekeys=JSON object. "
        "See signrawtransactionwithkey docs for format of sighash flags, JSON objects.">
    ::Category<OptionsCategory::COMMANDS>;

using Load = common::Setting<
    "load=NAME:FILENAME", common::Unused, common::SettingOptions{.legacy = true},
    "Load JSON file FILENAME into register NAME">
    ::Category<OptionsCategory::REGISTER_COMMANDS>;

using Set = common::Setting<
    "set=NAME:JSON-STRING", common::Unused, common::SettingOptions{.legacy = true},
    "Set register NAME to given JSON-STRING">
    ::Category<OptionsCategory::REGISTER_COMMANDS>;

} // namespace settings

#endif // BITCOIN_BITCOIN_TX_SETTINGS_H
