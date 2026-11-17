// Copyright (c) 2011-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <addresstype.h>
#include <chain.h>
#include <coins.h>
#include <consensus/amount.h>
#include <consensus/consensus.h>
#include <consensus/merkle.h>
#include <consensus/tx_verify.h>
#include <consensus/validation.h>
#include <core_memusage.h>
#include <interfaces/mining.h>
#include <interfaces/types.h>
#include <kernel/chainparams.h>
#include <kernel/mempool_removal_reason.h>
#include <node/block_template_manager.h>
#include <node/miner.h>
#include <node/mining_args.h>
#include <node/mining_types.h>
#include <policy/feerate.h>
#include <policy/policy.h>
#include <pow.h>
#include <primitives/block.h>
#include <primitives/transaction.h>
#include <random.h>
#include <script/script.h>
#include <serialize.h>
#include <sync.h>
#include <test/util/common.h>
#include <test/util/setup_common.h>
#include <test/util/transaction_utils.h>
#include <test/util/time.h>
#include <test/util/txmempool.h>
#include <txmempool.h>
#include <uint256.h>
#include <util/check.h>
#include <util/feefrac.h>
#include <util/strencodings.h>
#include <util/translation.h>
#include <validation.h>
#include <versionbits.h>

#include <boost/test/unit_test.hpp>

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

using namespace util::hex_literals;
using interfaces::BlockTemplate;
using interfaces::Mining;
using node::BlockCreateOptions;

namespace miner_tests {
struct MinerTestingSetup : public TestingSetup {
    struct MinedChain {
        std::vector<CTransactionRef> txFirst;
        int baseheight{0};
    };
    MinedChain MineBlockInfoChain(Mining& mining);
    bool TestSequenceLocks(const CTransaction& tx, CTxMemPool& tx_mempool) EXCLUSIVE_LOCKS_REQUIRED(::cs_main)
    {
        CCoinsViewMemPool view_mempool{&m_node.chainman->ActiveChainstate().CoinsTip(), tx_mempool};
        CBlockIndex* tip{m_node.chainman->ActiveChain().Tip()};
        const std::optional<LockPoints> lock_points{CalculateLockPointsAtTip(tip, view_mempool, tx)};
        return lock_points.has_value() && CheckSequenceLocksAtTip(tip, *lock_points);
    }
    CTxMemPool& MakeMempool()
    {
        m_node.block_template_manager.reset();
        // Delete the previous mempool to ensure with valgrind that the old
        // pointer is not accessed, when the new one should be accessed
        // instead.
        m_node.mempool.reset();
        bilingual_str error;
        auto opts = MemPoolOptionsForTest(m_node);
        // The "block size > limit" test creates a cluster of 1192590 vbytes,
        // so set the cluster vbytes limit big enough so that the txgraph
        // doesn't become oversized.
        opts.limits.cluster_size_vbytes = 1'200'000;
        m_node.mempool = std::make_unique<CTxMemPool>(opts, error);
        Assert(error.empty());
        CreateBlockTemplateManager();
        return *m_node.mempool;
    }
    std::unique_ptr<Mining> MakeMining()
    {
        return interfaces::MakeMining(m_node, /*wait_loaded=*/false);
    }
};
} // namespace miner_tests

BOOST_FIXTURE_TEST_SUITE(miner_tests, MinerTestingSetup)

static CFeeRate blockMinFeeRate = CFeeRate(DEFAULT_BLOCK_MIN_TX_FEE);
static const CScript COINBASE_OUTPUT_SCRIPT{CScript{} << "04678afdb0fe5548271967f1a67130b7105cd6a828e03909a67962e0ea1f61deb649f6bc3f4cef38c4f35504e51ec112de5c384df7ba0b8d578a4c702b6bf11d5f"_hex << OP_CHECKSIG};

constexpr static struct {
    unsigned int extranonce;
    unsigned int nonce;
} BLOCKINFO[]{{0, 3552706918},   {500, 37506755},   {1000, 948987788}, {400, 524762339},  {800, 258510074},  {300, 102309278},
              {1300, 54365202},  {600, 1107740426}, {1000, 203094491}, {900, 391178848},  {800, 381177271},  {600, 87188412},
              {0, 66522866},     {800, 874942736},  {1000, 89200838},  {400, 312638088},  {400, 66263693},   {500, 924648304},
              {400, 369913599},  {500, 47630099},   {500, 115045364},  {100, 277026602},  {1100, 809621409}, {700, 155345322},
              {800, 943579953},  {400, 28200730},   {900, 77200495},   {0, 105935488},    {400, 698721821},  {500, 111098863},
              {1300, 445389594}, {500, 621849894},  {1400, 56010046},  {1100, 370669776}, {1200, 380301940}, {1200, 110654905},
              {400, 213771024},  {1500, 120014726}, {1200, 835019014}, {1500, 624817237}, {900, 1404297},    {400, 189414558},
              {400, 293178348},  {1100, 15393789},  {600, 396764180},  {800, 1387046371}, {800, 199368303},  {700, 111496662},
              {100, 129759616},  {200, 536577982},  {500, 125881300},  {500, 101053391},  {1200, 471590548}, {900, 86957729},
              {1200, 179604104}, {600, 68658642},   {1000, 203295701}, {500, 139615361},  {900, 233693412},  {300, 153225163},
              {0, 27616254},     {1200, 9856191},   {100, 220392722},  {200, 66257599},   {1100, 145489641}, {1300, 37859442},
              {400, 5816075},    {1200, 215752117}, {1400, 32361482},  {1400, 6529223},   {500, 143332977},  {800, 878392},
              {700, 159290408},  {400, 123197595},  {700, 43988693},   {300, 304224916},  {700, 214771621},  {1100, 274148273},
              {400, 285632418},  {1100, 923451065}, {600, 12818092},   {1200, 736282054}, {1000, 246683167}, {600, 92950402},
              {1400, 29223405},  {1000, 841327192}, {700, 174301283},  {1400, 214009854}, {1000, 6989517},   {1200, 278226956},
              {700, 540219613},  {400, 93663104},   {1100, 152345635}, {1500, 464194499}, {1300, 333850111}, {600, 258311263},
              {600, 90173162},   {1000, 33590797},  {1500, 332866027}, {100, 204704427},  {1000, 463153545}, {800, 303244785},
              {600, 88096214},   {0, 137477892},    {1200, 195514506}, {300, 704114595},  {900, 292087369},  {1400, 758684870},
              {1300, 163493028}, {1200, 53151293}};

