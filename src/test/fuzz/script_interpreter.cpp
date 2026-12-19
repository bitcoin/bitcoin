// Copyright (c) 2020-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <hash.h>
#include <primitives/transaction.h>
#include <primitives/transaction_identifier.h>
#include <pubkey.h>
#include <script/interpreter.h>
#include <script/script.h>
#include <script/script_error.h>
#include <test/fuzz/FuzzedDataProvider.h>
#include <test/fuzz/fuzz.h>
#include <test/fuzz/util.h>
#include <uint256.h>
#include <util/check.h>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <vector>

bool CastToBool(const std::vector<unsigned char>& vch);

FUZZ_TARGET(script_interpreter)
{
    FuzzedDataProvider fuzzed_data_provider(buffer.data(), buffer.size());
    {
        const CScript script_code = ConsumeScript(fuzzed_data_provider);
        const std::optional<CMutableTransaction> mtx = ConsumeDeserializable<CMutableTransaction>(fuzzed_data_provider, TX_WITH_WITNESS);
        if (mtx) {
            const CTransaction tx_to{*mtx};
            const unsigned int in = fuzzed_data_provider.ConsumeIntegral<unsigned int>();
            if (in < tx_to.vin.size()) {
                auto n_hash_type = fuzzed_data_provider.ConsumeIntegral<int>();
                auto amount = ConsumeMoney(fuzzed_data_provider);
                auto sigversion = fuzzed_data_provider.PickValueInArray({SigVersion::BASE, SigVersion::WITNESS_V0});
                (void)SignatureHash(script_code, tx_to, in, n_hash_type, amount, sigversion, nullptr);
                const std::optional<CMutableTransaction> mtx_precomputed = ConsumeDeserializable<CMutableTransaction>(fuzzed_data_provider, TX_WITH_WITNESS);
                if (mtx_precomputed) {
                    const CTransaction tx_precomputed{*mtx_precomputed};
                    const PrecomputedTransactionData precomputed_transaction_data{tx_precomputed};
                    n_hash_type = fuzzed_data_provider.ConsumeIntegral<int>();
                    amount = ConsumeMoney(fuzzed_data_provider);
                    sigversion = fuzzed_data_provider.PickValueInArray({SigVersion::BASE, SigVersion::WITNESS_V0});
                    (void)SignatureHash(script_code, tx_to, in, n_hash_type, amount, sigversion, &precomputed_transaction_data);
                }
            }
        }
    }
    {
        (void)CastToBool(ConsumeRandomLengthByteVector(fuzzed_data_provider));
    }
}

/** Differential fuzzing for SignatureHash with and without cache. */
FUZZ_TARGET(sighash_cache)
{
    FuzzedDataProvider provider(buffer.data(), buffer.size());

    // Get inputs to the sighash function that won't change across types.
    const auto scriptcode{ConsumeScript(provider)};
    const auto tx{ConsumeTransaction(provider, std::nullopt)};
    if (tx.vin.empty()) return;
    const auto in_index{provider.ConsumeIntegralInRange<uint32_t>(0, tx.vin.size() - 1)};
    const auto amount{ConsumeMoney(provider)};
    const auto sigversion{(SigVersion)provider.ConsumeIntegralInRange(0, 1)};

    // Check the sighash function will give the same result for 100 fuzzer-generated hash types whether or not a cache is
    // provided. The cache is conserved across types to exercise cache hits.
    SigHashCache sighash_cache{};
    for (int i{0}; i < 100; ++i) {
        const auto hash_type{((i & 2) == 0) ? provider.ConsumeIntegral<int8_t>() : provider.ConsumeIntegral<int32_t>()};
        const auto nocache_res{SignatureHash(scriptcode, tx, in_index, hash_type, amount, sigversion)};
        const auto cache_res{SignatureHash(scriptcode, tx, in_index, hash_type, amount, sigversion, nullptr, &sighash_cache)};
        Assert(nocache_res == cache_res);
    }
}

namespace {
/** Mocked checker that deterministically accepts half of signatures. */
class MockSchnorrChecker : public MutableTransactionSignatureChecker
{
public:
    using MutableTransactionSignatureChecker::MutableTransactionSignatureChecker;

protected:
    bool VerifySchnorrSignature(std::span<const unsigned char> sig, const XOnlyPubKey& pubkey, const uint256& sighash) const override
    {
        const uint256 hash{(HashWriter{} << sig << pubkey << sighash).GetSHA256()};
        return hash.data()[0] & 1;
    }
};

/** Mocked checker that forwards to another checker with the signature cache emptied, so that every check is verified. */
class NoSigCacheChecker : public DeferringSignatureChecker
{
public:
    using DeferringSignatureChecker::DeferringSignatureChecker;

