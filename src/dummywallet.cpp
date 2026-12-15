// Copyright (c) 2018-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <common/args.h>
#include <dummywallet_settings.h>
#include <util/log.h>
#include <walletinitinterface.h>

class ArgsManager;

namespace interfaces {
class Chain;
class Handler;
class Wallet;
class WalletLoader;
}

class DummyWalletInit : public WalletInitInterface {
public:

    bool HasWalletSupport() const override {return false;}
    void AddWalletOptions(ArgsManager& argsman) const override;
    bool ParameterInteraction() const override {return true;}
    void Construct(node::NodeContext& node) const override { LogInfo("No wallet support compiled in!"); }
};

void DummyWalletInit::AddWalletOptions(ArgsManager& argsman) const
{
    settings::DisableWalletHidden::Register(argsman);
    settings::WalletHidden::Register(argsman);
    settings::AddressTypeHidden::Register(argsman);
    settings::AvoidPartialSpendsHidden::Register(argsman);
    settings::ChangeTypeHidden::Register(argsman);
    settings::ConsolidateFeeRateHidden::Register(argsman);
    settings::DiscardFeeHidden::Register(argsman);
    settings::FallbackFeeHidden::Register(argsman);
    settings::KeyPoolHidden::Register(argsman);
    settings::MaxApsFeeHidden::Register(argsman);
    settings::MaxTxFeeHidden::Register(argsman);
    settings::MaxFeeRateHidden::Register(argsman);
    settings::MinTxFeeHidden::Register(argsman);
    settings::SignerHidden::Register(argsman);
    settings::SpendZeroConfChangeHidden::Register(argsman);
    settings::TxConfirmTargetHidden::Register(argsman);
    settings::WalletBroadcastHidden::Register(argsman);
    settings::WalletDirHidden::Register(argsman);
    settings::WalletNotifyHidden::Register(argsman);
    settings::WalletRbfHidden::Register(argsman);
    settings::WalletRejectLongChainsHidden::Register(argsman);
    settings::WalletCrossChainHidden::Register(argsman);
    settings::UnsafeSqliteSyncHidden::Register(argsman);
}

const WalletInitInterface& g_wallet_init_interface = DummyWalletInit();

namespace interfaces {

// Whether or not this returns depends on the build config.
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-noreturn"
#endif

std::unique_ptr<WalletLoader> MakeWalletLoader(Chain& chain, ArgsManager& args)
{
    throw std::logic_error("Wallet function called in non-wallet build.");
}

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

} // namespace interfaces
