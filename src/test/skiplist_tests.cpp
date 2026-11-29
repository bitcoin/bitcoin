// Copyright (c) 2014-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <chain.h>
#include <hash.h>
#include <test/util/random.h>
#include <test/util/setup_common.h>
#include <tinyformat.h>

#include <algorithm>
#include <bit>
#include <cstdint>
#include <iterator>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include <boost/test/unit_test.hpp>

#define SKIPLIST_LENGTH 300000

namespace {

/** Build a chain of block index entries at heights 0 through length - 1, with skip pointers. */
std::vector<CBlockIndex> BuildChain(uint32_t length)
{
    std::vector<CBlockIndex> index(length);
    for (uint32_t height = 0; height < length; ++height) {
        index[height].nHeight = height;
        index[height].pprev = (height == 0) ? nullptr : &index[height - 1];
        index[height].BuildSkip();
    }
    return index;
}

/** The height of a block index entry. */
uint32_t Height(const CBlockIndex* index) { return index->nHeight; }

/** std::bit_width as an int (older standard libraries return the type of the argument). */
int BitWidth(uint32_t x) { return std::bit_width(x); }

/**
 * The tighter bound in chain.cpp on the number of pointers that get followed to go from height h
 * to its ancestor at height t, for h >= 3 and t < h. With bw(x) the number of bits in x, and
 * N = min(bw(h+1), bw((h+1+bw(h+1)) ^ (t+1))), that bound is
 *
 *     min(floor(log2(h-t+1)), N-2) + N-1
 *
 * It is never more than 2*floor(log2(h+1))-1, the bound that is explained in chain.cpp.
 */
int MaxSteps(uint32_t h, uint32_t t)
{
    const uint32_t h1{h + 1};
    const uint32_t t1{t + 1};
    const int bw_h1{BitWidth(h1)};
    const int n{std::min(bw_h1, BitWidth((h1 + bw_h1) ^ t1))};
    const int log_dist{BitWidth(h - t + 1) - 1};
    return std::min(log_dist, n - 2) + n - 1;
}

} // namespace

BOOST_FIXTURE_TEST_SUITE(skiplist_tests, BasicTestingSetup)

BOOST_AUTO_TEST_CASE(skiplist_test)
{
    std::vector<CBlockIndex> vIndex(SKIPLIST_LENGTH);

    for (int i=0; i<SKIPLIST_LENGTH; i++) {
        vIndex[i].nHeight = i;
        vIndex[i].pprev = (i == 0) ? nullptr : &vIndex[i - 1];
        vIndex[i].BuildSkip();
    }

    for (int i=0; i<SKIPLIST_LENGTH; i++) {
        if (i > 0) {
            BOOST_CHECK(vIndex[i].pskip == &vIndex[vIndex[i].pskip->nHeight]);
            BOOST_CHECK(vIndex[i].pskip->nHeight < i);
        } else {
            BOOST_CHECK(vIndex[i].pskip == nullptr);
        }
    }

    for (int i=0; i < 1000; i++) {
        int from = m_rng.randrange(SKIPLIST_LENGTH - 1);
        int to = m_rng.randrange(from + 1);

        BOOST_CHECK(vIndex[SKIPLIST_LENGTH - 1].GetAncestor(from) == &vIndex[from]);
        BOOST_CHECK(vIndex[from].GetAncestor(to) == &vIndex[to]);
        BOOST_CHECK(vIndex[from].GetAncestor(0) == vIndex.data());
    }
}

BOOST_AUTO_TEST_CASE(missing_skip_test)
{
    // GetAncestor must also work when BuildSkip was not called on all entries (or on none at all),
    // in which case it has to fall back to following pprev.
    static constexpr uint32_t LENGTH{2000};
    for (const int skip_percentage : {0, 10, 50, 90}) {
        std::vector<CBlockIndex> index(LENGTH);
        for (uint32_t height = 0; height < LENGTH; ++height) {
            index[height].nHeight = height;
            index[height].pprev = (height == 0) ? nullptr : &index[height - 1];
            if (m_rng.randrange(100) < skip_percentage) index[height].BuildSkip();
        }
        for (int i = 0; i < 1000; ++i) {
            const uint32_t from{m_rng.randrange(LENGTH)};
            const uint32_t to{m_rng.randrange(from + 1)};
            BOOST_CHECK(index[from].GetAncestor(to) == &index[to]);
        }
        BOOST_CHECK(index[LENGTH - 1].GetAncestor(0) == &index[0]);
        BOOST_CHECK(index[LENGTH - 1].GetAncestor(LENGTH) == nullptr);
        BOOST_CHECK(index[LENGTH - 1].GetAncestor(-1) == nullptr);
    }
}

