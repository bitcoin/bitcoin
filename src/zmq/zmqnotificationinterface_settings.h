// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#ifndef BITCOIN_ZMQ_ZMQNOTIFICATIONINTERFACE_SETTINGS_H
#define BITCOIN_ZMQ_ZMQNOTIFICATIONINTERFACE_SETTINGS_H

#include <common/setting.h>
#include <zmq/zmqabstractnotifier.h>

#include <string>
#include <vector>

namespace settings {

using ZmqPubHashBlock = common::Setting<
    "-zmqpubhashblock=<address>", common::Unused, common::SettingOptions{.legacy = true},
    "Enable publish hash block in <address>">
    ::Category<OptionsCategory::ZMQ>;

using ZmqPubHashTx = common::Setting<
    "-zmqpubhashtx=<address>", common::Unused, common::SettingOptions{.legacy = true},
    "Enable publish hash transaction in <address>">
    ::Category<OptionsCategory::ZMQ>;

using ZmqPubRawBlock = common::Setting<
    "-zmqpubrawblock=<address>", common::Unused, common::SettingOptions{.legacy = true},
    "Enable publish raw block in <address>">
    ::Category<OptionsCategory::ZMQ>;

using ZmqPubRawTx = common::Setting<
    "-zmqpubrawtx=<address>", common::Unused, common::SettingOptions{.legacy = true},
    "Enable publish raw transaction in <address>">
    ::Category<OptionsCategory::ZMQ>;

using ZmqPubSequence = common::Setting<
    "-zmqpubsequence=<address>", common::Unused, common::SettingOptions{.legacy = true},
    "Enable publish hash block and tx sequence in <address>">
    ::Category<OptionsCategory::ZMQ>;

using ZmqPubHashBlockHwm = common::Setting<
    "-zmqpubhashblockhwm=<n>", common::Unused, common::SettingOptions{.legacy = true},
    "Set publish hash block outbound message high water mark (default: %d)">
    ::HelpArgs<CZMQAbstractNotifier::DEFAULT_ZMQ_SNDHWM>
    ::Category<OptionsCategory::ZMQ>;

using ZmqPubHashTxHwm = common::Setting<
    "-zmqpubhashtxhwm=<n>", common::Unused, common::SettingOptions{.legacy = true},
    "Set publish hash transaction outbound message high water mark (default: %d)">
    ::HelpArgs<CZMQAbstractNotifier::DEFAULT_ZMQ_SNDHWM>
    ::Category<OptionsCategory::ZMQ>;

using ZmqPubRawBlockHwm = common::Setting<
    "-zmqpubrawblockhwm=<n>", common::Unused, common::SettingOptions{.legacy = true},
    "Set publish raw block outbound message high water mark (default: %d)">
    ::HelpArgs<CZMQAbstractNotifier::DEFAULT_ZMQ_SNDHWM>
    ::Category<OptionsCategory::ZMQ>;

using ZmqPubRawTxHwm = common::Setting<
    "-zmqpubrawtxhwm=<n>", common::Unused, common::SettingOptions{.legacy = true},
    "Set publish raw transaction outbound message high water mark (default: %d)">
    ::HelpArgs<CZMQAbstractNotifier::DEFAULT_ZMQ_SNDHWM>
    ::Category<OptionsCategory::ZMQ>;

using ZmqPubSequenceHwm = common::Setting<
    "-zmqpubsequencehwm=<n>", common::Unused, common::SettingOptions{.legacy = true},
    "Set publish hash sequence message high water mark (default: %d)">
    ::HelpArgs<CZMQAbstractNotifier::DEFAULT_ZMQ_SNDHWM>
    ::Category<OptionsCategory::ZMQ>;

} // namespace settings

#endif // BITCOIN_ZMQ_ZMQNOTIFICATIONINTERFACE_SETTINGS_H
