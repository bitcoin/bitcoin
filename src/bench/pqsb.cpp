// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <script/pqsb.h>

#include <addresstype.h>
#include <bench/bench.h>
#include <consensus/amount.h>
#include <crypto/common.h>
#include <key.h>
#include <primitives/transaction.h>
#include <script/pqsb_prefilter.h>
#include <script/pqsb_sign.h>
#include <script/script.h>
#include <uint256.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

//! One nonce of the search for a signature. Nearly all of them fail at the first position.
static void TryNonce(benchmark::Bench& bench, bool output_nonce)
{
    ECC_Context ecc_context{};
    const CKey cosigner{GenerateRandomKey()};
    const pqsb::SecretKey key{{pqsb::MAX_COMMITMENTS, 56}, GenerateRandomKey()};
    const CTxOut spent{COIN, GetScriptForDestination(WitnessV0ScriptHash{pqsb::BuildScript({key.GetParams(), key.Commitments(), cosigner.GetPubKey()})})};
    CMutableTransaction tx;
    tx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 0});
    tx.vout.emplace_back(COIN, GetScriptForDestination(WitnessV0KeyHash{cosigner.GetPubKey()}));
    if (output_nonce) tx.vout.emplace_back(0, pqsb::NonceScript());
    const pqsb::Signer signer{key, cosigner, tx, 0, spent, output_nonce};
    const auto midstates{signer.Prepare(CTxIn::MAX_SEQUENCE_NONFINAL)};

    uint256 nonce;
    uint32_t counter{0};
    bench.run([&] {
        WriteLE32(nonce.begin(), ++counter);
        ankerl::nanobench::doNotOptimizeAway(signer.Try(midstates, LOCKTIME_THRESHOLD + counter, nonce));
    });
}

static void PQSBTryLockTime(benchmark::Bench& bench) { TryNonce(bench, /*output_nonce=*/false); }
static void PQSBTryOutput(benchmark::Bench& bench) { TryNonce(bench, /*output_nonce=*/true); }

//! One nonce of the search as the prefilter takes it with the hasher for this CPU, several nonces at once.
static void PQSBPrefilterLockTime(benchmark::Bench& bench)
{
    const pqsb::prefilter::Hasher* const hasher{pqsb::prefilter::BestHasher()};
    if (!hasher) return;
    ECC_Context ecc_context{};
    const CKey cosigner{GenerateRandomKey()};
    const pqsb::SecretKey key{{pqsb::MAX_COMMITMENTS, 56}, GenerateRandomKey()};
    const CTxOut spent{COIN, GetScriptForDestination(WitnessV0ScriptHash{pqsb::BuildScript({key.GetParams(), key.Commitments(), cosigner.GetPubKey()})})};
    CMutableTransaction tx;
    tx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 0});
    tx.vout.emplace_back(COIN, GetScriptForDestination(WitnessV0KeyHash{cosigner.GetPubKey()}));
    const pqsb::Signer signer{key, cosigner, tx, 0, spent, /*output_nonce=*/false, hasher};
    const auto midstates{signer.Prepare(CTxIn::MAX_SEQUENCE_NONFINAL)};

    const size_t lanes{hasher->lanes};
    // A hasher with fewer lanes leaves the rest of the arrays as they are, and all of may_solve is read below.
    std::array<uint32_t, pqsb::prefilter::MAX_LANES> locktimes{};
    std::array<bool, pqsb::prefilter::MAX_LANES> may_solve{};
    uint32_t counter{0};
    bench.batch(lanes).unit("nonce").run([&] {
        for (size_t i{0}; i < lanes; ++i) locktimes[i] = LOCKTIME_THRESHOLD + ++counter;
        signer.Prefilter(midstates, std::span{locktimes}.first(lanes), std::span{may_solve}.first(lanes));
        ankerl::nanobench::doNotOptimizeAway(may_solve);
    });
}

BENCHMARK(PQSBTryLockTime);
BENCHMARK(PQSBTryOutput);
BENCHMARK(PQSBPrefilterLockTime);
