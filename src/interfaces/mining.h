// Copyright (c) 2024-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_INTERFACES_MINING_H
#define BITCOIN_INTERFACES_MINING_H

#include <consensus/amount.h>
#include <interfaces/types.h>
#include <node/mining_types.h>
#include <primitives/block.h>
#include <primitives/transaction.h>
#include <uint256.h>
#include <util/time.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace node {
struct NodeContext;
} // namespace node

namespace interfaces {

//! Block template interface
class BlockTemplate
{
public:
    virtual ~BlockTemplate() = default;

    /**
    * Block header. Its nTime is a suggested timestamp; submitSolution()
    * takes the final one.
    *
    * @note On testnet3 and testnet4 a block more than 20 minutes after the
    *       previous block MUST use the minimum difficulty. Never roll more
    *       than 20 minutes past the previous block's time on these networks,
    *       or the block is invalid (bad-diffbits).
    *       waitNext() returns a minimum difficulty template once that point
    *       is reached.
    */
    virtual CBlockHeader getBlockHeader() = 0;
    /** Return the block currently stored in the template.
     * Initially contains the coinbase supplied to TxCollection::makeTemplate(),
     * if any; otherwise contains a node-generated dummy coinbase that should
     * not be used for mining. For templates from Mining::createNewBlock(), the
     * dummy may not match a transaction constructed from getCoinbaseTx().
     * A call to submitSolution() replaces the stored coinbase. */
    virtual CBlock getBlock() = 0;

    // Fees per transaction, not including coinbase transaction. Throws for
    // externally generated templates.
    virtual std::vector<CAmount> getTxFees() = 0;
    // Sigop cost per transaction, not including coinbase transaction. Throws
    // for externally generated templates.
    virtual std::vector<int64_t> getTxSigops() = 0;

    /** Return fields needed to construct a coinbase transaction.
     * Throws for externally generated templates. */
    virtual node::CoinbaseTx getCoinbaseTx() = 0;

    /**
     * Compute merkle path to the coinbase transaction
     *
     * @return merkle path ordered from the deepest
     */
    virtual std::vector<uint256> getCoinbaseMerklePath() = 0;

    /**
     * Construct and broadcast the block. Modifies the template in place,
     * updating the fields listed below as well as the merkle root.
     *
     * @param[in] version version block header field
     * @param[in] timestamp time block header field (unix timestamp)
     * @param[in] nonce nonce block header field
     * @param[in] coinbase complete coinbase transaction (including witness)
     * @param[out] reason failure reason (BIP22)
     * @param[out] debug  more detailed rejection reason
     *
     * @note Unlike the submitblock RPC, this method does not call
     *       UpdateUncommittedBlockStructures to add a missing coinbase witness
     *       reserved value. Callers must provide a complete coinbase transaction,
     *       including the witness when a witness commitment is present.
     *
     * @note for heights <= 16, the BIP34 height push in getCoinbaseTx().script_sig_prefix
     *       is only one byte long, so the coinbase scriptSig needs at least
     *       one additional byte of data to avoid bad-cb-length.
     *
     * @returns true if the block was accepted as a new block
     */
    virtual bool submitSolution(uint32_t version, uint32_t timestamp, uint32_t nonce, CTransactionRef coinbase, std::string& reason, std::string& debug) = 0;

    //! Deprecated older method preserved to return an explicit error for IPC
    //! clients using mining.capnp @7.
    [[noreturn]] virtual bool submitSolutionOld7(uint32_t, uint32_t, uint32_t, CTransactionRef)
    {
        throw std::runtime_error("Old submitSolution (@7) not supported. Please update your client!");
    }

    /**
     * Waits for fees in the next block to rise, a new tip or the timeout.
     *
     * @param[in] options   Control the timeout (default forever) and by how much total fees
     *                      for the next block should rise (default infinite).
     *                      Throws std::runtime_error if the timeout is negative or NaN.
     *
     * @returns a new BlockTemplate or nothing if the timeout occurs.
     *
     * On testnet this will additionally return a template with difficulty 1 if
     * the tip is more than 20 minutes old.
     *
     * Throws for externally generated templates.
     */
    virtual std::unique_ptr<BlockTemplate> waitNext(node::BlockWaitOptions options = {}) = 0;

