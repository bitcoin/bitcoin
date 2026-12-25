// Copyright (c) 2011-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <policy/fees/block_policy_estimator.h>
#include <policy/fees/estimator_args.h>
#include <policy/policy.h>
#include <test/util/setup_common.h>
#include <test/util/txmempool.h>
#include <txmempool.h>
#include <uint256.h>
#include <util/time.h>
#include <validationinterface.h>

#include <boost/test/unit_test.hpp>

BOOST_FIXTURE_TEST_SUITE(blockpolicyestimator_tests, ChainTestingSetup)

BOOST_AUTO_TEST_CASE(BlockPolicyEstimates)
{
    CBlockPolicyEstimator feeEst{BlockPolicyFeeEstPath(*m_node.args), DEFAULT_ACCEPT_STALE_FEE_ESTIMATES};
    TestMemPoolEntryHelper entry;
    CAmount basefee(2000);
    CAmount deltaFee(100);
    std::vector<CAmount> feeV;
    feeV.reserve(10);

    // Populate vectors of increasing fees
    for (int j = 0; j < 10; j++) {
        feeV.push_back(basefee * (j+1));
    }

    // Store the hashes of transactions that have been
    // added to the mempool by their associate fee
    // mempool_txs[j] is populated with transactions either of
    // fee = basefee * (j+1)
    std::list<CTxMemPoolEntry> mempool_txs[10];

    // Create transactions that differ only in their prevout index
    CScript garbage;
    for (unsigned int i = 0; i < 128; i++)
        garbage.push_back('X');
    const auto make_tx = [&garbage](uint32_t prevout_n) {
        CMutableTransaction tx;
        tx.vin = {
            CTxIn{COutPoint{Txid{}, prevout_n}, garbage},
        };
        tx.vout = {
            CTxOut{0, CScript{}},
        };
        return MakeTransactionRef(tx);
    };
    CFeeRate baseRate(basefee, GetVirtualTransactionSize(*make_tx(0)));

    // Create a fake block
    std::vector<RemovedMempoolTransactionInfo> block_txs;
    int blocknum = 0;

    // Simulate a transaction entering the mempool by calling
    // processTransaction(), and return its mempool entry for mining later.
    const auto add_tx = [&](CAmount fee, unsigned int height, uint32_t prevout_n) {
        const CTransactionRef tx{make_tx(prevout_n)};
        CTxMemPoolEntry tx_entry{entry.Fee(fee).Time(Now<NodeSeconds>()).Height(height).FromTx(tx)};
        const int64_t virtual_size = GetVirtualTransactionSize(*tx);
        const NewMempoolTransactionInfo tx_info{NewMempoolTransactionInfo(tx,
                                                                          fee,
                                                                          virtual_size,
                                                                          height,
                                                                          /*mempool_limit_bypassed=*/false,
                                                                          /*submitted_in_package=*/false,
                                                                          /*chainstate_is_current=*/true,
                                                                          /*has_no_mempool_parents=*/true)};
        feeEst.processTransaction(tx_info);
        return tx_entry;
    };

    // Loop through 200 blocks
    // At a decay .9952 and 4 fee transactions per block
    // This makes the tx count about 2.5 per bucket, well above the 0.1 threshold
    while (blocknum < 200) {
        for (int j = 0; j < 10; j++) { // For each fee
            for (int k = 0; k < 4; k++) { // add 4 fee txs
                mempool_txs[j].push_back(add_tx(feeV[j], blocknum, 10000 * blocknum + 100 * j + k)); // make transaction unique
            }
        }
        //Create blocks where higher fee txs are included more often
        for (int h = 0; h <= blocknum%10; h++) {
            // 10/10 blocks add highest fee transactions
            // 9/10 blocks add 2nd highest and so on until ...
            // 1/10 blocks add lowest fee transactions
            while (mempool_txs[9 - h].size()) {
                auto& tx_entry = mempool_txs[9 - h].back();
                block_txs.emplace_back(tx_entry);
                mempool_txs[9 - h].pop_back();
            }
        }

        feeEst.processBlock(block_txs, ++blocknum);
        block_txs.clear();
        // Check after just a few txs that combining buckets works as expected
        if (blocknum == 3) {
            // At this point we should need to combine 3 buckets to get enough data points
            // So estimateFee(1) should fail and estimateFee(2) should return somewhere around
            // 9*baserate.  estimateFee(2) %'s are 100,100,90 = average 97%
            BOOST_CHECK(feeEst.estimateFee(1) == CFeeRate(0));
            BOOST_CHECK(feeEst.estimateFee(2).GetFeePerK() < 9*baseRate.GetFeePerK() + deltaFee);
            BOOST_CHECK(feeEst.estimateFee(2).GetFeePerK() > 9*baseRate.GetFeePerK() - deltaFee);
        }
    }

    std::vector<CAmount> origFeeEst;
    // Highest feerate is 10*baseRate and gets in all blocks,
    // second highest feerate is 9*baseRate and gets in 9/10 blocks = 90%,
    // third highest feerate is 8*base rate, and gets in 8/10 blocks = 80%,
    // so estimateFee(1) would return 10*baseRate but is hardcoded to return failure
    // Second highest feerate has 100% chance of being included by 2 blocks,
    // so estimateFee(2) should return 9*baseRate etc...
    for (int i = 1; i < 10;i++) {
        origFeeEst.push_back(feeEst.estimateFee(i).GetFeePerK());
        if (i > 2) { // Fee estimates should be monotonically decreasing
            BOOST_CHECK(origFeeEst[i-1] <= origFeeEst[i-2]);
        }
        int mult = 11-i;
        if (i % 2 == 0) { //At scale 2, test logic is only correct for even targets
            BOOST_CHECK(origFeeEst[i-1] < mult*baseRate.GetFeePerK() + deltaFee);
            BOOST_CHECK(origFeeEst[i-1] > mult*baseRate.GetFeePerK() - deltaFee);
        }
    }
    // Fill out rest of the original estimates
    for (int i = 10; i <= 48; i++) {
        origFeeEst.push_back(feeEst.estimateFee(i).GetFeePerK());
    }

    // Mine 50 more blocks with no transactions happening, estimates shouldn't change
    // We haven't decayed the moving average enough so we still have enough data points in every bucket
    while (blocknum < 250) {
        feeEst.processBlock(block_txs, ++blocknum);
    }

    BOOST_CHECK(feeEst.estimateFee(1) == CFeeRate(0));
    for (int i = 2; i < 10;i++) {
        BOOST_CHECK(feeEst.estimateFee(i).GetFeePerK() < origFeeEst[i-1] + deltaFee);
        BOOST_CHECK(feeEst.estimateFee(i).GetFeePerK() > origFeeEst[i-1] - deltaFee);
    }


    // Mine 15 more blocks with lots of transactions happening and not getting mined
    // Estimates should go up
    while (blocknum < 265) {
        for (int j = 0; j < 10; j++) { // For each fee multiple
            for (int k = 0; k < 4; k++) { // add 4 fee txs
                mempool_txs[j].push_back(add_tx(feeV[j], blocknum, 10000 * blocknum + 100 * j + k)); // make transaction unique
            }
        }
        feeEst.processBlock(block_txs, ++blocknum);
    }

    for (int i = 1; i < 10;i++) {
        BOOST_CHECK(feeEst.estimateFee(i) == CFeeRate(0) || feeEst.estimateFee(i).GetFeePerK() > origFeeEst[i-1] - deltaFee);
    }

    // Mine all those transactions
    // Estimates should still not be below original
    for (int j = 0; j < 10; j++) {
        while (mempool_txs[j].size()) {
            auto& tx_entry = mempool_txs[j].back();
            block_txs.emplace_back(tx_entry);
            mempool_txs[j].pop_back();
        }
    }

    feeEst.processBlock(block_txs, ++blocknum);
    block_txs.clear();

    BOOST_CHECK(feeEst.estimateFee(1) == CFeeRate(0));
    for (int i = 2; i < 10;i++) {
        BOOST_CHECK(feeEst.estimateFee(i) == CFeeRate(0) || feeEst.estimateFee(i).GetFeePerK() > origFeeEst[i-1] - deltaFee);
    }

    // Mine 400 more blocks where everything is mined every block
    // Estimates should be below original estimates
    while (blocknum < 665) {
        for (int j = 0; j < 10; j++) { // For each fee multiple
            for (int k = 0; k < 4; k++) { // add 4 fee txs
                // These txs are mined in the same block, so there is no need to
                // retain them in mempool_txs.
                block_txs.emplace_back(add_tx(feeV[j], blocknum, 10000 * blocknum + 100 * j + k)); // make transaction unique
            }
        }

        feeEst.processBlock(block_txs, ++blocknum);
        block_txs.clear();
    }
    BOOST_CHECK(feeEst.estimateFee(1) == CFeeRate(0));
    for (int i = 2; i < 9; i++) { // At 9, the original estimate was already at the bottom (b/c scale = 2)
        BOOST_CHECK(feeEst.estimateFee(i).GetFeePerK() < origFeeEst[i-1] - deltaFee);
    }
}