MinerTestingSetup::MinedChain MinerTestingSetup::MineBlockInfoChain(Mining& mining)
{
    const BlockCreateOptions options{
        .coinbase_output_script = COINBASE_OUTPUT_SCRIPT,
    };

    // We can't make transactions until we have inputs
    // Therefore, load 110 blocks :)
    static_assert(std::size(BLOCKINFO) == 110, "Should have 110 blocks to import");
    MinedChain chain;
    std::unique_ptr<BlockTemplate> block_template;
    for (const auto& bi : BLOCKINFO) {
        const int current_height{mining.getTip()->height};

        /**
         * Simple block creation, nothing special yet.
         * If current_height is odd, block_template will have already been
         * set at the end of the previous loop.
         */
        if (current_height % 2 == 0) {
            block_template = mining.createNewBlock(options, /*cooldown=*/false);
            BOOST_REQUIRE(block_template);
        }

        CBlock block{block_template->getBlock()};
        CMutableTransaction txCoinbase(*block.vtx[0]);
        {
            LOCK(cs_main);
            block.nVersion = VERSIONBITS_TOP_BITS;
            block.nTime = Assert(m_node.chainman)->ActiveChain().Tip()->GetMedianTimePast()+1;
            txCoinbase.version = 1;
            txCoinbase.vin[0].scriptSig = CScript{} << (current_height + 1) << bi.extranonce;
            txCoinbase.vout.resize(1); // Ignore the (optional) segwit commitment added by CreateNewBlock (as the hardcoded nonces don't account for this)
            txCoinbase.vout[0].scriptPubKey = CScript();
            block.vtx[0] = MakeTransactionRef(txCoinbase);
            if (chain.txFirst.size() == 0)
                chain.baseheight = current_height;
            if (chain.txFirst.size() < 4)
                chain.txFirst.push_back(block.vtx[0]);
            block.hashMerkleRoot = BlockMerkleRoot(block);
            block.nNonce = bi.nonce;
        }
        // Alternate calls between submitBlock and submitSolution via the
        // Mining interface.
        std::string reason{"stale reason"};
        std::string debug{"stale debug"};
        if (current_height % 2 == 0) {
            BOOST_REQUIRE(mining.submitBlock(block, reason, debug));
            BOOST_REQUIRE_EQUAL(reason, "");
            BOOST_REQUIRE_EQUAL(debug, "");

            reason = "stale reason";
            debug = "stale debug";
            BOOST_REQUIRE(!mining.submitBlock(block, reason, debug));
            BOOST_REQUIRE_EQUAL(reason, "duplicate");
            BOOST_REQUIRE_EQUAL(debug, "");
        } else {
            reason = "stale reason";
            debug = "stale debug";
            BOOST_REQUIRE(block_template->submitSolution(block.nVersion, block.nTime, block.nNonce, MakeTransactionRef(txCoinbase), reason, debug));
            BOOST_REQUIRE_EQUAL(reason, "");
            BOOST_REQUIRE_EQUAL(debug, "");
            BOOST_CHECK_EXCEPTION(block_template->submitSolutionOld7(block.nVersion, block.nTime, block.nNonce,
                                                                     MakeTransactionRef(txCoinbase)),
                                  std::runtime_error, HasReason{"Old submitSolution (@7) not supported"});
        }
        {
            LOCK(cs_main);
            // The above calls don't guarantee the tip is actually updated, so
            // we explicitly check this.
            auto maybe_new_tip{Assert(m_node.chainman)->ActiveChain().Tip()};
            BOOST_REQUIRE_EQUAL(maybe_new_tip->GetBlockHash(), block.GetHash());
        }
        if (current_height % 2 == 0) {
            block_template = block_template->waitNext();
            BOOST_REQUIRE(block_template);
        } else {
            // This just adds coverage
            mining.waitTipChanged(block.hashPrevBlock);
        }
    }

    return chain;
}

static std::unique_ptr<CBlockIndex> CreateBlockIndex(int nHeight, CBlockIndex* active_chain_tip) EXCLUSIVE_LOCKS_REQUIRED(cs_main)
{
    auto index{std::make_unique<CBlockIndex>()};
    index->nHeight = nHeight;
    index->pprev = active_chain_tip;
    return index;
}

static CMutableTransaction MakeTx(const COutPoint& prevout, CAmount value, const CScript& script_pub_key = {})
{
    CMutableTransaction tx;
    tx.vin = {
        CTxIn{prevout, CScript{} << OP_1},
    };
    tx.vout = {
        CTxOut{value, script_pub_key},
    };
    return tx;
}

