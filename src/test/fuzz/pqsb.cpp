// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <pubkey.h>
#include <script/pqsb.h>
#include <script/script.h>
#include <test/fuzz/FuzzedDataProvider.h>
#include <test/fuzz/fuzz.h>
#include <test/fuzz/util.h>
#include <util/strencodings.h>

#include <cassert>
#include <cstdint>

using namespace util::hex_literals;

FUZZ_TARGET(pqsb_script)
{
    const CScript script{buffer.begin(), buffer.end()};
    if (const auto lock{pqsb::ParseScript(script)}) {
        assert(lock->params.IsValid());
        assert(pqsb::BuildScript(*lock) == script);
    }

    // Random bytes are hardly ever the script of a lock, so build one: it has to parse as what it was built from.
    FuzzedDataProvider provider{buffer.data(), buffer.size()};
    pqsb::Lock lock{.params = {provider.ConsumeIntegralInRange<uint32_t>(0, pqsb::MAX_COMMITMENTS + 1), provider.ConsumeIntegralInRange<uint32_t>(0, pqsb::MAX_SIG_LEN + 1)},
                    .commitments = {},
                    .pubkey = CPubKey{"0279be667ef9dcbbac55a06295ce870b07029bfcdb2dce28d959f2815b16f81798"_hex_u8}};
    if (!lock.params.IsValid()) return;
    for (uint32_t i{0}; i < lock.params.commitments; ++i) lock.commitments.push_back(ConsumeUInt160(provider));
    assert(pqsb::ParseScript(pqsb::BuildScript(lock)) == lock);
}
