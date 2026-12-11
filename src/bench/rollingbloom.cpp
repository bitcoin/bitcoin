// Copyright (c) 2016-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <bench/bench.h>
#include <common/bloom.h>
#include <crypto/common.h>

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace {

/** The size and false positive rate of the filter of recently rejected transactions. */
constexpr uint32_t ELEMENTS{120'000};
constexpr double FP_RATE{0.000001};

/** A 32-byte element (the size of a transaction id). Hit elements are the ones that get inserted. */
std::array<unsigned char, 32> Element(uint32_t number, bool hit = true)
{
    std::array<unsigned char, 32> ret{};
    WriteLE32(ret.data(), number);
    ret[4] = hit;
    return ret;
}

/** Fill a filter with as many elements as it can hold (1.5 * ELEMENTS): the hit elements with
 *  the highest numbers below the returned one. */
uint32_t Fill(CRollingBloomFilter& filter)
{
    uint32_t count{0};
    while (count < 3 * ELEMENTS) filter.insert(Element(count++));
    return count;
}

} // namespace

static void RollingBloom(benchmark::Bench& bench)
{
    CRollingBloomFilter filter(120000, 0.000001);
    std::vector<unsigned char> data(32);
    uint32_t count = 0;
    bench.run([&] {
        count++;
        WriteLE32(data.data(), count);
        filter.insert(data);

        WriteBE32(data.data(), count);
        filter.contains(data);
    });
}

static void RollingBloomInsert(benchmark::Bench& bench)
{
    CRollingBloomFilter filter{ELEMENTS, FP_RATE};
    uint32_t count{0};
    bench.run([&] {
        filter.insert(Element(count++));
    });
}

/** Insertions into a filter that is much larger than the CPU's caches (108 MB). */
static void RollingBloomInsertLarge(benchmark::Bench& bench)
{
    CRollingBloomFilter filter{10'000'000, FP_RATE};
    uint32_t count{0};
    bench.run([&] {
        filter.insert(Element(count++));
    });
}

/** Lookups of elements among the last ELEMENTS inserted ones. */
static void RollingBloomHit(benchmark::Bench& bench)
{
    CRollingBloomFilter filter{ELEMENTS, FP_RATE};
    const uint32_t count{Fill(filter)};
    uint32_t pos{0};
    bench.run([&] {
        ankerl::nanobench::doNotOptimizeAway(filter.contains(Element(count - 1 - pos)));
        if (++pos == ELEMENTS) pos = 0;
    });
}

/** Lookups of elements that were not inserted, in a filter that holds as many as it can. */
static void RollingBloomMiss(benchmark::Bench& bench)
{
    CRollingBloomFilter filter{ELEMENTS, FP_RATE};
    Fill(filter);
    uint32_t count{0};
    bench.run([&] {
        ankerl::nanobench::doNotOptimizeAway(filter.contains(Element(count++, /*hit=*/false)));
    });
}

static void RollingBloomReset(benchmark::Bench& bench)
{
    CRollingBloomFilter filter(120000, 0.000001);
    bench.run([&] {
        filter.reset();
    });
}

BENCHMARK(RollingBloom);
BENCHMARK(RollingBloomInsert);
BENCHMARK(RollingBloomInsertLarge);
BENCHMARK(RollingBloomHit);
BENCHMARK(RollingBloomMiss);
BENCHMARK(RollingBloomReset);