// Test ancestor feerate transaction selection.
BOOST_AUTO_TEST_CASE(package_selection)
{
    const auto txFirst{MineBlockInfoChain(*MakeMining()).txFirst};
    LOCK(cs_main);

    CTxMemPool& tx_mempool{MakeMempool()};
    auto mining{MakeMining()};
    BlockCreateOptions options{
        .coinbase_output_script = COINBASE_OUTPUT_SCRIPT,
    };

    LOCK(tx_mempool.cs);
    BOOST_CHECK(tx_mempool.size() == 0);

    // Block template should only have a coinbase when there's nothing in the mempool
    std::unique_ptr<BlockTemplate> block_template = mining->createNewBlock(options, /*cooldown=*/false);
    BOOST_REQUIRE(block_template);
    CBlock block{block_template->getBlock()};
    BOOST_REQUIRE_EQUAL(block.vtx.size(), 1U);

    // waitNext() on an empty mempool should return nullptr because there is no better template
    auto should_be_nullptr = block_template->waitNext({.timeout = MillisecondsDouble{0}, .fee_threshold = 1});
    BOOST_REQUIRE(should_be_nullptr == nullptr);

    // Unless fee_threshold is 0
    block_template = block_template->waitNext({.timeout = MillisecondsDouble{0}, .fee_threshold = 0});
    BOOST_REQUIRE(block_template);

    // Test the ancestor feerate transaction selection.
    TestMemPoolEntryHelper entry;

    // Test that a medium fee transaction will be selected after a higher fee
    // rate package with a low fee rate parent.
    CMutableTransaction tx{MakeTx(COutPoint{txFirst[0]->GetHash(), 0}, 5000000000LL - 1000)};
    // This tx has a low fee: 1000 satoshis
    Txid hashParentTx = tx.GetHash(); // save this txid for later use
    const auto parent_tx{entry.Fee(1000).Time(Now<NodeSeconds>()).SpendsCoinbase(true).FromTx(tx)};
    TryAddToMempool(tx_mempool, parent_tx);

    // This tx has a medium fee: 10000 satoshis
    tx = MakeTx(COutPoint{txFirst[1]->GetHash(), 0}, 5000000000LL - 10000);
    Txid hashMediumFeeTx = tx.GetHash();
    const auto medium_fee_tx{entry.Fee(10000).Time(Now<NodeSeconds>()).SpendsCoinbase(true).FromTx(tx)};
    TryAddToMempool(tx_mempool, medium_fee_tx);

    // This tx has a high fee, but depends on the first transaction
    tx = MakeTx(COutPoint{hashParentTx, 0}, 5000000000LL - 1000 - 50000); // 50k satoshi fee
    Txid hashHighFeeTx = tx.GetHash();
    const auto high_fee_tx{entry.Fee(50000).Time(Now<NodeSeconds>()).SpendsCoinbase(false).FromTx(tx)};
    TryAddToMempool(tx_mempool, high_fee_tx);

    // Test getTransactionsByTxID()
    const std::vector<Txid> tx_id_list{
        hashParentTx,
        Txid::FromUint256(uint256::ZERO) // non-existing tx
    };
    auto raw_txs = mining->getTransactionsByTxID(tx_id_list);
    BOOST_REQUIRE_EQUAL(raw_txs.size(), tx_id_list.size());
    BOOST_CHECK(raw_txs[0]);
    BOOST_CHECK(raw_txs[0]->GetHash() == hashParentTx);
    BOOST_CHECK(!raw_txs[1]);
    // Test getTransactionsByWitnessID()
    // tx has no witness, so just cast to Wtxid
    const std::vector<Wtxid> wtx_id_list{
        Wtxid::FromUint256(hashParentTx.ToUint256()),
        Wtxid::FromUint256(uint256::ZERO)
    };
    raw_txs = mining->getTransactionsByWitnessID(wtx_id_list);
    BOOST_REQUIRE_EQUAL(raw_txs.size(), tx_id_list.size());
    BOOST_CHECK(raw_txs[0]);
    BOOST_CHECK(raw_txs[0]->GetHash() == hashParentTx);
    BOOST_CHECK(!raw_txs[1]);
    block_template = mining->createNewBlock(options, /*cooldown=*/false);
    BOOST_REQUIRE(block_template);
    block = block_template->getBlock();
    BOOST_REQUIRE_EQUAL(block.vtx.size(), 4U);
    BOOST_CHECK(block.vtx[1]->GetHash() == hashParentTx);
    BOOST_CHECK(block.vtx[2]->GetHash() == hashHighFeeTx);
    BOOST_CHECK(block.vtx[3]->GetHash() == hashMediumFeeTx);

    // Test the inclusion of package feerates in the block template and ensure they are sequential.
    // Can't use the Mining interface because it needs access to m_package_feerates.
    const auto block_package_feerates = Assert(m_node.block_template_manager)->CreateNewTemplate(options)->m_package_feerates;
    BOOST_CHECK(block_package_feerates.size() == 2);

    // parent_tx and high_fee_tx are added to the block as a package.
    const auto combined_txs_fee = parent_tx.GetFee() + high_fee_tx.GetFee();
    const auto combined_txs_size = parent_tx.GetTxSize() + high_fee_tx.GetTxSize();
    FeeFrac package_feefrac{combined_txs_fee, combined_txs_size};
    // The package should be added first.
    BOOST_CHECK_EQUAL(block_package_feerates[0], package_feefrac);

    // The medium_fee_tx should be added next.
    FeeFrac medium_tx_feefrac{medium_fee_tx.GetFee(), medium_fee_tx.GetTxSize()};
    BOOST_CHECK_EQUAL(block_package_feerates[1], medium_tx_feefrac);

    // Test that a package below the block min tx fee doesn't get included
    tx = MakeTx(COutPoint{hashHighFeeTx, 0}, 5000000000LL - 1000 - 50000); // 0 fee
    Txid hashFreeTx = tx.GetHash();
    TryAddToMempool(tx_mempool, entry.Fee(0).FromTx(tx));
    uint64_t freeTxSize{::GetSerializeSize(TX_WITH_WITNESS(tx))};

    // Calculate a fee on child transaction that will put the package just
    // below the block min tx fee (assuming 1 child tx of the same size).
    CAmount feeToUse = blockMinFeeRate.GetFee(2*freeTxSize) - 1;

    tx = MakeTx(COutPoint{hashFreeTx, 0}, 5000000000LL - 1000 - 50000 - feeToUse);
    Txid hashLowFeeTx = tx.GetHash();
    TryAddToMempool(tx_mempool, entry.Fee(feeToUse).FromTx(tx));

    // waitNext() should return nullptr because there is no better template
    should_be_nullptr = block_template->waitNext({.timeout = MillisecondsDouble{0}, .fee_threshold = 1});
    BOOST_REQUIRE(should_be_nullptr == nullptr);

    block = block_template->getBlock();
    // Verify that the free tx and the low fee tx didn't get selected
    for (size_t i=0; i<block.vtx.size(); ++i) {
        BOOST_CHECK(block.vtx[i]->GetHash() != hashFreeTx);
        BOOST_CHECK(block.vtx[i]->GetHash() != hashLowFeeTx);
    }

    // Test that packages above the min relay fee do get included, even if one
    // of the transactions is below the min relay fee
    // Remove the low fee transaction and replace with a higher fee transaction
    tx_mempool.removeRecursive(CTransaction(tx), MemPoolRemovalReason::REPLACED);
    tx = MakeTx(COutPoint{hashFreeTx, 0}, 5000000000LL - 1000 - 50000 - feeToUse - 2); // Now we should be just over the min relay fee
    hashLowFeeTx = tx.GetHash();
    TryAddToMempool(tx_mempool, entry.Fee(feeToUse + 2).FromTx(tx));

    // waitNext() should return if fees for the new template are at least 1 sat up
    block_template = block_template->waitNext({.fee_threshold = 1});
    BOOST_REQUIRE(block_template);
    block = block_template->getBlock();
    BOOST_REQUIRE_EQUAL(block.vtx.size(), 6U);
    BOOST_CHECK(block.vtx[4]->GetHash() == hashFreeTx);
    BOOST_CHECK(block.vtx[5]->GetHash() == hashLowFeeTx);

    // Test that transaction selection properly updates ancestor fee
    // calculations as ancestor transactions get included in a block.
    // Add a 0-fee transaction that has 2 outputs.
    tx.vin = {
        CTxIn{COutPoint{txFirst[2]->GetHash(), 0}, CScript{} << OP_1},
    };
    tx.vout = {
        CTxOut{5000000000LL - 100000000, CScript{}},
        CTxOut{100000000, CScript{}}, // 1BTC output
    };
    // Increase size to avoid rounding errors: when the feerate is extremely small (i.e. 1sat/kvB), evaluating the fee
    // at smaller sizes gives us rounded values that are equal to each other, which means we incorrectly include
    // hashFreeTx2 + hashLowFeeTx2.
    BulkTransaction(tx, 4000);
    // The children below reuse the padded output script so that they are about as
    // large as hashFreeTx2 (~1000 vB). This keeps hashLowFeeTx2's own feerate at about
    // blockMinFeeRate, below that of the hashFreeTx + hashLowFeeTx package, so
    // that it is selected last (vtx[8]). An unpadded hashLowFeeTx2 would have a
    // higher feerate and be selected ahead of that package.
    const CScript bulked_script_pub_key{tx.vout[0].scriptPubKey};
    Txid hashFreeTx2 = tx.GetHash();
    TryAddToMempool(tx_mempool, entry.Fee(0).SpendsCoinbase(true).FromTx(tx));

    // This tx can't be mined by itself
    feeToUse = blockMinFeeRate.GetFee(freeTxSize);
    tx = MakeTx(COutPoint{hashFreeTx2, 0}, 5000000000LL - 100000000 - feeToUse, bulked_script_pub_key);
    Txid hashLowFeeTx2 = tx.GetHash();
    TryAddToMempool(tx_mempool, entry.Fee(feeToUse).SpendsCoinbase(false).FromTx(tx));
    block_template = mining->createNewBlock(options, /*cooldown=*/false);
    BOOST_REQUIRE(block_template);
    block = block_template->getBlock();

    // Verify that this tx isn't selected.
    for (size_t i=0; i<block.vtx.size(); ++i) {
        BOOST_CHECK(block.vtx[i]->GetHash() != hashFreeTx2);
        BOOST_CHECK(block.vtx[i]->GetHash() != hashLowFeeTx2);
    }

    // This tx will be mineable, and should cause hashLowFeeTx2 to be selected
    // as well.
    tx = MakeTx(COutPoint{hashFreeTx2, 1}, 100000000 - 10000, bulked_script_pub_key); // 10k satoshi fee
    TryAddToMempool(tx_mempool, entry.Fee(10000).FromTx(tx));
    block_template = mining->createNewBlock(options, /*cooldown=*/false);
    BOOST_REQUIRE(block_template);
    block = block_template->getBlock();
    BOOST_REQUIRE_EQUAL(block.vtx.size(), 9U);
    BOOST_CHECK(block.vtx[8]->GetHash() == hashLowFeeTx2);
}

// One sigop-dense tx spending `input`: num_outputs bare CHECKMULTISIG outputs,
// i.e. 20 * num_outputs legacy sigops (OP_NOP forces the inaccurate max-20 count).
static CMutableTransaction CreateBigSigOpsTx(const COutPoint& input, unsigned int num_outputs)
{
    CMutableTransaction tx;
    tx.vin = {
        CTxIn{input, CScript{} << OP_1},
    };
    tx.vout.assign(num_outputs, CTxOut{0, CScript{} << OP_0 << OP_0 << OP_0 << OP_NOP << OP_CHECKMULTISIG << OP_1});
    return tx;
}

std::vector<CTransactionRef> CreateBigSigOpsCluster(const CTransactionRef& first_tx)
{
    std::vector<CTransactionRef> ret;

    CMutableTransaction tx;
    // block sigops > limit: 1000 CHECKMULTISIG + 1
    tx.vin = {
        CTxIn{COutPoint{first_tx->GetHash(), 0}, CScript{} << OP_0 << OP_0 << OP_CHECKSIG << OP_1},
    };
    tx.vout.assign(50, CTxOut{first_tx->vout[0].nValue / 50, CScript{} << OP_1});
    tx.vout[0].nValue -= CENT;
    CTransactionRef parent_tx = MakeTransactionRef(tx);
    ret.push_back(parent_tx);
    assert(GetLegacySigOpCount(*parent_tx) == 1);

    // Tx1 has 1 sigops, 1 input, 50 outputs.
    // Tx2-51 has 400 sigops: 1 input, 20 CHECKMULTISIG outputs
    // Total: 1000 CHECKMULTISIG + 1
    for (unsigned int i = 0; i < 50; ++i) {
        ret.push_back(MakeTransactionRef(CreateBigSigOpsTx(COutPoint{parent_tx->GetHash(), i}, /*num_outputs=*/20)));
    }
    return ret;
}

