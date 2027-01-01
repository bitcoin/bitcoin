// Copyright (c) 2020-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <common/bloom.h>
#include <test/fuzz/FuzzedDataProvider.h>
#include <test/fuzz/fuzz.h>
#include <test/fuzz/util.h>
#include <test/util/random.h>
#include <uint256.h>
#include <util/check.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

FUZZ_TARGET(rolling_bloom_filter)
{
    SeedRandomStateForTest(SeedRand::ZEROS);
    FuzzedDataProvider fuzzed_data_provider(buffer.data(), buffer.size());

    const auto elements{fuzzed_data_provider.ConsumeIntegralInRange<unsigned int>(1, 1000)};
    CRollingBloomFilter rolling_bloom_filter{
        elements,
        0.999 / fuzzed_data_provider.ConsumeIntegralInRange<unsigned int>(1, std::numeric_limits<unsigned int>::max())};
    // The elements inserted since the last reset, in order.
    std::vector<std::vector<unsigned char>> inserted;
    LIMITED_WHILE (fuzzed_data_provider.remaining_bytes() > 0, 3000) {
        CallOneOf(
            fuzzed_data_provider,
            [&] {
                const std::vector<unsigned char> b = ConsumeRandomLengthByteVector(fuzzed_data_provider);
                (void)rolling_bloom_filter.contains(b);
                rolling_bloom_filter.insert(b);
                const bool present = rolling_bloom_filter.contains(b);
                assert(present);
                inserted.push_back(b);
            },
            [&] {
                const uint256 u256{ConsumeUInt256(fuzzed_data_provider)};
                (void)rolling_bloom_filter.contains(u256);
                rolling_bloom_filter.insert(u256);
                const bool present = rolling_bloom_filter.contains(u256);
                assert(present);
                inserted.emplace_back(u256.begin(), u256.end());
            },
            [&] {
                rolling_bloom_filter.reset();
                inserted.clear();
            },
            [&] {
                // Each of the last `elements` inserted elements is still present.
                if (inserted.empty()) return;
                const auto age{fuzzed_data_provider.ConsumeIntegralInRange<size_t>(0, std::min<size_t>(elements, inserted.size()) - 1)};
                const bool present = rolling_bloom_filter.contains(inserted[inserted.size() - 1 - age]);
                assert(present);
            });
    }
}
