// Copyright (c) 2009-2010 Satoshi Nakamoto
// Copyright (c) 2009-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <bitcoin-build-config.h>
#include <init_settings.h>
#include <wallet/init_settings.h>

#include <common/args.h>
#include <init.h>
#include <interfaces/chain.h>
#include <interfaces/init.h>
#include <interfaces/wallet.h>
#include <net.h>
#include <node/context.h>
#include <node/interface_ui.h>
#include <outputtype.h>
#include <univalue.h>
#include <util/check.h>
#include <util/moneystr.h>
#include <util/translation.h>
#include <wallet/coincontrol.h>
#include <wallet/wallet.h>
#include <walletinitinterface.h>

using node::NodeContext;

namespace wallet {
class WalletInit : public WalletInitInterface
{
public:
    //! Was the wallet component compiled in.
    bool HasWalletSupport() const override {return true;}

    //! Return the wallets help message.
    void AddWalletOptions(ArgsManager& argsman) const override;

    //! Wallets parameter interaction
    bool ParameterInteraction() const override;

    //! Add wallets that should be opened to list of chain clients.
    void Construct(NodeContext& node) const override;
};

void WalletInit::AddWalletOptions(ArgsManager& argsman) const
{
    settings::AddressType::Register(argsman);
    settings::AvoidPartialSpends::Register(argsman);
    settings::ChangeType::Register(argsman);
    settings::ConsolidateFeeRate::Register(argsman);
    settings::DisableWallet::Register(argsman);
    settings::DiscardFee::Register(argsman);

    settings::FallbackFee::Register(argsman);
    settings::KeyPool::Register(argsman);
    settings::MaxApsFee::Register(argsman);
    settings::MaxTxFee::Register(argsman);
    settings::MaxFeeRate::Register(argsman);
    settings::MinTxFee::Register(argsman);
#ifdef ENABLE_EXTERNAL_SIGNER
    settings::Signer::Register(argsman);
#endif
    settings::SpendZeroConfChange::Register(argsman);
    settings::TxConfirmTarget::Register(argsman);
    settings::Wallet::Register(argsman);
    settings::WalletBroadcast::Register(argsman);
    settings::WalletDir::Register(argsman);
#if HAVE_SYSTEM
    settings::WalletNotify::Register(argsman);
#endif
    settings::WalletRbf::Register(argsman);

    settings::UnsafeSqliteSync::Register(argsman);

    settings::WalletRejectLongChains::Register(argsman);
    settings::WalletCrossChain::Register(argsman);
}

bool WalletInit::ParameterInteraction() const
{
    if (settings::DisableWallet::Get(gArgs)) {
        for (const std::string& wallet : settings::Wallet::Get(gArgs)) {
            LogInfo("Parameter interaction: -disablewallet -> ignoring -wallet=%s", wallet);
        }

        return true;
    }

    if (::settings::BlocksOnly::Get(gArgs, DEFAULT_BLOCKSONLY) && gArgs.SoftSetBoolArg("-walletbroadcast", false)) {
        LogInfo("Parameter interaction: -blocksonly=1 -> setting -walletbroadcast=0");
    }

    return true;
}

void WalletInit::Construct(NodeContext& node) const
{
    ArgsManager& args = *Assert(node.args);
    if (settings::DisableWallet::Get(args)) {
        LogInfo("Wallet disabled!");
        return;
    }
    auto wallet_loader = node.init->makeWalletLoader(*node.chain);
    node.wallet_loader = wallet_loader.get();
    node.chain_clients.emplace_back(std::move(wallet_loader));
}
} // namespace wallet

const WalletInitInterface& g_wallet_init_interface = wallet::WalletInit();