BOOST_AUTO_TEST_CASE(sigops_adjusted_weight_chunk_limit)
{
    const auto txFirst{MineBlockInfoChain(*MakeMining()).txFirst};
    LOCK(cs_main);

    auto mining{MakeMining()};
    BOOST_REQUIRE(mining);

    CTxMemPool& tx_mempool{MakeMempool()};
    LOCK(tx_mempool.cs);
    TestMemPoolEntryHelper entry;

    const auto tx{CreateBigSigOpsTx(COutPoint{txFirst[0]->GetHash(), 0}, /*num_outputs=*/50)};
    const auto sigop_entry{entry.Fee(COIN).SpendsCoinbase(true).SigOpsCost(GetLegacySigOpCount(CTransaction(tx)) * WITNESS_SCALE_FACTOR).FromTx(tx)};
    BOOST_REQUIRE(sigop_entry.GetAdjustedWeight() > sigop_entry.GetTxWeight());
    BOOST_REQUIRE(sigop_entry.GetSigOpCost() < MAX_BLOCK_SIGOPS_COST);
    TryAddToMempool(tx_mempool, sigop_entry);

    BlockCreateOptions options{
        // +1 because TestChunkBlockLimits rejects on >= (exact fit doesn't count).
        .block_max_weight = DEFAULT_BLOCK_RESERVED_WEIGHT + sigop_entry.GetTxWeight() + 1,
        .coinbase_output_script = COINBASE_OUTPUT_SCRIPT,
    };
    const CBlock block{mining->createNewBlock(options, /*cooldown=*/false)->getBlock()};
    BOOST_CHECK_EQUAL(block.vtx.size(), 2U);
    BOOST_CHECK(block.vtx[1]->GetHash() == tx.GetHash());
}