BOOST_AUTO_TEST_CASE(getlocator_test)
{
    // Build a main chain 100000 blocks long.
    std::vector<uint256> vHashMain(100000);
    std::vector<CBlockIndex> vBlocksMain(100000);
    for (unsigned int i=0; i<vBlocksMain.size(); i++) {
        vHashMain[i] = ArithToUint256(i); // Set the hash equal to the height, so we can quickly check the distances.
        vBlocksMain[i].nHeight = i;
        vBlocksMain[i].pprev = i ? &vBlocksMain[i - 1] : nullptr;
        vBlocksMain[i].phashBlock = &vHashMain[i];
        vBlocksMain[i].BuildSkip();
        BOOST_CHECK_EQUAL((int)UintToArith256(vBlocksMain[i].GetBlockHash()).GetLow64(), vBlocksMain[i].nHeight);
        BOOST_CHECK(vBlocksMain[i].pprev == nullptr || vBlocksMain[i].nHeight == vBlocksMain[i].pprev->nHeight + 1);
    }

    // Build a branch that splits off at block 49999, 50000 blocks long.
    std::vector<uint256> vHashSide(50000);
    std::vector<CBlockIndex> vBlocksSide(50000);
    for (unsigned int i=0; i<vBlocksSide.size(); i++) {
        vHashSide[i] = ArithToUint256(i + 50000 + (arith_uint256(1) << 128)); // Add 1<<128 to the hashes, so GetLow64() still returns the height.
        vBlocksSide[i].nHeight = i + 50000;
        vBlocksSide[i].pprev = i ? &vBlocksSide[i - 1] : (vBlocksMain.data()+49999);
        vBlocksSide[i].phashBlock = &vHashSide[i];
        vBlocksSide[i].BuildSkip();
        BOOST_CHECK_EQUAL((int)UintToArith256(vBlocksSide[i].GetBlockHash()).GetLow64(), vBlocksSide[i].nHeight);
        BOOST_CHECK(vBlocksSide[i].pprev == nullptr || vBlocksSide[i].nHeight == vBlocksSide[i].pprev->nHeight + 1);
    }

    // Build a CChain for the main branch.
    CChain chain;
    chain.SetTip(vBlocksMain.back());

    // Test 100 random starting points for locators.
    for (int n=0; n<100; n++) {
        int r = m_rng.randrange(150000);
        CBlockIndex* tip = (r < 100000) ? &vBlocksMain[r] : &vBlocksSide[r - 100000];
        CBlockLocator locator = GetLocator(tip);

        // The first result must be the block itself, the last one must be genesis.
        BOOST_CHECK(locator.vHave.front() == tip->GetBlockHash());
        BOOST_CHECK(locator.vHave.back() == vBlocksMain[0].GetBlockHash());

        // Entries 1 through 11 (inclusive) go back one step each.
        for (unsigned int i = 1; i < 12 && i < locator.vHave.size() - 1; i++) {
            BOOST_CHECK_EQUAL(UintToArith256(locator.vHave[i]).GetLow64(), tip->nHeight - i);
        }

        // The further ones (excluding the last one) go back with exponential steps.
        unsigned int dist = 2;
        for (unsigned int i = 12; i < locator.vHave.size() - 1; i++) {
            BOOST_CHECK_EQUAL(UintToArith256(locator.vHave[i - 1]).GetLow64() - UintToArith256(locator.vHave[i]).GetLow64(), dist);
            dist *= 2;
        }
    }
}