    /**
     * Interrupts the current wait for the next block template.
     *
     * Throws for externally generated templates.
     */
    virtual void interruptWait() = 0;
};

/**
 * Collect transactions in a client-specified order and later assemble and
 * validate them as a block template.
 *
 * Usage:
 * - Call Mining::collectTxs() with the requested wtxids in final block order.
 * - Use unknownTxPos() to learn which transactions are still missing.
 * - Provide missing transactions with addMissingTxs().
 * - Once all requested transactions are available, call makeTemplate() to
 *   validate the requested prevhash and build a block template.
 */
class TxCollection
{
public:
    virtual ~TxCollection() = default;

    //! Return the zero-based positions of transactions that are still missing.
    virtual std::vector<uint32_t> unknownTxPos() = 0;

    /**
     * Add transactions that were missing from the initial collection.
     *
     * The list is checked for null entries and unexpected or duplicate wtxids
     * before any transaction is added, so a failed call leaves the collection
     * unchanged. Transactions provided in earlier calls may be submitted again.
     *
     * @throws std::runtime_error on a null transaction, a wtxid not part of
     *         the collection, a duplicate wtxid within the list, or a
     *         list with more transactions than the whole collection.
     */
    virtual void addMissingTxs(const std::vector<CTransactionRef>& txs) = 0;

    /**
     * Construct a block template using the collected transactions in their
     * requested order.
     *
     * Requires all requested transactions to be present, and prevhash to
     * match the current tip.
     *
     * The resulting block is validated with the same final TestBlockValidity()
     * call used by checkBlock(), with the proof-of-work and merkle-root checks
     * disabled.
     *
     * Possible @p reason values:
     * - `missing-txs`: one or more requested transactions have not been
     *   provided yet
     * - `inconclusive-not-best-prevblk`: the requested prevhash does not
     *   match the current tip
     * - otherwise BIP-22 style
     *
     * @param[in] prevhash hash of the tip the template must build on top of
     * @param[in] coinbase optional coinbase transaction to validate the block
     *                     with. When null, a node-generated dummy
     *                     coinbase is used.
     * @param[out] reason  failure reason; see above
     * @param[out] debug   more detailed rejection reason
     * @returns            block template on success, otherwise nullptr
     */
    virtual std::unique_ptr<BlockTemplate> makeTemplate(uint256 prevhash,
                                                        CTransactionRef coinbase,
                                                        std::string& reason,
                                                        std::string& debug) = 0;
};

//! Interface giving clients (RPC, Stratum v2 Template Provider in the future)
//! ability to create block templates.
class Mining
{
public:
    virtual ~Mining() = default;

    //! If this chain is exclusively used for testing
    virtual bool isTestChain() = 0;

    //! Returns whether IBD is still in progress.
    virtual bool isInitialBlockDownload() = 0;

    //! Returns the hash and height for the tip of this chain
    virtual std::optional<BlockRef> getTip() = 0;

    /**
     * Waits for the connected tip to change. During node initialization, this will
     * wait until the tip is connected (regardless of `timeout`).
     *
     * @param[in] current_tip block hash of the current chain tip. Function waits
     *                        for the chain tip to differ from this.
     * @param[in] timeout     how long to wait for a new tip (default is forever).
     *                        Throws std::runtime_error if negative or NaN.
     *
     * @retval BlockRef hash and height of the current chain tip after this call.
     * @retval std::nullopt if the node is shut down or interrupt() is called.
     */
    virtual std::optional<BlockRef> waitTipChanged(uint256 current_tip, MillisecondsDouble timeout = MillisecondsDouble::max()) = 0;