BOOST_AUTO_TEST_CASE(basic_mining)
{
    const auto [txFirst, baseheight]{MineBlockInfoChain(*MakeMining())};
    LOCK(cs_main);

    FakeNodeClock clock{};

    TestMemPoolEntryHelper entry;
    entry.nFee = 11;
    entry.nHeight = 11;

    const CAmount BLOCKSUBSIDY = 50 * COIN;
    const CAmount LOWFEE = CENT;
    const CAmount HIGHFEE = COIN;
    const CAmount HIGHERFEE = 4 * COIN;

    auto mining{MakeMining()};
    BOOST_REQUIRE(mining);

    BlockCreateOptions options{
        .coinbase_output_script = COINBASE_OUTPUT_SCRIPT,
    };

    {
        CTxMemPool& tx_mempool{MakeMempool()};
        LOCK(tx_mempool.cs);

        // Just to make sure we can still make simple blocks
        auto block_template{mining->createNewBlock(options, /*cooldown=*/false)};
        BOOST_REQUIRE(block_template);

        auto txs = CreateBigSigOpsCluster(txFirst[0]);

        int64_t legacy_sigops = 0;
        for (auto& t : txs) {
            // If we don't set the number of sigops in the CTxMemPoolEntry,
            // template creation fails during sanity checks.
            TryAddToMempool(tx_mempool, entry.Fee(LOWFEE).Time(Now<NodeSeconds>()).SpendsCoinbase(true).FromTx(t));
            legacy_sigops += GetLegacySigOpCount(*t);
            BOOST_CHECK(tx_mempool.GetIter(t->GetHash()).has_value());
        }
        assert(tx_mempool.mapTx.size() == 51);
        assert(legacy_sigops == 20001);
        BOOST_CHECK_EXCEPTION(mining->createNewBlock(options, /*cooldown=*/false), std::runtime_error, HasReason("bad-blk-sigops"));
    }

    {
        CTxMemPool& tx_mempool{MakeMempool()};
        LOCK(tx_mempool.cs);

        // Check that the mempool is empty.
        assert(tx_mempool.mapTx.empty());

        // Just to make sure we can still make simple blocks
        auto block_template{mining->createNewBlock(options, /*cooldown=*/false)};
        BOOST_REQUIRE(block_template);

        auto txs = CreateBigSigOpsCluster(txFirst[0]);

        int64_t legacy_sigops = 0;
        for (auto& t : txs) {
            TryAddToMempool(tx_mempool, entry.Fee(LOWFEE).Time(Now<NodeSeconds>()).SpendsCoinbase(true).SigOpsCost(GetLegacySigOpCount(*t)*WITNESS_SCALE_FACTOR).FromTx(t));
            legacy_sigops += GetLegacySigOpCount(*t);
            BOOST_CHECK(tx_mempool.GetIter(t->GetHash()).has_value());
        }
        assert(tx_mempool.mapTx.size() == 51);
        assert(legacy_sigops == 20001);

        BOOST_REQUIRE(mining->createNewBlock(options, /*cooldown=*/false));
    }

    // 18 * (PUSHDATA2 520 bytes + DROP) + OP_1 = 18 * (3 + 520 + 1) + 1 = 9433 bytes
    CScript large_script;
    std::vector<unsigned char> vchData(520);
    for (unsigned int i = 0; i < 18; ++i) {
        large_script << vchData << OP_DROP;
    }
    large_script << OP_1;

    {
        CTxMemPool& tx_mempool{MakeMempool()};
        LOCK(tx_mempool.cs);

        // block size > limit
        CMutableTransaction tx;
        tx.vin = {
            CTxIn{COutPoint{txFirst[0]->GetHash(), 0}, large_script},
        };
        tx.vout = {
            CTxOut{BLOCKSUBSIDY, large_script},
        };
        for (unsigned int i = 0; i < 63; ++i) {
            tx.vout[0].nValue -= LOWFEE;
            const Txid hash{tx.GetHash()};
            bool spendsCoinbase = i == 0; // only first tx spends coinbase
            TryAddToMempool(tx_mempool, entry.Fee(LOWFEE).Time(Now<NodeSeconds>()).SpendsCoinbase(spendsCoinbase).FromTx(tx));
            BOOST_CHECK(tx_mempool.GetIter(hash).has_value());
            tx.vin[0].prevout.hash = hash;
        }
        BOOST_REQUIRE(mining->createNewBlock(options, /*cooldown=*/false));
    }

    {
        CTxMemPool& tx_mempool{MakeMempool()};
        LOCK(tx_mempool.cs);

        // orphan in tx_mempool, template creation fails
        CMutableTransaction tx;
        tx.vin = {
            CTxIn{COutPoint{Txid::FromUint256(m_rng.rand256()), 0}, large_script}, // non-existing parent
        };
        tx.vout = {
            CTxOut{BLOCKSUBSIDY - LOWFEE, large_script},
        };
        TryAddToMempool(tx_mempool, entry.Fee(LOWFEE).Time(Now<NodeSeconds>()).FromTx(tx));
        BOOST_CHECK_EXCEPTION(mining->createNewBlock(options, /*cooldown=*/false), std::runtime_error, HasReason("bad-txns-inputs-missingorspent"));
    }

    {
        CTxMemPool& tx_mempool{MakeMempool()};
        LOCK(tx_mempool.cs);

        // child with higher feerate than parent
        CMutableTransaction tx;
        tx.vin = {
            CTxIn{COutPoint{txFirst[1]->GetHash(), 0}, CScript{} << OP_1},
        };
        tx.vout = {
            CTxOut{BLOCKSUBSIDY - HIGHFEE, large_script},
        };
        const Txid hash{tx.GetHash()};
        TryAddToMempool(tx_mempool, entry.Fee(HIGHFEE).Time(Now<NodeSeconds>()).SpendsCoinbase(true).FromTx(tx));
        tx.vin = {
            CTxIn{COutPoint{hash, 0}, CScript{} << OP_1},
            CTxIn{COutPoint{txFirst[0]->GetHash(), 0}, CScript{} << OP_1},
        };
        tx.vout = {
            CTxOut{BLOCKSUBSIDY - HIGHFEE + BLOCKSUBSIDY - HIGHERFEE, large_script}, // First txn output + fresh coinbase - new txn fee
        };
        TryAddToMempool(tx_mempool, entry.Fee(HIGHERFEE).Time(Now<NodeSeconds>()).SpendsCoinbase(true).FromTx(tx));
        BOOST_REQUIRE(mining->createNewBlock(options, /*cooldown=*/false));
    }

    {
        CTxMemPool& tx_mempool{MakeMempool()};
        LOCK(tx_mempool.cs);

        // coinbase in tx_mempool, template creation fails
        CMutableTransaction tx;
        tx.vin = {
            CTxIn{COutPoint{}, CScript{} << OP_0 << OP_1},
        };
        tx.vout = {
            CTxOut{0, large_script},
        };
        // give it a fee so it'll get mined
        TryAddToMempool(tx_mempool, entry.Fee(LOWFEE).Time(Now<NodeSeconds>()).SpendsCoinbase(false).FromTx(tx));
        // Should throw bad-cb-multiple
        BOOST_CHECK_EXCEPTION(mining->createNewBlock(options, /*cooldown=*/false), std::runtime_error, HasReason("bad-cb-multiple"));
    }

    {
        CTxMemPool& tx_mempool{MakeMempool()};
        LOCK(tx_mempool.cs);

        // double spend txn pair in tx_mempool, template creation fails
        CMutableTransaction tx;
        tx.vin = {
            CTxIn{COutPoint{txFirst[0]->GetHash(), 0}, CScript{} << OP_1},
        };
        tx.vout = {
            CTxOut{BLOCKSUBSIDY - HIGHFEE, CScript{} << OP_1},
        };
        TryAddToMempool(tx_mempool, entry.Fee(HIGHFEE).Time(Now<NodeSeconds>()).SpendsCoinbase(true).FromTx(tx));
        tx.vout = {
            CTxOut{BLOCKSUBSIDY - HIGHFEE, CScript{} << OP_2},
        };
        TryAddToMempool(tx_mempool, entry.Fee(HIGHFEE).Time(Now<NodeSeconds>()).SpendsCoinbase(true).FromTx(tx));
        BOOST_CHECK_EXCEPTION(mining->createNewBlock(options, /*cooldown=*/false), std::runtime_error, HasReason("bad-txns-inputs-missingorspent"));
    }

    {
        CTxMemPool& tx_mempool{MakeMempool()};
        LOCK(tx_mempool.cs);

        // subsidy changing
        int nHeight = m_node.chainman->ActiveChain().Height();
        // Create an actual 209999-long block chain (without valid blocks).
        while (m_node.chainman->ActiveChain().Tip()->nHeight < 209999) {
            CBlockIndex* prev = m_node.chainman->ActiveChain().Tip();
            CBlockIndex* next = new CBlockIndex();
            next->phashBlock = new uint256(m_rng.rand256());
            m_node.chainman->ActiveChainstate().CoinsTip().SetBestBlock(next->GetBlockHash());
            next->pprev = prev;
            next->nHeight = prev->nHeight + 1;
            next->BuildSkip();
            m_node.chainman->ActiveChain().SetTip(*next);
        }
        BOOST_REQUIRE(mining->createNewBlock(options, /*cooldown=*/false));
        // Extend to a 210000-long block chain.
        while (m_node.chainman->ActiveChain().Tip()->nHeight < 210000) {
            CBlockIndex* prev = m_node.chainman->ActiveChain().Tip();
            CBlockIndex* next = new CBlockIndex();
            next->phashBlock = new uint256(m_rng.rand256());
            m_node.chainman->ActiveChainstate().CoinsTip().SetBestBlock(next->GetBlockHash());
            next->pprev = prev;
            next->nHeight = prev->nHeight + 1;
            next->BuildSkip();
            m_node.chainman->ActiveChain().SetTip(*next);
        }
        BOOST_REQUIRE(mining->createNewBlock(options, /*cooldown=*/false));

        // invalid p2sh txn in tx_mempool, template creation fails
        CScript script = CScript() << OP_0;
        CMutableTransaction tx;
        tx.vin = {
            CTxIn{COutPoint{txFirst[0]->GetHash(), 0}, CScript{} << OP_1},
        };
        tx.vout = {
            CTxOut{BLOCKSUBSIDY - LOWFEE, GetScriptForDestination(ScriptHash(script))},
        };
        const Txid hash{tx.GetHash()};
        TryAddToMempool(tx_mempool, entry.Fee(LOWFEE).Time(Now<NodeSeconds>()).SpendsCoinbase(true).FromTx(tx));
        tx.vin = {
            CTxIn{COutPoint{hash, 0}, CScript{} << std::vector<unsigned char>(script.begin(), script.end())},
        };
        tx.vout = {
            CTxOut{BLOCKSUBSIDY - 2 * LOWFEE, GetScriptForDestination(ScriptHash(script))},
        };
        TryAddToMempool(tx_mempool, entry.Fee(LOWFEE).Time(Now<NodeSeconds>()).SpendsCoinbase(false).FromTx(tx));
        BOOST_CHECK_EXCEPTION(mining->createNewBlock(options, /*cooldown=*/false), std::runtime_error, HasReason("block-script-verify-flag-failed"));

        // Delete the dummy blocks again.
        while (m_node.chainman->ActiveChain().Tip()->nHeight > nHeight) {
            CBlockIndex* del = m_node.chainman->ActiveChain().Tip();
            m_node.chainman->ActiveChain().SetTip(*Assert(del->pprev));
            m_node.chainman->ActiveChainstate().CoinsTip().SetBestBlock(del->pprev->GetBlockHash());
            delete del->phashBlock;
            delete del;
        }
    }

    CTxMemPool& tx_mempool{MakeMempool()};
    LOCK(tx_mempool.cs);

    // non-final txs in mempool
    clock.set(std::chrono::seconds{m_node.chainman->ActiveChain().Tip()->GetMedianTimePast() + 1});
    const int flags{LOCKTIME_VERIFY_SEQUENCE};
    // height map
    std::vector<int> prevheights;
    const auto make_locked_tx{[&](const COutPoint& prevout, uint32_t sequence, uint32_t lock_time) {
        CMutableTransaction tx;
        tx.version = 2;
        tx.vin = {
            CTxIn{prevout, CScript{} << OP_1, sequence},
        };
        tx.vout = {
            CTxOut{BLOCKSUBSIDY - HIGHFEE, CScript{} << OP_1},
        };
        tx.nLockTime = lock_time;
        return tx;
    }};

    // relative height locked
    prevheights.resize(1);
    CMutableTransaction tx{make_locked_tx(COutPoint{txFirst[0]->GetHash(), 0}, m_node.chainman->ActiveChain().Tip()->nHeight + 1, /*lock_time=*/0)}; // txFirst[0] is the 2nd block
    prevheights[0] = baseheight + 1;
    TryAddToMempool(tx_mempool, entry.Fee(HIGHFEE).Time(Now<NodeSeconds>()).SpendsCoinbase(true).FromTx(tx));
    BOOST_CHECK(CheckFinalTxAtTip(*Assert(m_node.chainman->ActiveChain().Tip()), CTransaction{tx})); // Locktime passes
    BOOST_CHECK(!TestSequenceLocks(CTransaction{tx}, tx_mempool)); // Sequence locks fail

    {
        CBlockIndex* active_chain_tip = m_node.chainman->ActiveChain().Tip();
        BOOST_CHECK(SequenceLocks(CTransaction(tx), flags, prevheights, *CreateBlockIndex(active_chain_tip->nHeight + 2, active_chain_tip))); // Sequence locks pass on 2nd block
    }

    // relative time locked
    tx = make_locked_tx(COutPoint{txFirst[1]->GetHash(), 0}, CTxIn::SEQUENCE_LOCKTIME_TYPE_FLAG | (((m_node.chainman->ActiveChain().Tip()->GetMedianTimePast()+1-m_node.chainman->ActiveChain()[1]->GetMedianTimePast()) >> CTxIn::SEQUENCE_LOCKTIME_GRANULARITY) + 1), /*lock_time=*/0); // txFirst[1] is the 3rd block
    prevheights[0] = baseheight + 2;
    TryAddToMempool(tx_mempool, entry.Time(Now<NodeSeconds>()).FromTx(tx));
    BOOST_CHECK(CheckFinalTxAtTip(*Assert(m_node.chainman->ActiveChain().Tip()), CTransaction{tx})); // Locktime passes
    BOOST_CHECK(!TestSequenceLocks(CTransaction{tx}, tx_mempool)); // Sequence locks fail

    const int SEQUENCE_LOCK_TIME = 512; // Sequence locks pass 512 seconds later
    for (int i = 0; i < CBlockIndex::nMedianTimeSpan; ++i)
        m_node.chainman->ActiveChain().Tip()->GetAncestor(m_node.chainman->ActiveChain().Tip()->nHeight - i)->nTime += SEQUENCE_LOCK_TIME; // Trick the MedianTimePast
    {
        CBlockIndex* active_chain_tip = m_node.chainman->ActiveChain().Tip();
        BOOST_CHECK(SequenceLocks(CTransaction(tx), flags, prevheights, *CreateBlockIndex(active_chain_tip->nHeight + 1, active_chain_tip)));
    }

    for (int i = 0; i < CBlockIndex::nMedianTimeSpan; ++i) {
        CBlockIndex* ancestor{Assert(m_node.chainman->ActiveChain().Tip()->GetAncestor(m_node.chainman->ActiveChain().Tip()->nHeight - i))};
        ancestor->nTime -= SEQUENCE_LOCK_TIME; // undo tricked MTP
    }

    // absolute height locked
    tx = make_locked_tx(COutPoint{txFirst[2]->GetHash(), 0}, CTxIn::MAX_SEQUENCE_NONFINAL, /*lock_time=*/m_node.chainman->ActiveChain().Tip()->nHeight + 1);
    prevheights[0] = baseheight + 3;
    TryAddToMempool(tx_mempool, entry.Time(Now<NodeSeconds>()).FromTx(tx));
    BOOST_CHECK(!CheckFinalTxAtTip(*Assert(m_node.chainman->ActiveChain().Tip()), CTransaction{tx})); // Locktime fails
    BOOST_CHECK(TestSequenceLocks(CTransaction{tx}, tx_mempool)); // Sequence locks pass
    BOOST_CHECK(IsFinalTx(CTransaction(tx), m_node.chainman->ActiveChain().Tip()->nHeight + 2, m_node.chainman->ActiveChain().Tip()->GetMedianTimePast())); // Locktime passes on 2nd block

    // ensure tx is final for a specific case where there is no locktime and block height is zero
    tx.nLockTime = 0;
    BOOST_CHECK(IsFinalTx(CTransaction(tx), /*nBlockHeight=*/0, m_node.chainman->ActiveChain().Tip()->GetMedianTimePast()));

    // absolute time locked
    tx = make_locked_tx(COutPoint{txFirst[3]->GetHash(), 0}, CTxIn::MAX_SEQUENCE_NONFINAL, /*lock_time=*/m_node.chainman->ActiveChain().Tip()->GetMedianTimePast());
    prevheights.resize(1);
    prevheights[0] = baseheight + 4;
    const Txid hash{tx.GetHash()};
    TryAddToMempool(tx_mempool, entry.Time(Now<NodeSeconds>()).FromTx(tx));
    BOOST_CHECK(!CheckFinalTxAtTip(*Assert(m_node.chainman->ActiveChain().Tip()), CTransaction{tx})); // Locktime fails
    BOOST_CHECK(TestSequenceLocks(CTransaction{tx}, tx_mempool)); // Sequence locks pass
    BOOST_CHECK(IsFinalTx(CTransaction(tx), m_node.chainman->ActiveChain().Tip()->nHeight + 2, m_node.chainman->ActiveChain().Tip()->GetMedianTimePast() + 1)); // Locktime passes 1 second later

    // mempool-dependent transactions (not added)
    tx = make_locked_tx(COutPoint{hash, 0}, /*sequence=*/0, /*lock_time=*/0);
    prevheights[0] = m_node.chainman->ActiveChain().Tip()->nHeight + 1;
    BOOST_CHECK(CheckFinalTxAtTip(*Assert(m_node.chainman->ActiveChain().Tip()), CTransaction{tx})); // Locktime passes
    BOOST_CHECK(TestSequenceLocks(CTransaction{tx}, tx_mempool)); // Sequence locks pass
    tx.vin[0].nSequence = 1;
    BOOST_CHECK(!TestSequenceLocks(CTransaction{tx}, tx_mempool)); // Sequence locks fail
    tx.vin[0].nSequence = CTxIn::SEQUENCE_LOCKTIME_TYPE_FLAG;
    BOOST_CHECK(TestSequenceLocks(CTransaction{tx}, tx_mempool)); // Sequence locks pass
    tx.vin[0].nSequence = CTxIn::SEQUENCE_LOCKTIME_TYPE_FLAG | 1;
    BOOST_CHECK(!TestSequenceLocks(CTransaction{tx}, tx_mempool)); // Sequence locks fail

    auto block_template = mining->createNewBlock(options, /*cooldown=*/false);
    BOOST_REQUIRE(block_template);

    // None of the of the absolute height/time locked tx should have made
    // it into the template because we still check IsFinalTx in CreateNewBlock,
    // but relative locked txs will if inconsistently added to mempool.
    // For now these will still generate a valid template until BIP68 soft fork
    CBlock block{block_template->getBlock()};
    BOOST_CHECK_EQUAL(block.vtx.size(), 3U);
    // However if we advance height by 1 and time by SEQUENCE_LOCK_TIME, all of them should be mined
    for (int i = 0; i < CBlockIndex::nMedianTimeSpan; ++i) {
        CBlockIndex* ancestor{Assert(m_node.chainman->ActiveChain().Tip()->GetAncestor(m_node.chainman->ActiveChain().Tip()->nHeight - i))};
        ancestor->nTime += SEQUENCE_LOCK_TIME; // Trick the MedianTimePast
    }
    m_node.chainman->ActiveChain().Tip()->nHeight++;
    clock.set(std::chrono::seconds{m_node.chainman->ActiveChain().Tip()->GetMedianTimePast() + 1});

    block_template = mining->createNewBlock(options, /*cooldown=*/false);
    BOOST_REQUIRE(block_template);
    block = block_template->getBlock();
    BOOST_CHECK_EQUAL(block.vtx.size(), 5U);
}

