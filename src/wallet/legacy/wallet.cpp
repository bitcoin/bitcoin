// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#include <wallet/legacy/wallet.h>

namespace wallet {
namespace legacy_migration {

WalletDatabase& LegacyWallet::GetDatabase() const
{
    return GetBDBRODatabase();
}

BerkeleyRODatabase& LegacyWallet::GetBDBRODatabase() const
{
    Assert(m_bdbro_database);
    return *m_bdbro_database;
}

DBErrors LegacyWallet::ReorderTransactions()
{
    LOCK(cs_legacy_wallet);

    // Old wallets didn't have any defined order for transactions
    // Probably a bad idea to change the output of this

    // First: get all CWalletTx into a sorted-by-time multimap.
    typedef std::multimap<int64_t, CWalletTx*> TxItems;
    TxItems txByTime;

    for (auto& entry : mapWallet)
    {
        CWalletTx* wtx = &entry.second;
        txByTime.insert(std::make_pair(wtx->nTimeReceived, wtx));
    }

    int64_t nOrderPosNext = 0;
    std::vector<int64_t> nOrderPosOffsets;
    for (TxItems::iterator it = txByTime.begin(); it != txByTime.end(); ++it)
    {
        CWalletTx *const pwtx = (*it).second;
        int64_t& nOrderPos = pwtx->nOrderPos;

        if (nOrderPos == -1)
        {
            nOrderPos = nOrderPosNext++;
            nOrderPosOffsets.push_back(nOrderPos);
        }
        else
        {
            int64_t nOrderPosOff = 0;
            for (const int64_t& nOffsetStart : nOrderPosOffsets)
            {
                if (nOrderPos >= nOffsetStart)
                    ++nOrderPosOff;
            }
            nOrderPos += nOrderPosOff;
            nOrderPosNext = std::max(nOrderPosNext, nOrderPos + 1);

            if (!nOrderPosOff)
                continue;
        }
    }
    return DBErrors::LOAD_OK;
}

LegacyDataSPKM* LegacyWallet::GetLegacyDataSPKM() const
{
    return m_legacy_spkm.get();
}

LegacyDataSPKM* LegacyWallet::GetOrCreateLegacyDataSPKM()
{
    if (!m_legacy_spkm) {
        m_legacy_spkm = std::make_unique<LegacyDataSPKM>(*this);
    }
    return GetLegacyDataSPKM();
}

bool LegacyWallet::IsWalletFlagSet(uint64_t flag) const
{
    return (m_wallet_flags & flag);
}

bool LegacyWallet::LoadWalletFlags(uint64_t flags)
{
    LOCK(cs_legacy_wallet);
    if (((flags & KNOWN_WALLET_FLAGS) >> 32) ^ (flags >> 32)) {
        // contains unknown non-tolerable wallet flags
        return false;
    }
    m_wallet_flags = flags;

    return true;
}

void LegacyWallet::LoadAddressPreviouslySpent(const CTxDestination& dest)
{
    m_address_book[dest].previously_spent = true;
}

void LegacyWallet::LoadAddressReceiveRequest(const CTxDestination& dest, const std::string& id, const std::string& request)
{
    m_address_book[dest].receive_requests[id] = request;
}

bool LegacyWallet::LoadToWallet(CWalletTx&& wtx_in)
{
    const auto& ins = mapWallet.emplace(wtx_in.GetHash(), std::move(wtx_in));
    CWalletTx& wtx = ins.first->second;
    if (!ins.second) {
        return false;
    }
    wtx.m_it_wtxOrdered = wtxOrdered.insert(std::make_pair(wtx.nOrderPos, &wtx));
    return true;
}

util::Expected<void, WalletError> LegacyWallet::Unlock(const SecureString& strWalletPassphrase)
{
    CKeyingMaterial plain_master_key;

    {
        LOCK(cs_legacy_wallet);
        for (const auto& [_, master_key] : mapMasterKeys)
        {
            if (!DecryptMasterKey(strWalletPassphrase, master_key, plain_master_key)) {
                continue; // try another master key
            }
            if (m_legacy_spkm && m_legacy_spkm->CheckDecryptionKey(plain_master_key)) {
                m_encryption_key = plain_master_key;
                return {};
            }
        }
    }
    return UnlockPassphraseError(strWalletPassphrase);
}

bool LegacyWallet::HasEncryptionKeys() const
{
    return !mapMasterKeys.empty();
}

bool LegacyWallet::WithEncryptionKey(std::function<bool (const CKeyingMaterial&)> cb) const
{
    LOCK(cs_legacy_wallet);
    return cb(m_encryption_key);
}

bool LegacyWallet::IsLocked() const
{
    if (!HasEncryptionKeys()) {
        return false;
    }
    LOCK(cs_legacy_wallet);
    return m_encryption_key.empty();
}

} // namespace legacy_migration
} // namespace wallet