BOOST_AUTO_TEST_CASE(findearliestatleast_test)
{
    std::vector<uint256> vHashMain(100000);
    std::vector<CBlockIndex> vBlocksMain(100000);
    for (unsigned int i=0; i<vBlocksMain.size(); i++) {
        vHashMain[i] = ArithToUint256(i); // Set the hash equal to the height
        vBlocksMain[i].nHeight = i;
        vBlocksMain[i].pprev = i ? &vBlocksMain[i - 1] : nullptr;
        vBlocksMain[i].phashBlock = &vHashMain[i];
        vBlocksMain[i].BuildSkip();
        if (i < 10) {
            vBlocksMain[i].nTime = i;
            vBlocksMain[i].nTimeMax = i;
        } else {
            // randomly choose something in the range [MTP, MTP*2]
            int64_t medianTimePast = vBlocksMain[i].GetMedianTimePast();
            int r{int(m_rng.randrange(medianTimePast))};
            vBlocksMain[i].nTime = uint32_t(r + medianTimePast);
            vBlocksMain[i].nTimeMax = std::max(vBlocksMain[i].nTime, vBlocksMain[i-1].nTimeMax);
        }
    }
    // Check that we set nTimeMax up correctly.
    unsigned int curTimeMax = 0;
    for (unsigned int i=0; i<vBlocksMain.size(); ++i) {
        curTimeMax = std::max(curTimeMax, vBlocksMain[i].nTime);
        BOOST_CHECK(curTimeMax == vBlocksMain[i].nTimeMax);
    }

    // Build a CChain for the main branch.
    CChain chain;
    chain.SetTip(vBlocksMain.back());

    // Verify that FindEarliestAtLeast is correct.
    for (unsigned int i=0; i<10000; ++i) {
        // Pick a random element in vBlocksMain.
        int r = m_rng.randrange(vBlocksMain.size());
        int64_t test_time = vBlocksMain[r].nTime;
        CBlockIndex* ret = chain.FindEarliestAtLeast(test_time, 0);
        BOOST_CHECK(ret->nTimeMax >= test_time);
        BOOST_CHECK((ret->pprev==nullptr) || ret->pprev->nTimeMax < test_time);
        BOOST_CHECK(vBlocksMain[r].GetAncestor(ret->nHeight) == ret);
    }
}

BOOST_AUTO_TEST_CASE(findearliestatleast_edge_test)
{
    std::list<CBlockIndex> blocks;
    for (const unsigned int timeMax : {100, 100, 100, 200, 200, 200, 300, 300, 300}) {
        CBlockIndex* prev = blocks.empty() ? nullptr : &blocks.back();
        blocks.emplace_back();
        blocks.back().nHeight = prev ? prev->nHeight + 1 : 0;
        blocks.back().pprev = prev;
        blocks.back().BuildSkip();
        blocks.back().nTimeMax = timeMax;
    }

    CChain chain;
    chain.SetTip(blocks.back());

    BOOST_CHECK_EQUAL(chain.FindEarliestAtLeast(50, 0)->nHeight, 0);
    BOOST_CHECK_EQUAL(chain.FindEarliestAtLeast(100, 0)->nHeight, 0);
    BOOST_CHECK_EQUAL(chain.FindEarliestAtLeast(150, 0)->nHeight, 3);
    BOOST_CHECK_EQUAL(chain.FindEarliestAtLeast(200, 0)->nHeight, 3);
    BOOST_CHECK_EQUAL(chain.FindEarliestAtLeast(250, 0)->nHeight, 6);
    BOOST_CHECK_EQUAL(chain.FindEarliestAtLeast(300, 0)->nHeight, 6);
    BOOST_CHECK(!chain.FindEarliestAtLeast(350, 0));

    BOOST_CHECK_EQUAL(chain.FindEarliestAtLeast(0, 0)->nHeight, 0);
    BOOST_CHECK_EQUAL(chain.FindEarliestAtLeast(-1, 0)->nHeight, 0);

    BOOST_CHECK_EQUAL(chain.FindEarliestAtLeast(std::numeric_limits<int64_t>::min(), 0)->nHeight, 0);
    BOOST_CHECK_EQUAL(chain.FindEarliestAtLeast(-int64_t(std::numeric_limits<unsigned int>::max()) - 1, 0)->nHeight, 0);
    BOOST_CHECK(!chain.FindEarliestAtLeast(std::numeric_limits<int64_t>::max(), 0));
    BOOST_CHECK(!chain.FindEarliestAtLeast(std::numeric_limits<unsigned int>::max(), 0));
    BOOST_CHECK(!chain.FindEarliestAtLeast(int64_t(std::numeric_limits<unsigned int>::max()) + 1, 0));

    BOOST_CHECK_EQUAL(chain.FindEarliestAtLeast(0, -1)->nHeight, 0);
    BOOST_CHECK_EQUAL(chain.FindEarliestAtLeast(0, 0)->nHeight, 0);
    BOOST_CHECK_EQUAL(chain.FindEarliestAtLeast(0, 3)->nHeight, 3);
    BOOST_CHECK_EQUAL(chain.FindEarliestAtLeast(0, 8)->nHeight, 8);
    BOOST_CHECK(!chain.FindEarliestAtLeast(0, 9));

    CBlockIndex* ret1 = chain.FindEarliestAtLeast(100, 2);
    BOOST_CHECK(ret1->nTimeMax >= 100);
    BOOST_CHECK(ret1->nHeight == 2);
    BOOST_CHECK(!chain.FindEarliestAtLeast(300, 9));
    CBlockIndex* ret2 = chain.FindEarliestAtLeast(200, 4);
    BOOST_CHECK(ret2->nTimeMax >= 200);
    BOOST_CHECK(ret2->nHeight == 4);
}

