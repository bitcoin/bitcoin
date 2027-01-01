// Copyright (c) 2011-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <bench/bench.h>
#include <chain.h>
#include <chainparams.h>
#include <consensus/consensus.h>
#include <consensus/merkle.h>
#include <consensus/validation.h>
#include <pow.h>
#include <primitives/block.h>
#include <primitives/transaction.h>
#include <random.h>
#include <script/script.h>
#include <sync.h>
#include <test/util/setup_common.h>
#include <uint256.h>
#include <util/check.h>
#include <validation.h>

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>


static void DuplicateInputs(benchmark::Bench& bench)
{
    const auto testing_setup = MakeNoLogFileContext<const TestingSetup>();

    const CScript SCRIPT_PUB{CScript(OP_TRUE)};

    const CChainParams& chainparams = Params();

    CBlock block{};

    LOCK(cs_main);
    CBlockIndex* pindexPrev = testing_setup->m_node.chainman->ActiveChain().Tip();
    assert(pindexPrev != nullptr);
    block.nBits = GetNextWorkRequired(pindexPrev, &block, chainparams.GetConsensus());
    block.nNonce = 0;
    auto nHeight = pindexPrev->nHeight + 1;

    // Make a coinbase TX
    const CTransactionRef coinbaseTx{MakeTransactionRef(CTransaction{
        /*inputs=*/{
            CTxIn{COutPoint{}, CScript{} << nHeight << OP_0},
        },
        /*outputs=*/{
            CTxOut{GetBlockSubsidy(nHeight, chainparams.GetConsensus()), SCRIPT_PUB},
        },
    })};

    const CTransaction naughty_tx_size_template{
        /*inputs=*/{},
        /*outputs=*/{
            CTxOut{0, SCRIPT_PUB},
        },
    };

    uint64_t n_inputs = (((MAX_BLOCK_SERIALIZED_SIZE / WITNESS_SCALE_FACTOR) - (coinbaseTx->ComputeTotalSize() + naughty_tx_size_template.ComputeTotalSize())) / 41) - 100;
    std::vector<CTxIn> naughty_inputs;
    naughty_inputs.reserve(n_inputs);
    for (uint64_t x = 0; x < (n_inputs - 1); ++x) {
        naughty_inputs.emplace_back(Txid::FromUint256(GetRandHash()), /*nOut=*/0, CScript(), /*nSequenceIn=*/0);
    }
    naughty_inputs.emplace_back(naughty_inputs.back());

    block.vtx.push_back(coinbaseTx);
    block.vtx.push_back(std::make_shared<const CTransaction>(
        /*inputs=*/std::move(naughty_inputs),
        /*outputs=*/std::vector<CTxOut>{
            CTxOut{0, SCRIPT_PUB},
        }
    ));

    block.hashMerkleRoot = BlockMerkleRoot(block);

    bench.run([&] {
        BlockValidationState cvstate{};
        assert(!CheckBlock(block, cvstate, chainparams.GetConsensus(), false, false));
        assert(cvstate.GetRejectReason() == "bad-txns-inputs-duplicate");
    });
}

BENCHMARK(DuplicateInputs);
