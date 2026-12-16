// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#ifndef BITCOIN_CHAINPARAMSBASE_SETTINGS_H
#define BITCOIN_CHAINPARAMSBASE_SETTINGS_H

#include <common/setting.h>

#include <string>
#include <vector>

namespace settings {

using SignetSeedNode = common::Setting<
    "-signetseednode", std::vector<std::string>, common::SettingOptions{.legacy = true, .allow_disabled = false},
    "Specify a seed node for the signet network, in the hostname[:port] format, e.g. sig.net:1234 (may be used multiple times to specify multiple seed nodes; defaults to the global default signet test network seed node(s))">
    ::Category<OptionsCategory::CHAINPARAMS>;

} // namespace settings

#endif // BITCOIN_CHAINPARAMSBASE_SETTINGS_H
