// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <script/pqsb.h>
#include <script/script.h>
#include <test/fuzz/fuzz.h>

#include <cassert>

FUZZ_TARGET(pqsb_script)
{
    const CScript script{buffer.begin(), buffer.end()};
    if (const auto lock{pqsb::ParseScript(script)}) {
        assert(lock->params.IsValid());
        assert(pqsb::BuildScript(*lock) == script);
    }
}
