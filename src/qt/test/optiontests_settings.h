// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#ifndef BITCOIN_QT_TEST_OPTIONTESTS_SETTINGS_H
#define BITCOIN_QT_TEST_OPTIONTESTS_SETTINGS_H

#include <common/setting.h>

#include <string>
#include <vector>

namespace settings {

using Listen = common::Setting<
    "-listen", bool, common::SettingOptions{.legacy = true}>;

using ListenOnion = common::Setting<
    "-listenonion", bool, common::SettingOptions{.legacy = true}>;

} // namespace settings

#endif // BITCOIN_QT_TEST_OPTIONTESTS_SETTINGS_H
