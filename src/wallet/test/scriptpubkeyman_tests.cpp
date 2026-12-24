// Copyright (c) 2020-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <key.h>
#include <key_io.h>
#include <test/util/common.h>
#include <test/util/setup_common.h>
#include <script/solver.h>
#include <wallet/scriptpubkeyman.h>
#include <wallet/wallet.h>
#include <wallet/test/util.h>

#include <boost/test/unit_test.hpp>

namespace wallet {
BOOST_FIXTURE_TEST_SUITE(scriptpubkeyman_tests, BasicTestingSetup)

BOOST_AUTO_TEST_CASE(DescriptorScriptPubKeyManTests)
{
    std::unique_ptr<interfaces::Chain>& chain = m_node.chain;

    CWallet keystore(chain.get(), "", CreateMockableWalletDatabase());
    auto key_scriptpath = GenerateRandomKey();

    // Verify that a SigningProvider for a pubkey is only returned if its corresponding private key is available
    auto key_internal = GenerateRandomKey();
    std::string desc_str = "tr(" + EncodeSecret(key_internal) + ",pk(" + HexStr(key_scriptpath.GetPubKey()) + "))";
    auto spk_man1 = CreateDescriptor(keystore, desc_str, true);
    BOOST_CHECK(spk_man1 != nullptr);
    auto signprov_keypath_spendable = spk_man1->GetSigningProvider(key_internal.GetPubKey());
    BOOST_CHECK(signprov_keypath_spendable != nullptr);

    desc_str = "tr(" + HexStr(XOnlyPubKey::NUMS_H) + ",pk(" + HexStr(key_scriptpath.GetPubKey()) + "))";
    auto spk_man2 = CreateDescriptor(keystore, desc_str, true);
    BOOST_CHECK(spk_man2 != nullptr);
    auto signprov_keypath_nums_h = spk_man2->GetSigningProvider(XOnlyPubKey::NUMS_H.GetEvenCorrespondingCPubKey());
    BOOST_CHECK(signprov_keypath_nums_h == nullptr);
}

BOOST_AUTO_TEST_CASE(desc_spkm_topup_fail)
{
    // Attempting to construct a DescriptorSPKM that cannot be topped up (hardened derivation without private keys)
    // should throw even though it is valid and can be parsed
    CExtKey extkey;
    extkey.SetSeed(std::array<std::byte, 32>{});
    CWallet keystore(m_node.chain.get(), "", CreateMockableWalletDatabase());
    BOOST_CHECK_EXCEPTION(
        CreateDescriptor(keystore, "wpkh(" + EncodeExtPubKey(extkey.Neuter()) + "/*h)", /*success=*/true),
        std::runtime_error, HasReason("Could not top up scriptPubKeys"));
}

BOOST_AUTO_TEST_CASE(solving_descriptor)
{
    const std::string a{"03a34b99f22c790c4e36b2b3c2c35a36db06226e41c692fc82b8b56ac1c540c5bd"};
    const std::string b{"02c6047f9441ed7d6d3045406e95c07cd85c778e4b8cef3ca7abac09b95c709ee5"};
    const std::string x{a.substr(2)};
    const std::string y{b.substr(2)};
    const std::string xpub{"xpub6ERApfZwUNrhLCkDtcHTcxd75RbzS1ed54G1LkBUHQVHQKqhMkhgbmJbZRkrgZw4koxb5JaHWkY4ALHY2grBGRjaDMzQLcgJvLJuZZvRcEL/*"};
    const std::string multi{"multi(1," + a + "," + b + ")"};
    // and_v() is grouped differently when inferred
    const std::string miniscript{"and_v(v:pk(" + a + "),and_v(v:pk(" + b + "),older(5)))"};
    const std::string yy{"{pk(" + y + "),pk(" + y + ")}"};

    // Descriptors, and whether they are expected to be used for their scripts as they are
    const std::vector<std::pair<std::string, bool>> descriptors{
        {"pk(" + a + ")", true},
        {"pkh(" + a + ")", true},
        {"wpkh(" + a + ")", true},
        {"wpkh(" + xpub + ")", true},
        {multi, true},
        {"sorted" + multi, true},
        {"sh(pk(" + a + "))", true},
        {"sh(pkh(" + a + "))", true},
        {"sh(wpkh(" + a + "))", true},
        {"sh(sorted" + multi + ")", true},
        {"sh(wsh(sorted" + multi + "))", true},
        {"wsh(pkh(" + a + "))", true},
        {"wsh(sorted" + multi + ")", true},
        {"wsh(" + miniscript + ")", true},
        {"tr(" + x + ")", true},
        {"tr(" + x + ",sortedmulti_a(1," + x + "," + y + "))", true},
        {"tr(musig(" + a + "," + b + "))", true},
        {"tr(" + x + ",{" + yy + "," + yy + "})", true}, // Inferred as rawtr()
        {"rawtr(" + x + ")", true},
        {"combo(" + a + ")", false},
        {"addr(1BvBMSEYstWetqTFn5Au4m4GFg7xJaNVN2)", false}, // P2PKH
        {"addr(bc1p0xlxvlhemja6c4dqv22uapctqupfhlxm9h8z3k2e72q4k9hcz7vqzk5jj0)", false}, // P2TR
        {"raw(21" + a + "ac)", false}, // P2PK
        {"raw(5121" + a + "51ae)", false}, // Bare multisig
        {"raw(5120" + x + ")", false}, // P2TR
        {"raw(51)", false},
    };

    for (const auto& [desc_str, use_original] : descriptors) {
        BOOST_TEST_CONTEXT(desc_str) {
            CWallet wallet{m_node.chain.get(), "", CreateMockableWalletDatabase()};
            const auto& spkm{*Assert(CreateDescriptor(wallet, desc_str, /*success=*/true))};
            const auto original{WITH_LOCK(spkm.cs_desc_man, return spkm.GetWalletDescriptor().descriptor)};

            BOOST_CHECK(!spkm.GetSolvingDescriptor(CScript{} << OP_RETURN)); // Not ours
            const auto scripts{spkm.GetScriptPubKeys()};
            BOOST_CHECK(!scripts.empty());
            for (const CScript& script : scripts) {
                const auto desc{spkm.GetSolvingDescriptor(script)};
                BOOST_REQUIRE(desc);
                BOOST_CHECK_EQUAL(desc == original, use_original);
                BOOST_CHECK(desc == spkm.GetSolvingDescriptor(script)); // Cached
                BOOST_CHECK(desc == wallet.GetSolvingDescriptor(script));

                // Everything that affects the input size must match the inferred descriptor
                const auto inferred{InferDescriptor(script, *Assert(spkm.GetSolvingProvider(script)))};
                BOOST_CHECK(desc->MaxSatisfactionWeight(true) == inferred->MaxSatisfactionWeight(true));
                BOOST_CHECK(desc->MaxSatisfactionWeight(false) == inferred->MaxSatisfactionWeight(false));
                BOOST_CHECK(desc->MaxSatisfactionElems() == inferred->MaxSatisfactionElems());
                BOOST_CHECK(desc->GetOutputType() == inferred->GetOutputType());
                BOOST_CHECK_EQUAL(desc->IsSolvable(), inferred->IsSolvable());
                // The size is known if and only if the script is solvable
                BOOST_CHECK_EQUAL(desc->IsSolvable(), desc->MaxSatisfactionWeight(true).has_value());
                BOOST_CHECK_EQUAL(desc->IsSolvable(), desc->MaxSatisfactionElems().has_value());
            }
        }
    }
}

BOOST_AUTO_TEST_SUITE_END()
} // namespace wallet