BOOST_AUTO_TEST_CASE(skip_height_test)
{
    // The heights that the skip pointers of the entries at heights 1 through 30 point to. With
    // the genesis block, those are the heights of the tree in the picture in chain.cpp.
    static constexpr uint32_t EXPECTED[]{0, 0, 0, 0, 3, 2, 0, 0, 7, 7, 7, 10, 9, 6, 0,
                                         0, 15, 15, 15, 18, 17, 15, 15, 22, 22, 22, 25, 24, 21, 14};

    // The reference hashes below were computed with this Python code:
    //
    //     import hashlib
    //
    //     def get_skip_height(height):
    //         size = (1 << (height + 1).bit_length()) - 1   # perfect tree holding 0..height
    //         start = 0       # first entry of the current subtree
    //         skip = 0        # start of the last subtree we entered from the right
    //         while height != start + size - 1: # until height is subtree's root
    //             size //= 2
    //             if height >= start + size: # height is in the right half
    //                 if size > 1:
    //                     skip = start
    //                 start += size
    //         if size == 1: # leaf
    //             return skip
    //         else: # inner node: its left child
    //             return height - (size + 1) // 2
    //
    //     def skip_heights_hash(heights):
    //         data = b"".join(get_skip_height(height).to_bytes(4, "little") for height in heights)
    //         # uint256::ToString() prints the bytes of the hash in reverse order.
    //         return hashlib.sha256(data).digest()[::-1].hex()
    //
    //     print(skip_heights_hash(range(1, 300000)))
    //     print(skip_heights_hash(range(2000000)))

    const auto index{BuildChain(SKIPLIST_LENGTH)};

    // The genesis block has no skip pointer.
    BOOST_CHECK(index[0].pskip == nullptr);
    // Beyond the heights listed above, compare a hash of all skip heights with a reference value.
    HashWriter hasher{};
    for (uint32_t height = 1; height < index.size(); ++height) {
        BOOST_REQUIRE(index[height].pskip != nullptr);
        const uint32_t skip_height{Height(index[height].pskip)};
        BOOST_CHECK(index[height].pskip == &index[skip_height]);
        if (height <= std::size(EXPECTED)) BOOST_CHECK_EQUAL(skip_height, EXPECTED[height - 1]);
        // Above height 1, the skip pointer never points to the same entry as pprev.
        if (height >= 2) BOOST_CHECK_LE(skip_height, height - 2);
        hasher << skip_height;
    }
    BOOST_CHECK_EQUAL(hasher.GetSHA256().ToString(), "c4bea6e9af5ec70f23f29e4a0452d0cca488c9976cb794115c0676bee331238e");

    // The same for what GetSkipHeight returns, for more heights and including the genesis block.
    HashWriter direct_hasher{};
    for (int height = 0; height < 2000000; ++height) {
        direct_hasher << uint32_t(GetSkipHeight(height));
    }
    BOOST_CHECK_EQUAL(direct_hasher.GetSHA256().ToString(), "2f55db53a6ad6a87caf5c928b37a76f819667883ce289168887cf1a646d3066e");

    // The highest possible height is the first one above a subtree that starts at the genesis
    // block, and the height below it is the root of that subtree, of size 2^31-1.
    BOOST_CHECK_EQUAL(GetSkipHeight(std::numeric_limits<int>::max()), 0);
    BOOST_CHECK_EQUAL(GetSkipHeight(std::numeric_limits<int>::max() - 1), (1 << 30) - 2);
}