   /**
     * Construct a new block template.
     *
     * @param[in] options options for creating the block
     * @param[in] cooldown wait for tip to be connected and IBD to complete.
     *                     If the best header is ahead of the tip, wait for the
     *                     tip to catch up. It's recommended to disable this on
     *                     regtest and signets with only one miner, as these
     *                     could stall.
     * @retval BlockTemplate a block template.
     * @retval std::nullptr if the node is shut down or interrupt() is called.
     */
    virtual std::unique_ptr<BlockTemplate> createNewBlock(const node::BlockCreateOptions& options = {}, bool cooldown = true) = 0;

    /**
     * Interrupts createNewBlock and waitTipChanged.
     */
    virtual void interrupt() = 0;

    /**
     * Checks if a given block is valid.
     *
     * @param[in] block       the block to check
     * @param[in] options     verification options: the proof-of-work check can be
     *                        skipped in order to verify a template generated by
     *                        external software.
     * @param[out] reason     failure reason (BIP22)
     * @param[out] debug      more detailed rejection reason
     * @returns               whether the block is valid
     *
     * For signets the challenge verification is skipped when check_pow is false.
     */
    virtual bool checkBlock(const CBlock& block, const node::BlockCheckOptions& options, std::string& reason, std::string& debug) = 0;

    /**
     * Process a fully assembled block.
     *
     * Similar to the submitblock RPC. Accepts a complete block, validates
     * it, and if accepted as new, processes it into chainstate. Accepted
     * blocks may then be announced to peers through normal validation signals.
     *
     * @param[in]  block  the complete block to submit
     * @param[out] reason failure reason (BIP22)
     * @param[out] debug  more detailed rejection reason
     * @returns           true if the block was accepted as a new block. Returns
     *                    false and sets reason if the block is a duplicate or
     *                    the validation result is inconclusive.
     *
     * @note Unlike the submitblock RPC, this method does not call
     *       UpdateUncommittedBlockStructures to add a missing coinbase witness
     *       reserved value. Callers must submit a fully formed block, including
     *       the coinbase witness when a witness commitment is present.
     */
    virtual bool submitBlock(const CBlock& block, std::string& reason, std::string& debug) = 0;

    /**
     * Fetch raw transactions from the mempool by txid.
     *
     * @param[in] txids   transaction ids to look up
     * @returns           one entry per requested txid containing the
     *                    transaction if found, otherwise nullptr
     */
    virtual std::vector<CTransactionRef> getTransactionsByTxID(const std::vector<Txid>& txids) = 0;

    /**
     * Fetch raw transactions from the mempool by wtxid.
     *
     * @param[in] wtxids   witness transaction ids to look up
     * @returns            one entry per requested wtxid containing the
     *                     transaction if found, otherwise nullptr
     */
    virtual std::vector<CTransactionRef> getTransactionsByWitnessID(const std::vector<Wtxid>& wtxids) = 0;

    /**
     * Look up transactions by witness id and keep references to any that are
     * currently in the mempool.
     *
     * @param[in] wtxids transaction witness ids in the requested block order
     * @returns          a collection holding the available transactions and
     *                   tracking which requested transactions are missing
     * @throws std::runtime_error if the same wtxid is requested more than once,
     *         or the list exceeds MAX_BLOCK_WEIGHT / MIN_TRANSACTION_WEIGHT.
     */
    virtual std::unique_ptr<TxCollection> collectTxs(const std::vector<Wtxid>& wtxids) = 0;

    //! Get internal node context. Useful for RPC and testing,
    //! but not accessible across processes.
    virtual const node::NodeContext* context() { return nullptr; }
};

//! Return implementation of Mining interface.
//!
//! @param[in] wait_loaded waits for chainstate data to be loaded and a
//!                        chain tip to be connected before
//!                        returning. Used to prevent external clients from
//!                        being able to crash the node during startup.
std::unique_ptr<Mining> MakeMining(const node::NodeContext& node, bool wait_loaded=true);

} // namespace interfaces

#endif // BITCOIN_INTERFACES_MINING_H