BOOST_AUTO_TEST_CASE(prioritised_mining)
{
    const auto txFirst{MineBlockInfoChain(*MakeMining()).txFirst};
    LOCK(cs_main);

    auto mining{MakeMining()};
    BOOST_REQUIRE(mining);

    BlockCreateOptions options{
        .coinbase_output_script = COINBASE_OUTPUT_SCRIPT,
    };

    CTxMemPool& tx_mempool{MakeMempool()};
    LOCK(tx_mempool.cs);

    TestMemPoolEntryHelper entry;

    // Test that a tx below min fee but prioritised is included
    CMutableTransaction tx{MakeTx(COutPoint{txFirst[0]->GetHash(), 0}, 5000000000LL)}; // 0 fee
    Txid hashFreePrioritisedTx = tx.GetHash();
    TryAddToMempool(tx_mempool, entry.Fee(0).Time(Now<NodeSeconds>()).SpendsCoinbase(true).FromTx(tx));
    tx_mempool.PrioritiseTransaction(hashFreePrioritisedTx, 5 * COIN);

    tx = MakeTx(COutPoint{txFirst[1]->GetHash(), 0}, 5000000000LL - 1000);
    // This tx has a low fee: 1000 satoshis
    Txid hashParentTx = tx.GetHash(); // save this txid for later use
    TryAddToMempool(tx_mempool, entry.Fee(1000).Time(Now<NodeSeconds>()).SpendsCoinbase(true).FromTx(tx));

    // This tx has a medium fee: 10000 satoshis
    tx = MakeTx(COutPoint{txFirst[2]->GetHash(), 0}, 5000000000LL - 10000);
    Txid hashMediumFeeTx = tx.GetHash();
    TryAddToMempool(tx_mempool, entry.Fee(10000).Time(Now<NodeSeconds>()).SpendsCoinbase(true).FromTx(tx));
    tx_mempool.PrioritiseTransaction(hashMediumFeeTx, -5 * COIN);

    // This tx also has a low fee, but is prioritised
    tx = MakeTx(COutPoint{hashParentTx, 0}, 5000000000LL - 1000 - 1000); // 1000 satoshi fee
    Txid hashPrioritsedChild = tx.GetHash();
    TryAddToMempool(tx_mempool, entry.Fee(1000).Time(Now<NodeSeconds>()).SpendsCoinbase(false).FromTx(tx));
    tx_mempool.PrioritiseTransaction(hashPrioritsedChild, 2 * COIN);

    // Test that transaction selection properly updates ancestor fee calculations as prioritised
    // parents get included in a block. Create a transaction with two prioritised ancestors, each
    // included by itself: FreeParent <- FreeChild <- FreeGrandchild.
    // When FreeParent is added, a modified entry will be created for FreeChild + FreeGrandchild
    // FreeParent's prioritisation should not be included in that entry.
    // When FreeChild is included, FreeChild's prioritisation should also not be included.
    tx = MakeTx(COutPoint{txFirst[3]->GetHash(), 0}, 5000000000LL); // 0 fee
    Txid hashFreeParent = tx.GetHash();
    TryAddToMempool(tx_mempool, entry.Fee(0).SpendsCoinbase(true).FromTx(tx));
    tx_mempool.PrioritiseTransaction(hashFreeParent, 10 * COIN);

    tx = MakeTx(COutPoint{hashFreeParent, 0}, 5000000000LL); // 0 fee
    Txid hashFreeChild = tx.GetHash();
    TryAddToMempool(tx_mempool, entry.Fee(0).SpendsCoinbase(false).FromTx(tx));
    tx_mempool.PrioritiseTransaction(hashFreeChild, 1 * COIN);

    tx = MakeTx(COutPoint{hashFreeChild, 0}, 5000000000LL); // 0 fee
    Txid hashFreeGrandchild = tx.GetHash();
    TryAddToMempool(tx_mempool, entry.Fee(0).SpendsCoinbase(false).FromTx(tx));

    auto block_template = mining->createNewBlock(options, /*cooldown=*/false);
    BOOST_REQUIRE(block_template);
    CBlock block{block_template->getBlock()};
    BOOST_REQUIRE_EQUAL(block.vtx.size(), 6U);
    BOOST_CHECK(block.vtx[1]->GetHash() == hashFreeParent);
    BOOST_CHECK(block.vtx[2]->GetHash() == hashFreePrioritisedTx);
    BOOST_CHECK(block.vtx[3]->GetHash() == hashParentTx);
    BOOST_CHECK(block.vtx[4]->GetHash() == hashPrioritsedChild);
    BOOST_CHECK(block.vtx[5]->GetHash() == hashFreeChild);
    for (size_t i=0; i<block.vtx.size(); ++i) {
        // The FreeParent and FreeChild's prioritisations should not impact the child.
        BOOST_CHECK(block.vtx[i]->GetHash() != hashFreeGrandchild);
        // De-prioritised transaction should not be included.
        BOOST_CHECK(block.vtx[i]->GetHash() != hashMediumFeeTx);
    }
}