BOOST_AUTO_TEST_CASE(ReorgBlockTxsAreUntracked)
{
    CBlockPolicyEstimator feeEst{BlockPolicyFeeEstPath(*m_node.args), DEFAULT_ACCEPT_STALE_FEE_ESTIMATES};
    TestMemPoolEntryHelper entry;
    const CAmount fee{2000};
    const unsigned int old_height{1};
    const unsigned int recent_height{1010};
    const unsigned int best_height{recent_height + 24};

    const auto add_tx = [&](uint32_t prevout_n, unsigned int height, bool bypassed = false) {
        CMutableTransaction tx;
        tx.vin = {CTxIn{COutPoint{Txid{}, prevout_n}}};
        tx.vout = {CTxOut{0, CScript{}}};
        const auto ref = MakeTransactionRef(tx);
        feeEst.processTransaction(NewMempoolTransactionInfo(ref, fee, GetVirtualTransactionSize(*ref), height,
                                                            /*mempool_limit_bypassed=*/bypassed,
                                                            /*submitted_in_package=*/false,
                                                            /*chainstate_is_current=*/true,
                                                            /*has_no_mempool_parents=*/true));
        return RemovedMempoolTransactionInfo{entry.Fee(fee).Height(height).FromTx(ref)};
    };

    const auto check_stats = [&](double in_mempool, double confirmed = 0) {
        for (const auto horizon : ALL_FEE_ESTIMATE_HORIZONS) {
            const int target = horizon == FeeEstimateHorizon::LONG_HALFLIFE ? 24 : 1;
            EstimationResult result;
            feeEst.estimateRawFee(target, 0.95, horizon, &result);
            BOOST_CHECK_EQUAL(result.fail.inMempool, in_mempool);
            BOOST_CHECK_EQUAL(result.fail.totalConfirmed, confirmed);
            BOOST_CHECK_EQUAL(result.fail.leftMempool, 0);
        }
    };

    feeEst.processBlock({}, old_height);
    const auto old = add_tx(0, old_height);
    // Age the first transaction beyond even the long horizon's 1008-block
    // circular buffer, while recent transactions remain in the medium and long buffers.
    for (unsigned int height = old_height + 1; height <= recent_height; ++height) {
        feeEst.processBlock({}, height);
    }
    const auto recent = add_tx(1, recent_height);
    const auto equal = add_tx(2, recent_height);
    const auto unmined = add_tx(3, recent_height);
    const auto untracked = add_tx(4, recent_height, /*bypassed=*/true);
    for (unsigned int height = recent_height + 1; height <= best_height; ++height) {
        feeEst.processBlock({}, height);
    }
    const auto fresh = add_tx(5, best_height); // Age zero, not counted by check_stats yet.
    check_stats(4);

    // Mine multiple transactions below the high-water mark, then another at
    // the same height. Neither replacement block is a confirmation sample.
    feeEst.processBlock({old, recent, untracked}, best_height - 1);
    check_stats(2);
    feeEst.processBlock({equal}, best_height);
    check_stats(1);

    // Reprocessing an already-removed transaction must not affect any bucket.
    feeEst.processBlock({old, untracked}, best_height);
    check_stats(1);
    BOOST_CHECK(!feeEst.removeTx(old.info.m_tx->GetHash()));
    BOOST_CHECK(!feeEst.removeTx(recent.info.m_tx->GetHash()));
    BOOST_CHECK(!feeEst.removeTx(equal.info.m_tx->GetHash()));
    BOOST_CHECK(!feeEst.removeTx(untracked.info.m_tx->GetHash()));

    // Both remaining transactions only count as confirmed when the next
    // new-highest block actually mines them.
    feeEst.processBlock({unmined, fresh}, best_height + 1);
    check_stats(0, 2);
    // Reprocessing a seen height must not decay the confirmation statistics.
    feeEst.processBlock({}, best_height + 1);
    check_stats(0, 2);
    BOOST_CHECK(!feeEst.removeTx(unmined.info.m_tx->GetHash()));
    BOOST_CHECK(!feeEst.removeTx(fresh.info.m_tx->GetHash()));
}

BOOST_AUTO_TEST_SUITE_END()
