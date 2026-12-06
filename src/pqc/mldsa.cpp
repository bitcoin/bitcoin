// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <pqc/mldsa.h>

#include <openssl/err.h>
#include <openssl/evp.h>

#include <memory>

namespace pqc {
namespace {

struct PKeyDeleter {
    void operator()(EVP_PKEY* pkey) const { EVP_PKEY_free(pkey); }
};

struct MdCtxDeleter {
    void operator()(EVP_MD_CTX* ctx) const { EVP_MD_CTX_free(ctx); }
};

using PKeyPtr = std::unique_ptr<EVP_PKEY, PKeyDeleter>;
using MdCtxPtr = std::unique_ptr<EVP_MD_CTX, MdCtxDeleter>;

} // namespace

bool VerifyMLDSA65(std::span<const unsigned char> pubkey,
                   std::span<const unsigned char> msg,
                   std::span<const unsigned char> sig)
{
    if (pubkey.size() != MLDSA65_PUBKEY_SIZE || sig.size() != MLDSA65_SIG_SIZE) {
        return false;
    }

    PKeyPtr key{EVP_PKEY_new_raw_public_key(EVP_PKEY_ML_DSA_65, nullptr, pubkey.data(), pubkey.size())};
    if (!key) {
        ERR_clear_error();
        return false;
    }

    MdCtxPtr ctx{EVP_MD_CTX_new()};
    if (!ctx) {
        ERR_clear_error();
        return false;
    }

    // Pure ML-DSA: no pre-hash, the message is passed as-is.
    if (EVP_DigestVerifyInit(ctx.get(), nullptr, nullptr, nullptr, key.get()) != 1) {
        ERR_clear_error();
        return false;
    }

    const int ret{EVP_DigestVerify(ctx.get(), sig.data(), sig.size(), msg.data(), msg.size())};
    if (ret != 1) {
        // A failed verification is expected input, not a program error. Do not
        // let the OpenSSL error queue grow over the life of the process.
        ERR_clear_error();
        return false;
    }
    return true;
}

} // namespace pqc