// NOTE: These tests rely on CreateNewBlock doing its own self-validation!
BOOST_AUTO_TEST_CASE(CreateNewBlock_validity)
{
    auto mining{MakeMining()};
    BOOST_REQUIRE(mining);

    // Note that by default, these tests run with size accounting enabled.
    BlockCreateOptions options{
        .coinbase_output_script = COINBASE_OUTPUT_SCRIPT,
    };

    // Create and check a simple template
    std::unique_ptr<BlockTemplate> block_template = mining->createNewBlock(options, /*cooldown=*/false);
    BOOST_REQUIRE(block_template);

    BlockCreateOptions invalid_options{options};
    invalid_options.block_max_weight = DEFAULT_BLOCK_RESERVED_WEIGHT - 1;
    BOOST_CHECK_EXCEPTION(mining->createNewBlock(invalid_options, /*cooldown=*/false),
                          std::runtime_error,
                          HasReason("block_reserved_weight (8000) exceeds block_max_weight (7999)"));

    {
        CBlock block{block_template->getBlock()};
        {
            std::string reason;
            std::string debug;
            BOOST_REQUIRE(!mining->checkBlock(block, {.check_pow = false}, reason, debug));
            BOOST_REQUIRE_EQUAL(reason, "bad-txnmrklroot");
            BOOST_REQUIRE_EQUAL(debug, "hashMerkleRoot mismatch");
        }

        block.hashMerkleRoot = BlockMerkleRoot(block);

        {
            std::string reason;
            std::string debug;
            BOOST_REQUIRE(mining->checkBlock(block, {.check_pow = false}, reason, debug));
            BOOST_REQUIRE_EQUAL(reason, "");
            BOOST_REQUIRE_EQUAL(debug, "");
        }

        {
            // A block template does not have proof-of-work, but it might pass
            // verification by coincidence. Grind the nonce if needed:
            while (CheckProofOfWork(block.GetHash(), block.nBits, Assert(m_node.chainman)->GetParams().GetConsensus())) {
                block.nNonce++;
            }

            std::string reason;
            std::string debug;
            BOOST_REQUIRE(!mining->checkBlock(block, {.check_pow = true}, reason, debug));
            BOOST_REQUIRE_EQUAL(reason, "high-hash");
            BOOST_REQUIRE_EQUAL(debug, "proof of work failed");
        }
    }

    const CBlock template_block{block_template->getBlock()};
    const auto check_result{[&](auto mutate, BlockValidationResult expected_result, const std::string& expected_reason, bool check_merkle_root = false) {
        CBlock block{template_block};
        mutate(block);
        LOCK(cs_main);
        const BlockValidationState state{TestBlockValidity(m_node.chainman->ActiveChainstate(), block,
                                                           /*check_pow=*/false, check_merkle_root)};
        BOOST_CHECK(expected_reason.empty() ? state.IsValid() : state.IsInvalid());
        BOOST_CHECK_EQUAL(state.GetResult(), expected_result);
        BOOST_CHECK_EQUAL(state.GetRejectReason(), expected_reason);
    }};
    check_result([](CBlock&) {}, BlockValidationResult::BLOCK_RESULT_UNSET, "");
    check_result([](CBlock& block) { block.vtx.push_back(block.vtx.at(0)); },
                 BlockValidationResult::BLOCK_CONSENSUS, "bad-cb-multiple");
    check_result([](CBlock& block) { block.nBits ^= 1; },
                 BlockValidationResult::BLOCK_INVALID_HEADER, "bad-diffbits");
    check_result([](CBlock& block) { block.hashMerkleRoot = uint256::ONE; },
                 BlockValidationResult::BLOCK_MUTATED, "bad-txnmrklroot", /*check_merkle_root=*/true);
    {
        // Freeze the clock, so that the time cannot advance between setting nTime and validation
        const FakeNodeClock clock{};
        check_result([](CBlock& block) { block.nTime = TicksSinceEpoch<std::chrono::seconds>(NodeClock::now()) + MAX_FUTURE_BLOCK_TIME + 1; },
                     BlockValidationResult::BLOCK_TIME_FUTURE, "time-too-new");
    }

    // Advancing the tip makes the template stale: its parent is no longer the tip
    MineBlockInfoChain(*mining);
    check_result([](CBlock&) {}, BlockValidationResult::BLOCK_PREV_NOT_TIP, "inconclusive-not-best-prevblk");
}

