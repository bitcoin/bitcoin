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
#include <script/pqsb_sign.h>
#include <script/script.h>
#include <uint256.h>

#include <cstdint>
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

BENCHMARK(PQSBTryLockTime);
BENCHMARK(PQSBTryOutput);