    bool CheckSchnorrSignature(std::span<const unsigned char> sig, std::span<const unsigned char> pubkey, SigVersion sigversion, ScriptExecutionData& execdata, ScriptError* serror = nullptr) const override
    {
        execdata.m_verified_sigs.clear();
        return m_checker.CheckSchnorrSignature(sig, pubkey, sigversion, execdata, serror);
    }
};
} // namespace

/** Assert that Tapscript evaluates the same with and without the per-execution identical-signature cache. */
FUZZ_TARGET(tapscript_minicache)
{
    // Few distinct keys and signatures, so that checks collide. The mock checker decides which are valid. Only the
    // three signature opcodes reach the checker and only OP_CODESEPARATOR changes the execution data. No opcode can
    // produce a signature, so the others only matter for routing stack items, which the subset here covers.
    static const std::vector<CScript> alphabet{[&] {
        const std::vector<unsigned char> pk0(32, 0x01), pk1(32, 0x02);
        // 64-byte signature whose R and s halves are filled with the given bytes.
        const auto sig = [](unsigned char r_byte, unsigned char s_byte) {
            std::vector<unsigned char> ret(32, r_byte);
            ret.resize(64, s_byte);
            return ret;
        };
        std::vector<CScript> ret{
            CScript{} << OP_CHECKSIG, CScript{} << OP_CHECKSIGVERIFY, CScript{} << OP_CHECKSIGADD,
            CScript{} << OP_DUP, CScript{} << OP_2DUP, CScript{} << OP_OVER, CScript{} << OP_SWAP, CScript{} << OP_DROP, CScript{} << OP_ROT, CScript{} << OP_TUCK,
            CScript{} << OP_CODESEPARATOR,
            CScript{} << OP_IF, CScript{} << OP_NOTIF, CScript{} << OP_ELSE, CScript{} << OP_ENDIF,
            CScript{} << OP_0, CScript{} << OP_1, CScript{} << pk0, CScript{} << pk1,
            CScript{} << sig(0xa0, 0xa0), CScript{} << sig(0xa0, 0xb0), CScript{} << sig(0xb0, 0xb0),
        };
        // A signature for each hashtype byte defined for Taproot, and an undefined one.
        for (const uint8_t hashtype : std::initializer_list<uint8_t>{SIGHASH_DEFAULT, SIGHASH_ALL, SIGHASH_NONE, SIGHASH_SINGLE,
                                                                  SIGHASH_ANYONECANPAY | SIGHASH_ALL, SIGHASH_ANYONECANPAY | SIGHASH_NONE,
                                                                  SIGHASH_ANYONECANPAY | SIGHASH_SINGLE, 0x04}) {
            auto sig_hashtype{sig(0xa0, 0xa0)};
            sig_hashtype.push_back(hashtype);
            ret.push_back(CScript{} << sig_hashtype);
        }
        return ret;
    }()};
    static const CMutableTransaction tx{[] {
        CMutableTransaction mtx;
        mtx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 0});
        mtx.vout.emplace_back(1000, CScript{} << OP_TRUE);
        return mtx;
    }()};
    static const PrecomputedTransactionData txdata{[] {
        PrecomputedTransactionData data;
        data.Init(tx, {CTxOut{2000, CScript{} << OP_1 << std::vector<unsigned char>(32, 0x03)}}, /*force=*/true);
        return data;
    }()};
    static const MockSchnorrChecker cached{&tx, 0, 2000, txdata, MissingDataBehavior::ASSERT_FAIL};
    static const NoSigCacheChecker reference{cached};

    // Pick one operation from the alphabet for each input byte.
    CScript script;
    for (const uint8_t b : buffer) {
        const CScript& op{alphabet[b % alphabet.size()]};
        script.insert(script.end(), op.begin(), op.end());
    }

    // Evaluate the Tapscript, with and without the cache. Use a realistic validation weight to let
    // the target catch a "refund on cache hit" bug.
    const auto eval = [&](const BaseSignatureChecker& checker) {
        ScriptExecutionData execdata;
        execdata.m_annex_init = true;
        execdata.m_annex_present = false;
        execdata.m_tapleaf_hash_init = true;
        execdata.m_tapleaf_hash = ComputeTapleafHash(TAPROOT_LEAF_TAPSCRIPT, script);
        execdata.m_validation_weight_left_init = true;
        execdata.m_validation_weight_left = script.size() + VALIDATION_WEIGHT_OFFSET;
        std::vector<std::vector<unsigned char>> stack;
        ScriptError err;
        const bool ok{EvalScript(stack, script, SCRIPT_VERIFY_TAPROOT, checker, SigVersion::TAPSCRIPT, execdata, &err)};
        return std::tuple{ok, err, stack};
    };
    Assert(eval(cached) == eval(reference));
}