BOOST_AUTO_TEST_CASE(block_template_manager)
{
    auto& block_template_manager = *Assert(m_node.block_template_manager);
    BlockCreateOptions options;
    options.use_mempool = false;
    auto block_template = block_template_manager.CreateNewTemplate(options);
    const CBlock& block{block_template->block};
    // Without the mempool the template holds only the coinbase, and the per-tx
    // fee/sigops vectors exclude it.
    BOOST_CHECK_EQUAL(block.vtx.size(), 1U);
    BOOST_CHECK(block.vtx[0]->IsCoinBase());
    BOOST_CHECK(block_template->vTxFees.empty());
    BOOST_CHECK(block_template->vTxSigOpsCost.empty());
}

BOOST_AUTO_TEST_CASE(block_template_manager_lifetime)
{
    auto mining{MakeMining()};
    auto block_template{mining->createNewBlock({.use_mempool = false}, /*cooldown=*/false)};
    BOOST_REQUIRE(block_template);

    // IPC client templates may be destroyed asynchronously after shutdown has
    // already reset the manager.
    std::weak_ptr<node::BlockTemplateManager> weak_manager{m_node.block_template_manager};
    m_node.block_template_manager.reset();
    BOOST_CHECK(weak_manager.expired());
    block_template.reset();
}

BOOST_FIXTURE_TEST_CASE(template_memory_usage, TestChain100Setup)
{
    // Prepare overlapping templates from two mining clients: the first holds
    // tx1, and the second holds both tx1 and tx2.
    // Then evict transactions and release templates to check that, while any
    // client template still references a transaction outside the mempool, its
    // memory usage is counted once.
    //
    // Reported usage consists of each template's overhead (its own vectors,
    // counted regardless of the mempool) plus the transactions it references
    // that are no longer in the mempool. The coinbase is not counted.
    auto client1{interfaces::MakeMining(m_node, /*wait_loaded=*/false)};
    auto client2{interfaces::MakeMining(m_node, /*wait_loaded=*/false)};
    const auto usage = [&] { return client2->getMemoryLoad().non_mempool_bytes; };

    BOOST_CHECK_EQUAL(usage(), 0U);
    auto empty_template{client1->createNewBlock({.use_mempool = false}, /*cooldown=*/false)};
    BOOST_REQUIRE(empty_template);
    BOOST_REQUIRE_EQUAL(empty_template->getBlock().vtx.size(), 1U);
    // Only the overhead is reported: the coinbase transaction is not counted.
    const uint64_t empty_template_overhead{usage()};
    BOOST_CHECK_GT(empty_template_overhead, 0U);

    // Mine one more block so two separate coinbase outputs are spendable.
    mineBlocks(1);

    // Transactions still in the mempool are not counted, even when templates
    // reference them, so creating templates for tx1 and tx2 only adds their
    // overhead. This is verified below, when evicting a transaction adds
    // exactly its own memory usage.
    const CScript destination{GetScriptForDestination(WitnessV0KeyHash(coinbaseKey.GetPubKey()))};
    const auto tx1{MakeTransactionRef(CreateValidMempoolTransaction(
        m_coinbase_txns[0], /*input_vout=*/0, /*input_height=*/1,
        coinbaseKey, destination, /*output_amount=*/49 * COIN))};
    auto template1{client1->createNewBlock({}, /*cooldown=*/false)};
    BOOST_REQUIRE(template1);
    BOOST_REQUIRE_EQUAL(template1->getBlock().vtx.size(), 2U);
    const uint64_t template1_overhead{usage() - empty_template_overhead};
    BOOST_CHECK_GT(template1_overhead, 0U);

    // The second template will contain both tx1 and tx2.
    const auto tx2{MakeTransactionRef(CreateValidMempoolTransaction(
        m_coinbase_txns[1], /*input_vout=*/0, /*input_height=*/2,
        coinbaseKey, destination, /*output_amount=*/49 * COIN))};
    auto template2{client2->createNewBlock({}, /*cooldown=*/false)};
    BOOST_REQUIRE(template2);
    BOOST_REQUIRE_EQUAL(template2->getBlock().vtx.size(), 3U);
    const uint64_t template2_overhead{usage() - empty_template_overhead - template1_overhead};
    BOOST_CHECK_GT(template2_overhead, 0U);
    const uint64_t all_overhead{empty_template_overhead + template1_overhead + template2_overhead};

    // Only templates returned through the Mining interface contribute to usage.
    // Create a template directly through the manager, as the getblocktemplate RPC
    // does, and keep it alive after releasing the client templates below to check
    // that its transaction references do not contribute to the reported usage.
    auto& manager{*Assert(m_node.block_template_manager)};
    auto untracked_template{manager.CreateNewTemplate({})};
    BOOST_REQUIRE_EQUAL(untracked_template->block.vtx.size(), 3U);

    // Use removeRecursive to simulate mempool eviction without mining a block
    // or releasing the templates.
    auto& mempool{*Assert(m_node.mempool)};
    {
        LOCK(mempool.cs);
        mempool.removeRecursive(*tx2, MemPoolRemovalReason::SIZELIMIT);
    }
    // The second client template still references tx2 after eviction, so its
    // memory contributes to usage until that template is released. tx1 is
    // still in the mempool and is excluded from usage.
    const size_t tx2_usage{RecursiveDynamicUsage(tx2)};
    BOOST_REQUIRE_GT(tx2_usage, 0U);
    BOOST_CHECK_EQUAL(usage(), all_overhead + tx2_usage);
    {
        LOCK(mempool.cs);
        mempool.removeRecursive(*tx1, MemPoolRemovalReason::SIZELIMIT);
    }
    // tx1 is shared by two clients' templates, but must be counted just once.
    const size_t tx1_usage{RecursiveDynamicUsage(tx1)};
    BOOST_REQUIRE_GT(tx1_usage, 0U);
    BOOST_CHECK_EQUAL(usage(), all_overhead + tx1_usage + tx2_usage);
    manager.SanityCheck();

    // Re-entry into the mempool must stop attributing tx1 to templates.
    {
        LOCK(cs_main);
        const auto result{m_node.chainman->ProcessTransaction(tx1)};
        BOOST_REQUIRE(result.m_result_type == MempoolAcceptResult::ResultType::VALID);
    }
    BOOST_CHECK_EQUAL(usage(), all_overhead + tx2_usage);
    {
        LOCK(mempool.cs);
        mempool.removeRecursive(*tx1, MemPoolRemovalReason::SIZELIMIT);
    }
    BOOST_CHECK_EQUAL(usage(), all_overhead + tx1_usage + tx2_usage);

    // The templates, not the Mining interface that created them, own the accounting.
    client1.reset();
    BOOST_CHECK_EQUAL(usage(), all_overhead + tx1_usage + tx2_usage);
    template2.reset();
    BOOST_CHECK_EQUAL(usage(), empty_template_overhead + template1_overhead + tx1_usage);
    manager.SanityCheck();
    template1.reset();
    // Local transaction references and the untracked template still exist, but
    // they do not contribute now that no client template references these
    // transactions.
    BOOST_CHECK_EQUAL(usage(), empty_template_overhead);
    empty_template.reset();
    BOOST_CHECK_EQUAL(usage(), 0U);
    manager.SanityCheck();
}

BOOST_AUTO_TEST_SUITE_END()
