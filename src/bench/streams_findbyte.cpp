// Copyright (c) 2023-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <bench/bench.h>
#include <streams.h>
#include <test/util/setup_common.h>
#include <util/check.h>
#include <util/fs.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <vector>

static void FindByte(benchmark::Bench& bench)
{
    const auto testing_setup{MakeNoLogFileContext<const BasicTestingSetup>(ChainType::REGTEST)};
    AutoFile file{fsbridge::fopen(testing_setup->m_path_root / "streams_tmp", "w+b")};
    const size_t file_size = 200;
    uint8_t data[file_size] = {0};
    data[file_size - 1] = 1;
    file << data;
    file.seek(0, SEEK_SET);
    BufferedFile bf{file, /*nBufSize=*/file_size + 1, /*nRewindIn=*/file_size};

    // Fill the buffer before copying it so even the first search needs no file reads
    bf.SkipTo(file_size);
    std::vector<BufferedFile> inputs(1024, bf);
    bench.batch(inputs.size())
        .setup([&] {
            for (auto& input : inputs) assert(input.SetPos(0));
        })
        .run([&] {
            for (auto& input : inputs) input.FindByte(std::byte{1});
        });

    for (const auto& input : inputs) assert(input.GetPos() == file_size - 1);
    assert(file.fclose() == 0);
}

BENCHMARK(FindByte);
