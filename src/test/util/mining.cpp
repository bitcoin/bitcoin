// Copyright (c) 2019-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <test/util/mining.h>

#include <addresstype.h>
#include <chain.h>
#include <chainparams.h>
#include <consensus/merkle.h>
#include <consensus/validation.h>
#include <key_io.h>
#include <node/block_template_manager.h>
#include <node/block_validation_state_catcher.h>
#include <node/context.h>
#include <node/miner.h>
#include <pow.h>
#include <primitives/block.h>
#include <primitives/transaction.h>
#include <script/script.h>
#include <sync.h>
#include <test/util/script.h>
#include <uint256.h>
#include <util/check.h>
#include <validation.h>
#include <validationinterface.h>
#include <versionbits.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <utility>

using kernel::AbortFailure;
using kernel::FlushResult;
using node::NodeContext;

COutPoint generatetoaddress(const NodeContext& node, const std::string& address)
{
    const auto dest = DecodeDestination(address);
    assert(IsValidDestination(dest));
    return MineBlock(node, {
        .coinbase_output_script = GetScriptForDestination(dest),
    });
}

std::vector<std::shared_ptr<CBlock>> CreateBlockChain(size_t total_height, const CChainParams& params)
{
    std::vector<std::shared_ptr<CBlock>> ret{total_height};
    auto time{params.GenesisBlock().nTime};
    // NOTE: here `height` does not correspond to the block height but the block height - 1.
    for (size_t height{0}; height < total_height; ++height) {
        CBlock& block{*(ret.at(height) = std::make_shared<CBlock>())};

        CMutableTransaction coinbase_tx;
        coinbase_tx.nLockTime = static_cast<uint32_t>(height);
        coinbase_tx.vin = {
            CTxIn{
                COutPoint{},
                CScript{} << (height + 1) << OP_0, // Always include OP_0 as a dummy extraNonce.
                CTxIn::MAX_SEQUENCE_NONFINAL,      // Make sure timelock is enforced.
            },
        };
        coinbase_tx.vout = {
            CTxOut{GetBlockSubsidy(height + 1, params.GetConsensus()), P2WSH_OP_TRUE},
        };
        block.vtx = {MakeTransactionRef(std::move(coinbase_tx))};

        block.nVersion = VERSIONBITS_LAST_OLD_BLOCK_VERSION;
        block.hashPrevBlock = (height >= 1 ? *ret.at(height - 1) : params.GenesisBlock()).GetHash();
        block.hashMerkleRoot = BlockMerkleRoot(block);
        block.nTime = ++time;
        block.nBits = params.GenesisBlock().nBits;
        block.nNonce = 0;

        while (!CheckProofOfWork(block.GetHash(), block.nBits, params.GetConsensus())) {
            ++block.nNonce;
            assert(block.nNonce);
        }
    }
    return ret;
}

void SwitchBlockParent(CBlock& block, const CBlockIndex& parent, uint32_t new_time, const Consensus::Params& params)
{
    // Replacing the reward with the subsidy would discard any transaction fees.
    Assert(block.vtx.size() == 1);
    block.hashPrevBlock = parent.GetBlockHash();
    block.nTime = new_time;
    block.nBits = GetNextWorkRequired(&parent, &block, params);
    const int height{parent.nHeight + 1};
    CMutableTransaction tx_coinbase{*block.vtx.at(0)};
    tx_coinbase.nLockTime = static_cast<uint32_t>(parent.nHeight);
    // Always pad with OP_0 as dummy extraNonce (also avoids bad-cb-length error for block <=16)
    tx_coinbase.vin.at(0).scriptSig = CScript{} << height << OP_0;
    tx_coinbase.vout.at(0).nValue = GetBlockSubsidy(height, params);
    block.vtx.at(0) = MakeTransactionRef(std::move(tx_coinbase));
    block.hashMerkleRoot = BlockMerkleRoot(block);
}

bool BuildChain(const NodeContext& node, const CBlockIndex* pindex,
    const CScript& coinbase_script_pub_key,
    size_t length,
    std::vector<std::shared_ptr<CBlock>>& chain)
{
    auto& block_template_manager{*Assert(node.block_template_manager)};
    const Consensus::Params& consensus{Assert(node.chainman)->GetConsensus()};

    chain.resize(length);
    for (auto& chain_block : chain) {
        auto block_template{block_template_manager.CreateNewTemplate({
            .use_mempool = false,
            .coinbase_output_script = coinbase_script_pub_key,
        })};
        CBlock block{block_template->block};

        // The template is built on the active tip, so repoint it at pindex.
        SwitchBlockParent(block, *pindex, /*new_time=*/pindex->nTime + 1, consensus);

        while (!CheckProofOfWork(block.GetHash(), block.nBits, consensus)) ++block.nNonce;

        chain_block = std::make_shared<CBlock>(std::move(block));

        BlockValidationState state;
        if (!Assert(node.chainman)->ProcessNewBlockHeaders({{*chain_block}}, true, state, &pindex)) {
            return false;
        }
    }

    return true;
}

COutPoint MineBlock(const NodeContext& node, const node::BlockCreateOptions& assembler_options)
{
    auto block = PrepareBlock(node, assembler_options);
    auto valid = MineBlock(node, block);
    assert(!valid.IsNull());
    return valid;
}

COutPoint MineBlock(const NodeContext& node, std::shared_ptr<CBlock>& block)
{
    while (!CheckProofOfWork(block->GetHash(), block->nBits, Params().GetConsensus())) {
        ++block->nNonce;
        assert(block->nNonce);
    }

    return ProcessBlock(node, block);
}

COutPoint ProcessBlock(const NodeContext& node, const std::shared_ptr<CBlock>& block)
{
    auto& chainman{*Assert(node.chainman)};
    const auto old_height = WITH_LOCK(chainman.GetMutex(), return chainman.ActiveHeight());
    bool new_block;
    node::BlockValidationStateCatcher bvsc{block->GetHash()};
    node.validation_signals->RegisterValidationInterface(&bvsc);
    FlushResult<void, AbortFailure> process_result;
    const bool processed{chainman.ProcessNewBlock(block, true, true, &new_block, process_result)};
    assert(process_result);
    const bool duplicate{!new_block && processed};
    assert(!duplicate);
    node.validation_signals->UnregisterValidationInterface(&bvsc);
    node.validation_signals->SyncWithValidationInterfaceQueue();
    const bool was_valid{bvsc.m_state && bvsc.m_state->IsValid()};
    assert(old_height + was_valid == WITH_LOCK(chainman.GetMutex(), return chainman.ActiveHeight()));

    if (was_valid) return {block->vtx[0]->GetHash(), 0};
    return {};
}

std::shared_ptr<CBlock> PrepareBlock(const NodeContext& node,
                                     const node::BlockCreateOptions& assembler_options)
{
    auto& block_template_manager = *Assert(node.block_template_manager);
    auto block_template = block_template_manager.CreateNewTemplate(assembler_options);
    auto block = std::make_shared<CBlock>(block_template->block);

    LOCK(cs_main);
    block->nTime = Assert(node.chainman)->ActiveChain().Tip()->GetMedianTimePast() + 1;
    block->hashMerkleRoot = BlockMerkleRoot(*block);

    return block;
}
