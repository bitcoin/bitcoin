// Copyright (c) 2024-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_TEST_FUZZ_UTIL_WALLET_H
#define BITCOIN_TEST_FUZZ_UTIL_WALLET_H

#include <outputtype.h>
#include <policy/policy.h>
#include <test/fuzz/FuzzedDataProvider.h>
#include <test/fuzz/fuzz.h>
#include <test/fuzz/util.h>
#include <util/check.h>
#include <wallet/coincontrol.h>
#include <wallet/fees.h>
#include <wallet/scriptpubkeyman.h>
#include <wallet/spend.h>
#include <wallet/test/util.h>
#include <wallet/wallet.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace wallet {

/**
 * Wraps a descriptor wallet for fuzzing.
 */
struct FuzzedWallet {
    static constexpr size_t DESTINATION_POOL_SIZE{16};
    static constexpr size_t SPARE_CHANGE_KEYS{2};

    std::shared_ptr<CWallet> wallet;

    FuzzedWallet(interfaces::Chain& chain, const std::string& name, const std::string& seed_insecure)
    {
        Build(chain, name, seed_insecure);
    }

    void Reset()
    {
        m_cursors.fill(0);
        m_change_cursors.fill(0);
        for (DescriptorScriptPubKeyMan* spkm : m_internal_spkms) {
            int64_t next{spkm->GetEndRange() - static_cast<int64_t>(spkm->GetKeyPoolSize())};
            while (next > static_cast<int64_t>(DESTINATION_POOL_SIZE)) {
                spkm->ReturnDestination(--next, /*internal=*/true, CTxDestination{});
            }
        }
        {
            LOCK(wallet->cs_wallet);
            wallet->ClearInMemoryTxStateForTest();
            assert(wallet->mapWallet.empty());
            assert(wallet->GetTXOs().empty());
        }
    }

    CTxDestination GetDestination(FuzzedDataProvider& fuzzed_data_provider)
    {
        const auto type{fuzzed_data_provider.PickValueInArray(OUTPUT_TYPES)};
        const bool external{fuzzed_data_provider.ConsumeBool()};
        const size_t i{TypeIndex(type)};
        auto& pool{external ? m_dests : m_change_dests};
        auto& cursor{external ? m_cursors.at(i) : m_change_cursors.at(i)};
        const CTxDestination& dest{pool.at(i).at(cursor % DESTINATION_POOL_SIZE)};
        ++cursor;
        return dest;
    }

    CScript GetScriptPubKey(FuzzedDataProvider& fuzzed_data_provider) { return GetScriptForDestination(GetDestination(fuzzed_data_provider)); }

    int64_t RangeTotal() const
    {
        int64_t total{0};
        for (const DescriptorScriptPubKeyMan* spkm : m_spkms) total += spkm->GetEndRange();
        return total;
    }

private:
    using DestinationPool = std::array<std::vector<CTxDestination>, OUTPUT_TYPES.size()>;
    using PoolCursors = std::array<size_t, OUTPUT_TYPES.size()>;

    DestinationPool m_dests;
    DestinationPool m_change_dests;
    PoolCursors m_cursors{};
    PoolCursors m_change_cursors{};

    static size_t TypeIndex(OutputType type)
    {
        for (size_t i = 0; i < OUTPUT_TYPES.size(); ++i) {
            if (OUTPUT_TYPES.at(i) == type) return i;
        }
        AssertUnreachable();
    }

    std::vector<DescriptorScriptPubKeyMan*> m_spkms;
    std::vector<DescriptorScriptPubKeyMan*> m_internal_spkms;

    void Build(interfaces::Chain& chain, const std::string& name, const std::string& seed_insecure)
    {
        wallet = std::make_shared<CWallet>(&chain, name, CreateMockableWalletDatabase());
        {
            LOCK(wallet->cs_wallet);
            wallet->SetWalletFlag(WALLET_FLAG_DESCRIPTORS);
            auto height{*Assert(chain.getHeight())};
            wallet->SetLastBlockProcessed(height, chain.getBlockHash(height));
        }
        wallet->m_keypool_size = 1; // Avoid timeout in TopUp()
        assert(wallet->IsWalletFlagSet(WALLET_FLAG_DESCRIPTORS));
        ImportDescriptors(seed_insecure);
        PrecomputeDestinations();
        // Pre-top-up spare change keys so CreateTransaction() reservations never
        // expand descriptor ranges or trigger key derivation during fuzz inputs.
        for (DescriptorScriptPubKeyMan* spkm : m_internal_spkms) {
            assert(spkm->TopUp(SPARE_CHANGE_KEYS));
        }
        // Pre-warm DescriptorScriptPubKeyMan::m_map_signing_providers so lookups
        // hit the cache deterministically on every input.
        for (DescriptorScriptPubKeyMan* spkm : m_spkms) {
            for (const CScript& spk : spkm->GetScriptPubKeys()) {
                Assert(spkm->GetSolvingProvider(spk));
            }
        }
        {
            LOCK(wallet->cs_wallet);
            wallet->ClearInMemoryTxStateForTest();
        }
    }

    void ImportDescriptors(const std::string& seed_insecure)
    {
        const std::vector<std::string> DESCS{
            "pkh(%s/%s/*)",
            "sh(wpkh(%s/%s/*))",
            "tr(%s/%s/*)",
            "wpkh(%s/%s/*)",
        };

        for (const std::string& desc_fmt : DESCS) {
            for (bool internal : {true, false}) {
                const auto descriptor{strprintf(tfm::RuntimeFormat{desc_fmt}, "[5aa9973a/66h/4h/2h]" + seed_insecure, int{internal})};

                FlatSigningProvider keys;
                std::string error;
                auto parsed_desc = std::move(Parse(descriptor, keys, error, /*require_checksum=*/false).at(0));
                assert(parsed_desc);
                assert(error.empty());
                assert(parsed_desc->IsRange());
                assert(parsed_desc->IsSingleType());
                assert(!keys.keys.empty());
                WalletDescriptor w_desc{std::move(parsed_desc), /*creation_time=*/0, /*range_start=*/0, /*range_end=*/1, /*next_index=*/0};
                assert(!wallet->GetDescriptorScriptPubKeyMan(w_desc));
                LOCK(wallet->cs_wallet);
                auto& spk_manager = Assert(wallet->AddWalletDescriptor(w_desc, keys, /*label=*/"", internal))->get();
                wallet->AddActiveScriptPubKeyMan(spk_manager.GetID(), *Assert(w_desc.descriptor->GetOutputType()), internal);
                m_spkms.push_back(&spk_manager);
                if (internal) m_internal_spkms.push_back(&spk_manager);
            }
        }
    }

    void PrecomputeDestinations()
    {
        for (size_t i = 0; i < OUTPUT_TYPES.size(); ++i) {
            const OutputType type{OUTPUT_TYPES.at(i)};
            for (size_t j = 0; j < DESTINATION_POOL_SIZE; ++j) {
                m_dests.at(i).push_back(*Assert(wallet->GetNewDestination(type, "")));
                m_change_dests.at(i).push_back(*Assert(wallet->GetNewChangeDestination(type)));
            }
        }
    }
};
} // namespace wallet

#endif // BITCOIN_TEST_FUZZ_UTIL_WALLET_H
