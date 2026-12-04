// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit/.

#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

#define MLD_CONFIG_PARAMETER_SET 65
#define MLD_CONFIG_NAMESPACE_PREFIX bitcoin_test_mldsa65
#define MLD_CONFIG_NO_RANDOMIZED_API
#define MLD_CONFIG_SERIAL_FIPS202_ONLY
#include "mldsa_native.h"

#include "src/common.h"
#include "src/ct.h"

// Bytes come from stdin so the test seed never appears in process arguments.
int main(int argc, char** argv)
{
    if (argc != 2) return 1;
    const int sign = strcmp(argv[1], "sign") == 0;
    if (!sign && strcmp(argv[1], "pubkey") != 0) return 1;
#ifdef _WIN32
    if (_setmode(_fileno(stdin), _O_BINARY) == -1) return 1;
#endif
    uint8_t seed[32], msg[32], rnd[32];
    uint8_t pk[MLDSA_PUBLICKEYBYTES(65)], sk[MLDSA_SECRETKEYBYTES(65)], sig[MLDSA_BYTES(65)];
    const char context[] = "BitcoinRegtestMLDSA65Sig/v1";
    uint8_t prefix[2 + sizeof(context) - 1] = {0, sizeof(context) - 1};
    memcpy(prefix + 2, context, sizeof(context) - 1);

    int ok = fread(seed, 1, sizeof(seed), stdin) == sizeof(seed);
    if (ok && sign) {
        ok = fread(msg, 1, sizeof(msg), stdin) == sizeof(msg) && fread(rnd, 1, sizeof(rnd), stdin) == sizeof(rnd);
    }
    ok = ok && fgetc(stdin) == EOF && bitcoin_test_mldsa65_keypair_internal(pk, sk, seed) == 0;
    if (ok && sign) {
        ok = bitcoin_test_mldsa65_signature_internal(sig, msg, sizeof(msg), prefix, sizeof(prefix), rnd, sk, 0) == 0;
    }
    mld_zeroize(seed, sizeof(seed));
    mld_zeroize(rnd, sizeof(rnd));
    mld_zeroize(sk, sizeof(sk));
    if (!ok) return 1;
    const uint8_t* bytes = sign ? sig : pk;
    for (size_t pos = 0; pos < (sign ? sizeof(sig) : sizeof(pk)); ++pos) {
        if (printf("%02x", (unsigned int)bytes[pos]) < 0) return 1;
    }
    return puts("") < 0;
}

#include "mldsa_native.c"
