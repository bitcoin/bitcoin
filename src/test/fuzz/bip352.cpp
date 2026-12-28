// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#include <chainparams.h>
#include <common/bip352.h>
#include <primitives/transaction.h>
#include <script/script.h>
#include <test/fuzz/FuzzedDataProvider.h>
#include <test/fuzz/fuzz.h>
#include <test/fuzz/util.h>
#include <util/chaintype.h>

#include <cstdint>
#include <string>
#include <vector>

void initialize_bip352()
{
    SelectParams(ChainType::MAIN);
}

// Target 1: DecodeSilentPaymentsAddress parses an entirely attacker/user-controlled
// string (a "sp1..." address that could come from anywhere - clipboard, QR code,
// a payment request). No prior validation happens before this call in callers.
FUZZ_TARGET(bip352_decode_address, .init = initialize_bip352)
{
    FuzzedDataProvider fuzzed_data_provider{buffer.data(), buffer.size()};
    const std::string address = fuzzed_data_provider.ConsumeRandomLengthString(200);
    const auto result = bip352::DecodeSilentPaymentsAddress(address, Params());
    if (result.has_value()) {
        // If decoding succeeded, the destination's pubkeys must be well-formed,
        // and re-deriving a destination from them must succeed identically.
        assert(result->GetScanPubKey().IsFullyValid());
        assert(result->GetScanPubKey().IsCompressed());
        assert(result->GetSpendPubKey().IsFullyValid());
        assert(result->GetSpendPubKey().IsCompressed());
        auto rebuilt = bip352::SilentPaymentsDestination::From(
            result->GetScanPubKey(), result->GetSpendPubKey(),
            result->GetVersion(), result->GetExtensionData());
        assert(rebuilt.has_value());
        assert(*rebuilt == *result);
    }
}

// Target 2: GetPubKeyFromInput parses a scriptSig/witness pair that comes directly
// from a transaction on the wire - fully attacker-controlled when scanning
// arbitrary incoming transactions for silent payments outputs.
FUZZ_TARGET(bip352_get_pubkey_from_input, .init = initialize_bip352)
{
    FuzzedDataProvider fuzzed_data_provider{buffer.data(), buffer.size()};

    CTxIn txin;
    txin.scriptSig = ConsumeScript(fuzzed_data_provider);
    txin.scriptWitness = ConsumeScriptWitness(fuzzed_data_provider);
    const CScript spk = ConsumeScript(fuzzed_data_provider);

    // Must never throw, and must never return a key that fails its own validity check.
    const auto pubkey = bip352::GetPubKeyFromInput(txin, spk);
    if (pubkey.has_value()) {
        std::visit([](auto&& key) { assert(key.IsFullyValid()); }, *pubkey);
    }
}