BOOST_AUTO_TEST_CASE(ancestor_steps_test)
{
    const uint32_t length{SKIPLIST_LENGTH};
    const auto index{BuildChain(length)};

    // Look up the ancestor at height to of the entry at height from. Check that this gives the
    // right entry, and that the number of pointers followed is within the bounds. Returns that
    // number.
    const auto check = [&](uint32_t from, uint32_t to) {
        const auto [ancestor, steps]{index[from].GetAncestorWithSteps(to)};
        bool ok{ancestor == &index[to]};
        if (to == from) ok = ok && steps == 0;
        // The bound in terms of the starting height alone, and the tighter one.
        if (to < from) ok = ok && steps <= 2 * (BitWidth(from + 1) - 1) - 1;
        if (to < from && from >= 3) ok = ok && steps <= MaxSteps(from, to);
        if (!ok) BOOST_ERROR(strprintf("lookup from height %d to height %d took %d steps", from, to, steps));
        return steps;
    };

    // Compare a hash of the numbers of steps for a fixed set of lookups with a reference value:
    // from every height below 256 to every lower height, ...
    HashWriter hasher{};
    int max_steps{0};
    for (uint32_t from = 1; from < 256; ++from) {
        for (uint32_t to = 0; to < from; ++to) {
            const int steps{check(from, to)};
            max_steps = std::max(max_steps, steps);
            hasher << uint8_t(steps);
        }
    }
    // The most steps among those are needed from 2^8 - 3 to 1 (see the end of this test).
    BOOST_CHECK_EQUAL(max_steps, 2 * 8 - 3);
    // ... and from every height in the chain to the heights 1, 10, 144 and 2016 below it, and to
    // a lower height that is spread out by multiplying with a large odd constant.
    for (uint32_t from = 1; from < length; ++from) {
        for (const uint32_t back : {1, 10, 144, 2016}) {
            if (back <= from) hasher << uint8_t(check(from, from - back));
        }
        const uint32_t to{uint32_t(uint64_t{from} * 0x9e3779b9) % from};
        hasher << uint8_t(check(from, to));
    }
    BOOST_CHECK_EQUAL(hasher.GetSHA256().ToString(), "476d60b78edac4c631f601b425f1a2a07be784196e01ee04f7d0c0e2081742fb");

    // Random lookups, which are checked against the bounds only.
    for (int i = 0; i < 20000; ++i) {
        // Uniformly random pairs of heights.
        uint32_t from{m_rng.randrange(length)};
        check(from, m_rng.randrange(from + 1));
        // Heights that are close to each other.
        from = m_rng.randrange(length);
        check(from, from - m_rng.randrange(std::min<uint32_t>(from, 3000) + 1));
        // Heights close to each other, and close to a power of two: between 50 below it and 50
        // above it, as far as those heights are in the chain.
        from = (uint32_t{1} << (3 + m_rng.randrange(16))) + m_rng.randrange<uint32_t>(100);
        from = std::min(from - std::min<uint32_t>(from, 50), length - 1);
        check(from, from - m_rng.randrange(std::min<uint32_t>(from, 100) + 1));
    }

    // The bound is reached when going from height 2^k - 3 to height 1, in 2*k - 3 steps.
    for (int k = 3; (uint32_t{1} << k) <= length; ++k) {
        const uint32_t from{(uint32_t{1} << k) - 3};
        BOOST_CHECK_EQUAL(check(from, 1), 2 * k - 3);
        BOOST_CHECK_EQUAL(MaxSteps(from, 1), 2 * k - 3);
    }
}

BOOST_AUTO_TEST_CASE(ancestor_ignores_heights_test)
{
    // GetAncestor only goes by the height of the entry that it starts from, and keeps track of the
    // heights of the entries it goes through itself. So it must find the same entries when all
    // other entries have a wrong height.
    static constexpr uint32_t LENGTH{4096};
    auto index{BuildChain(LENGTH)};
    for (auto& entry : index) entry.nHeight = -1;
    for (int i = 0; i < 10000; ++i) {
        const uint32_t from{m_rng.randrange(LENGTH)};
        const uint32_t to{m_rng.randrange(from + 1)};
        index[from].nHeight = from;
        BOOST_CHECK(index[from].GetAncestor(to) == &index[to]);
        index[from].nHeight = -1;
    }
}

BOOST_AUTO_TEST_SUITE_END()
