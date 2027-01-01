// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <wallet/pqsb.h>

#include <chainparams.h>
#include <common/messages.h>
#include <consensus/tx_check.h>
#include <consensus/validation.h>
#include <crypto/hmac_sha256.h>
#include <hash.h>
#include <interfaces/chain.h>
#include <key.h>
#include <node/types.h>
#include <policy/feerate.h>
#include <policy/policy.h>
#include <policy/truc_policy.h>
#include <psbt.h>
#include <random.h>
#include <script/descriptor.h>
#include <script/pqsb_sign.h>
#include <script/script.h>
#include <script/signingprovider.h>
#include <span.h>
#include <sync.h>
#include <tinyformat.h>
#include <util/bip32.h>
#include <util/btcsignals.h>
#include <util/check.h>
#include <util/overflow.h>
#include <util/strencodings.h>
#include <util/time.h>
#include <util/translation.h>
#include <wallet/crypter.h>
#include <wallet/scan.h>
#include <wallet/scriptpubkeyman.h>
#include <wallet/spend.h>
#include <wallet/transaction.h>
#include <wallet/walletdb.h>
#include <wallet/walletutil.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <map>
#include <memory>
#include <string_view>
#include <vector>

namespace wallet {
namespace {
//! A wallet transaction that spends an output with this script. With unsettled, none that cannot confirm or that
//! has PQSB_REUSE_CONFIRMATIONS confirmations.
std::optional<Txid> FindSpender(const CWallet& wallet, const CScript& script_pubkey, bool unsettled = false) EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet)
{
    AssertLockHeld(wallet.cs_wallet);
    for (const auto& [txid, wtx] : wallet.mapWallet) {
        if (const int depth{wallet.GetTxDepthInMainChain(wtx)}; unsettled && (depth < 0 || depth >= PQSB_REUSE_CONFIRMATIONS)) continue;
        const CTransactionRef tx{wtx.GetTx()};
        for (const CTxIn& txin : tx->vin) {
            const CWalletTx* prev{wallet.GetWalletTx(txin.prevout.hash)};
            const CTransactionRef prev_tx{prev ? prev->GetTx() : nullptr};
            if (prev_tx && txin.prevout.n < prev_tx->vout.size() && prev_tx->vout[txin.prevout.n].scriptPubKey == script_pubkey) return txid;
        }
    }
    return {};
}

constexpr std::array LEVELS{56, 64, 72, 80, 88, 96};
} // namespace

std::optional<pqsb::Params> PQSBLevel(int bits)
{
    if (std::ranges::find(LEVELS, bits) == LEVELS.end() || (bits < 80 && !Params().IsTestChain())) return {};
    // A byte less in the first signature is worth eight bits.
    return pqsb::Params{pqsb::MAX_COMMITMENTS, static_cast<uint32_t>(pqsb::MAX_SIG_LEN - (bits - 56) / 8)};
}

namespace {
//! Provisional purpose of the BIP 32 paths of locks, "PQSB" in ASCII.
constexpr uint32_t PURPOSE{0x50515342};

constexpr size_t ROOT_SIZE{32};

//! Path of the key in the script of a lock.
std::vector<uint32_t> Path(int level, uint32_t index)
{
    return {PURPOSE | BIP32_HARDENED_FLAG, (Params().IsTestChain() ? 1U : 0U) | BIP32_HARDENED_FLAG, static_cast<uint32_t>(level) | BIP32_HARDENED_FLAG, index | BIP32_HARDENED_FLAG};
}

/**
 * The secret that the hash-based secrets of all locks of the wallet derive from. It is random and has no public
 * key, and an encrypted wallet only stores it encrypted. So nothing that a wallet file shows of the HD keys,
 * from which a quantum computer gets their private keys, leads to it. If the wallet has none and `is_new` is given,
 * this is a new one, which WriteCounters writes.
 */
std::optional<CKeyingMaterial> GetRoot(const CWallet& wallet, bool* is_new = nullptr) EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet)
{
    AssertLockHeld(wallet.cs_wallet);
    WalletBatch batch{wallet.GetDatabase()};
    CKeyingMaterial root;
    uint256 iv;
    std::vector<unsigned char> crypted_root;
    if (batch.ReadCryptedPQSBRoot(iv, crypted_root)) {
        // This fails while the wallet is locked.
        if (!wallet.WithEncryptionKey([&](const CKeyingMaterial& master_key) { return DecryptSecret(master_key, crypted_root, iv, root); }) || root.size() != ROOT_SIZE) return {};
        return root;
    }
    if (batch.ReadPQSBRoot(root)) return root.size() == ROOT_SIZE ? std::optional{root} : std::nullopt;
    if (!is_new) return {};

    root.resize(ROOT_SIZE);
    GetStrongRandBytes(root);
    *is_new = true;
    return root;
}

bool WriteRoot(const CWallet& wallet, WalletBatch& batch, const CKeyingMaterial& root) EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet)
{
    AssertLockHeld(wallet.cs_wallet);
    if (!wallet.HasEncryptionKeys()) return batch.WritePQSBRoot(root);
    const uint256 iv{GetRandHash()};
    std::vector<unsigned char> crypted_root;
    return wallet.WithEncryptionKey([&](const CKeyingMaterial& master_key) { return EncryptSecret(master_key, root, iv, crypted_root); }) && batch.WriteCryptedPQSBRoot(iv, crypted_root);
}

struct DerivedLock {
    pqsb::Lock lock;
    //! Key of the script with its origin, and the seed of the hash-based secrets.
    CKey key, seed;
    KeyOriginInfo origin;
};

/**
 * The lock whose script has the key of an HD key at the path of a level and an index. The seed of its hash-based
 * secrets is bound to that key, so two scripts never share these secrets, which sign once.
 */
std::optional<DerivedLock> DeriveLock(const CExtKey& master, const CKeyingMaterial& root, int level, uint32_t index)
{
    const auto params{PQSBLevel(level)};
    const auto key{DeriveExtKey(master, Path(level, index))};
    if (!params || !key) return {};
    const CPubKey pubkey{key->first.key.GetPubKey()};
    static constexpr std::string_view TAG{"PQSB/seed"};
    CKeyingMaterial seed_bytes(CHMAC_SHA256::OUTPUT_SIZE);
    CHMAC_SHA256{root.data(), root.size()}.Write(UCharCast(TAG.data()), TAG.size()).Write(pubkey.data(), pubkey.size()).Finalize(seed_bytes.data());
    CKey seed;
    seed.Set(seed_bytes.begin(), seed_bytes.end(), /*fCompressedIn=*/true);
    if (!seed.IsValid()) return {};
    return DerivedLock{{*params, pqsb::SecretKey{*params, seed}.Commitments(), pubkey}, key->first.key, seed, key->second};
}

//! Level and index of the lock whose script has the key of this origin.
std::optional<std::pair<int, uint32_t>> ParsePath(const std::vector<uint32_t>& path)
{
    if (path.size() != 4 || path != Path(static_cast<int>(path[2] & ~BIP32_HARDENED_FLAG), path[3] & ~BIP32_HARDENED_FLAG)) return {};
    return std::pair{static_cast<int>(path[2] & ~BIP32_HARDENED_FLAG), path[3] & ~BIP32_HARDENED_FLAG};
}

struct KnownLock {
    CTxDestination dest;
    //! Creation time of its descriptor.
    int64_t time;
};

//! The locks of a level from an index on that the wallet derived from an HD key and its root.
std::map<uint32_t, KnownLock> Locks(const CWallet& wallet, const CExtKey& master, const CKeyingMaterial& root, int level, uint32_t first) EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet)
{
    AssertLockHeld(wallet.cs_wallet);
    const auto [_, master_origin]{*Assert(DeriveExtKey(master, {}))};
    std::map<uint32_t, KnownLock> locks;
    for (ScriptPubKeyMan* spk_man : wallet.GetAllScriptPubKeyMans()) {
        const auto* desc_spk_man{dynamic_cast<DescriptorScriptPubKeyMan*>(spk_man)};
        if (!desc_spk_man || desc_spk_man->IsHDEnabled()) continue;
        for (const CScript& script_pubkey : desc_spk_man->GetScriptPubKeys()) {
            const auto provider{desc_spk_man->GetSolvingProvider(script_pubkey)};
            const auto lock{provider ? pqsb::GetLock(*provider, script_pubkey) : std::nullopt};
            KeyOriginInfo origin;
            CTxDestination dest;
            if (!lock || !provider->GetKeyOrigin(lock->pubkey.GetID(), origin) || !std::ranges::equal(origin.fingerprint, master_origin.fingerprint)) continue;
            // A descriptor from elsewhere can claim any origin.
            const auto path{ParsePath(origin.path)};
            const auto derived{path && path->first == level && path->second >= first ? DeriveLock(master, root, level, path->second) : std::nullopt};
            if (derived && derived->lock == *lock && ExtractDestination(script_pubkey, dest)) locks.emplace(path->second, KnownLock{dest, desc_spk_man->GetTimeFirstKey()});
        }
    }
    return locks;
}

/**
 * The keys of a lock, if it is the one that an HD key of the wallet and its root derive at the origin of the
 * key of its script. One path has one lock, so secrets that have signed for a script are not used for another.
 */
std::optional<DerivedLock> DeriveLock(const CWallet& wallet, const CScript& script_pubkey, const pqsb::Lock& lock) EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet)
{
    AssertLockHeld(wallet.cs_wallet);
    const auto root{GetRoot(wallet)};
    if (!root) return {};
    // The wallet may have the script from several descriptors, and one from elsewhere can claim any origin.
    for (ScriptPubKeyMan* spk_man : wallet.GetScriptPubKeyMans(script_pubkey)) {
        const auto provider{spk_man->GetSolvingProvider(script_pubkey)};
        KeyOriginInfo origin;
        const auto path{provider && provider->GetKeyOrigin(lock.pubkey.GetID(), origin) ? ParsePath(origin.path) : std::nullopt};
        if (!path) continue;
        for (const auto& [xpub, _] : wallet.GetHDPubKeys(CWallet::HDKeyFilter::All)) {
            const auto master{wallet.GetExtKey(xpub)};
            auto derived{master ? DeriveLock(*master, *root, path->first, path->second) : std::nullopt};
            if (derived && derived->lock == lock) return derived;
        }
    }
    return {};
}

struct NextLock {
    uint32_t index{0};
    CTxDestination dest;
    //! The HD key that the lock derives from.
    CKeyID key;
    //! The root of the wallet, if it is new and not written yet.
    std::optional<CKeyingMaterial> new_root;
    //! The other levels whose locks the wallet has not watched for this key, as it has no counter for them.
    std::vector<int> unwatched;
    //! The descriptors that the wallet lacks of this lock and of the PQSB_LOOKAHEAD ones after it, and of the
    //! first locks of the unwatched levels, with the private keys of their scripts.
    std::vector<std::pair<std::string, CKey>> missing;
    /**
     * Set if another copy of the wallet can have handed out locks that this one does not know to be paid, as
     * after a backup was restored: the time from which they can have been paid. Either a lock is paid that the
     * counter does not cover, which is the creation time of the descriptor of the last such lock, as the locks
     * after it were handed out later. Or the wallet has no counter for the HD key, which is the time of the key.
     */
    std::optional<int64_t> scan_from;
};

//! The next lock of a level to hand out, from a new root if the wallet has none.
util::Result<NextLock> FindNextLock(const CWallet& wallet, int level) EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet)
{
    AssertLockHeld(wallet.cs_wallet);
    const auto xpubs{wallet.GetHDPubKeys(CWallet::HDKeyFilter::Active)};
    const auto master{xpubs.size() == 1 ? wallet.GetExtKey(xpubs.begin()->first) : std::nullopt};
    if (!master) return util::Error{Untranslated("PQSB locks derive from the HD key of the wallet, which needs to have exactly one active HD key with its private key")};
    // No lock derives yet from a root that this call makes.
    bool new_root{false};
    const auto root{GetRoot(wallet, &new_root)};
    if (!root) return util::Error{Untranslated("Could not get the secret that the PQSB locks of the wallet derive from")};
    // A copy of the wallet may have handed out locks whose payments are in blocks that the node does not have yet.
    if (!new_root && wallet.chain().isInitialBlockDownload()) {
        return util::Error{Untranslated("The wallet does not know which of its PQSB locks are paid while the node is syncing")};
    }

    WalletBatch batch{wallet.GetDatabase()};
    NextLock next;
    next.key = xpubs.begin()->first.pubkey.GetID();
    if (new_root) next.new_root = root;
    const bool watched{batch.ReadPQSBNext(next.key, level, next.index)};
    // Locks are handed out in order, so all up to the last one that was paid have been. A restored backup does
    // not know of the ones that were handed out after it.
    const std::map<uint32_t, KnownLock> locks{Locks(wallet, *master, *root, level, next.index)};
    std::map<CScript, uint32_t> indexes;
    for (const auto& [index, lock] : locks) indexes.emplace(GetScriptForDestination(lock.dest), index);
    for (const auto& [_, txo] : wallet.GetTXOs()) {
        const auto paid{indexes.find(txo.GetTxOut().scriptPubKey)};
        if (paid == indexes.end() || paid->second < next.index) continue;
        next.index = paid->second + 1;
        next.scan_from = locks.at(paid->second).time;
    }
    if (next.index >= BIP32_HARDENED_FLAG - PQSB_LOOKAHEAD) return util::Error{Untranslated("The wallet has no more PQSB locks of this level")};

    // Adds the descriptors that the wallet lacks of a lock and of the PQSB_LOOKAHEAD ones after it, and gives
    // the address of the lock.
    const auto add_missing{[&](int lock_level, uint32_t first, const std::map<uint32_t, KnownLock>& known) -> std::optional<CTxDestination> {
        const pqsb::Params params{*Assert(PQSBLevel(lock_level))};
        CTxDestination dest;
        for (uint32_t index{first}; index <= first + PQSB_LOOKAHEAD; ++index) {
            if (const auto it{known.find(index)}; it != known.end()) {
                if (index == first) dest = it->second.dest;
                continue;
            }
            const auto derived{DeriveLock(*master, *root, lock_level, index)};
            if (!derived) return {};
            if (index == first) dest = WitnessV0ScriptHash{pqsb::BuildScript(derived->lock)};
            std::string commitments;
            for (const uint160& commitment : derived->lock.commitments) commitments += HexStr(commitment);
            const std::string descriptor{strprintf("wsh(pqsb(%u,%s,[%s%s]%s))", params.first_sig_len, commitments,
                                                   HexStr(derived->origin.fingerprint), FormatHDKeypath(derived->origin.path), HexStr(derived->lock.pubkey))};
            next.missing.emplace_back(descriptor + "#" + GetDescriptorChecksum(descriptor), derived->key);
        }
        return dest;
    }};
    const auto dest{add_missing(level, next.index, locks)};
    if (!dest) return util::Error{Untranslated("Could not derive the keys of a PQSB lock")};
    next.dest = *dest;
    if (watched) return next;

    // A wallet that has the counter of an HD key and a level has watched the locks from that one on since
    // before any copy of it handed them out. One without it has not: a backup from before the first lock of
    // the level, or from before the HD key changed, has none of their descriptors, so it does not see what
    // the wallet handed out after it. The counter is written once the wallet has looked for payments to
    // them, and for all levels at once, so that the first lock of another level needs no rescan.
    if (!new_root) {
        // No copy of the wallet handed out a lock of the HD key before the wallet had the key.
        for (const DescriptorScriptPubKeyMan* spk_man : xpubs.begin()->second) {
            next.scan_from = std::min(next.scan_from.value_or(spk_man->GetTimeFirstKey()), spk_man->GetTimeFirstKey());
        }
    }
    for (const int other : LEVELS) {
        uint32_t counter{0};
        if (other == level || !PQSBLevel(other) || batch.ReadPQSBNext(next.key, other, counter)) continue;
        if (!add_missing(other, 0, Locks(wallet, *master, *root, other, 0))) return util::Error{Untranslated("Could not derive the keys of a PQSB lock")};
        next.unwatched.push_back(other);
    }
    return next;
}

/**
 * Write the counter of the level of a lock, and those of the levels whose first locks were added with it. A new
 * root is written with them and after the descriptors of its first locks: a wallet file that has a root without
 * the counters would have to look for payments to locks that no copy of it can have handed out.
 */
bool WriteCounters(const CWallet& wallet, const NextLock& next, int level, uint32_t index) EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet)
{
    AssertLockHeld(wallet.cs_wallet);
    return RunWithinTxn(wallet.GetDatabase(), "PQSB counters", [&](WalletBatch& batch) EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet) {
        if (next.new_root && !WriteRoot(wallet, batch, *next.new_root)) return false;
        for (const int other : next.unwatched) {
            if (!batch.WritePQSBNext(next.key, other, 0)) return false;
        }
        return batch.WritePQSBNext(next.key, level, index);
    });
}

//! Add the descriptor of a lock, with the private key of its script, to the wallet.
bool AddLock(CWallet& wallet, const std::string& descriptor, const CKey& key, int64_t creation_time) EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet)
{
    AssertLockHeld(wallet.cs_wallet);
    FlatSigningProvider keys;
    std::string error;
    auto parsed{Parse(descriptor, keys, error, /*require_checksum=*/true)};
    if (parsed.size() != 1) return false;
    keys.keys.emplace(key.GetPubKey().GetID(), key);
    WalletDescriptor wallet_descriptor(std::move(parsed[0]), creation_time, /*range_start=*/0, /*range_end=*/1, /*next_index=*/0);
    // A lock is in the address book from when it is handed out.
    return wallet.AddWalletDescriptor(wallet_descriptor, keys, /*label=*/"", /*internal=*/true).has_value();
}
} // namespace

util::Result<CTxDestination> CreatePQSBDestination(CWallet& wallet, int level, const std::string& label)
{
    // The locks derive from the private HD key, so the wallet has to stay unlocked over a rescan.
    LOCK(wallet.m_relock_mutex);
    while (true) {
        NextLock next;
        {
            LOCK(wallet.cs_wallet);
            auto found{FindNextLock(wallet, level)};
            if (!found) return util::Error{util::ErrorString(found)};
            next = std::move(*found);
            // Nobody can have paid a lock that the wallet derives for the first time, unless another copy of
            // it can have handed it out.
            for (const auto& [descriptor, key] : next.missing) {
                if (!AddLock(wallet, descriptor, key, next.scan_from.value_or(GetTime()))) return util::Error{Untranslated("Could not add a PQSB lock to the wallet")};
            }
            if (!next.scan_from) {
                // After a write that failed, the wallet has a lock that the wallet file lacks.
                for (ScriptPubKeyMan* spk_man : wallet.GetScriptPubKeyMans(GetScriptForDestination(next.dest))) {
                    if (auto* desc_spk_man{dynamic_cast<DescriptorScriptPubKeyMan*>(spk_man)}) desc_spk_man->WriteDescriptor();
                }
                if (!WriteCounters(wallet, next, level, next.index + 1)) return util::Error{Untranslated("Could not write to the wallet")};
                wallet.SetAddressBook(next.dest, label, AddressPurpose::RECEIVE);
                return next.dest;
            }
        }
        // The locks that were added may be paid as well, which shows after the wallet has looked for it.
        WalletRescanReserver reserver{wallet};
        if (!reserver.reserve(/*with_passphrase=*/true)) return util::Error{Untranslated("Wallet is currently rescanning. Abort existing rescan or wait.")};
        // The scan reports the block at which it failed, but not that it was stopped.
        if (wallet.Scanner().ScanFromTime(*next.scan_from, reserver) != *next.scan_from || wallet.Scanner().IsAborting() || wallet.chain().shutdownRequested()) {
            return util::Error{Untranslated("The wallet does not know which of its next PQSB locks were handed out, as after restoring a backup or a change of its HD key, and could not rescan the blockchain for payments to them")};
        }
        LOCK(wallet.cs_wallet);
        if (!WriteCounters(wallet, next, level, next.index)) return util::Error{Untranslated("Could not write to the wallet")};
    }
}

util::Result<std::optional<unsigned int>> FindPQSBInput(const CWallet& wallet, std::span<const COutPoint> prevouts)
{
    AssertLockHeld(wallet.cs_wallet);
    std::optional<unsigned int> found;
    for (unsigned int i{0}; i < prevouts.size(); ++i) {
        const CWalletTx* wtx{wallet.GetWalletTx(prevouts[i].hash)};
        if (!wtx || prevouts[i].n >= wtx->GetTx()->vout.size()) continue;
        const CScript& script_pubkey{wtx->GetTx()->vout[prevouts[i].n].scriptPubKey};
        const auto provider{wallet.GetSolvingProvider(script_pubkey)};
        if (!provider || !pqsb::GetLock(*provider, script_pubkey)) continue;
        if (found) return util::Error{Untranslated("A transaction cannot spend more than one output of a PQSB lock")};
        found = i;
    }
    return found;
}

namespace {
struct Search {
    const COutPoint prevout;
    //! Set before the search is in g_signing.
    int level{0};
    const SteadyClock::time_point start{SteadyClock::now()};
    std::atomic<uint64_t> nonces{0};
    std::atomic<bool> abort{false};
};
//! The searches for a signature that run, by wallet and script of the lock. A key takes part in one at a time.
GlobalMutex g_signing_mutex;
std::map<std::pair<const CWallet*, uint256>, std::shared_ptr<Search>> g_signing GUARDED_BY(g_signing_mutex);

//! Why the key of a lock, which signs once, should not sign this transaction.
std::optional<bilingual_str> CheckSpend(const CWallet& wallet, const CMutableTransaction& tx) EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet)
{
    AssertLockHeld(wallet.cs_wallet);
    std::optional<CAmount> fee{0};
    for (const CTxIn& txin : tx.vin) {
        const CWalletTx* prev{wallet.GetWalletTx(txin.prevout.hash)};
        if (!prev || txin.prevout.n >= prev->GetTx()->vout.size()) return Untranslated("The wallet does not know all inputs of the transaction");
        // A payment that is replaced or reorganized leaves another output, which takes another signature to spend.
        if (wallet.IsSpent(txin.prevout) || wallet.GetTxDepthInMainChain(*prev) < 1 || wallet.IsTxImmatureCoinBase(*prev)) {
            return Untranslated("The inputs of a transaction with a PQSB input have to be confirmed and unspent");
        }
        if (!(fee = CheckedAdd(*fee, prev->GetTx()->vout[txin.prevout.n].nValue))) return Untranslated("The inputs of the transaction are too large");
    }
    for (const CTxOut& txout : tx.vout) {
        if (!MoneyRange(txout.nValue) || (*fee -= txout.nValue) < 0) return Untranslated("The outputs of the transaction are larger than its inputs");
    }
    TxValidationState state;
    if (!CheckTransaction(CTransaction{tx}, state)) return Untranslated(strprintf("The transaction is not valid (%s)", state.GetRejectReason()));
    std::string reason;
    if (!IsStandardTx(CTransaction{tx}, MAX_OP_RETURN_RELAY, DEFAULT_PERMIT_BAREMULTISIG, wallet.chain().relayDustFee(), reason)) {
        return Untranslated(strprintf("The transaction is not standard (%s)", reason));
    }
    // An output below the dust limit is only relayed in a transaction without a fee.
    if (*fee > 0 && std::ranges::any_of(tx.vout, [&](const CTxOut& txout) { return IsDust(txout, wallet.chain().relayDustFee()); })) {
        return Untranslated("The transaction is not standard (dust)");
    }
    // The fee cannot be raised later without another signature. A transaction below the minimum relay fee is only
    // relayed together with a child that pays for it, which a transaction of version 3 is made for.
    const TxSize size{CalculateMaximumSignedTxSize(CTransaction{tx}, &wallet)};
    if (size.vsize < 0) return Untranslated("The wallet cannot tell the size of the signed transaction");
    if (tx.version != TRUC_VERSION && *fee < wallet.chain().relayMinFee().GetFee(size.vsize)) {
        return Untranslated(strprintf("The fee of the transaction is below the minimum relay fee of %s", wallet.chain().relayMinFee().ToString(FeeRateFormat::SAT_VB)));
    }
    // Nor can it be lowered.
    if (*fee > wallet.m_max_tx_fee) return common::TransactionErrorString(node::TransactionError::MAX_FEE_EXCEEDED);
    if (*fee > wallet.m_max_tx_fee_rate.GetFee(size.vsize)) return common::TransactionErrorString(node::TransactionError::MAX_FEE_RATE_EXCEEDED);
    return {};
}

//! The wallet transaction that a transaction with the signature of a lock has become. Its other inputs may have got a scriptSig since, which changes its id.
const CWalletTx* FindSigned(const CWallet& wallet, const CTransaction& signed_tx) EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet)
{
    AssertLockHeld(wallet.cs_wallet);
    if (const CWalletTx* wtx{wallet.GetWalletTx(signed_tx.GetHash())}) return wtx;
    const auto without_script_sigs{[](CMutableTransaction tx) {
        for (CTxIn& txin : tx.vin) txin.scriptSig.clear();
        return tx.GetHash();
    }};
    const Txid txid{without_script_sigs(CMutableTransaction{signed_tx})};
    for (const auto& [_, wtx] : wallet.mapWallet) {
        const CTransactionRef tx{wtx.GetTx()};
        if (tx->vin.size() == signed_tx.vin.size() && tx->vin[0].prevout == signed_tx.vin[0].prevout && without_script_sigs(CMutableTransaction{*tx}) == txid) return &wtx;
    }
    return nullptr;
}

//! Whether a transaction that a lock has signed may still be sent. That is one that the wallet does not have and
//! whose inputs no confirmed transaction spends.
bool IsPending(const CWallet& wallet, const CTransaction& signed_tx) EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet)
{
    AssertLockHeld(wallet.cs_wallet);
    if (FindSigned(wallet, signed_tx)) return false;
    for (const auto& [_, wtx] : wallet.mapWallet) {
        if (wallet.GetTxDepthInMainChain(wtx) <= 0) continue;
        for (const CTxIn& txin : wtx.GetTx()->vin) {
            if (std::ranges::any_of(signed_tx.vin, [&](const CTxIn& signed_txin) { return signed_txin.prevout == txin.prevout; })) return false;
        }
    }
    return true;
}

//! The error if a transaction spends an input of another one that a lock has signed and that may still be sent.
std::optional<bilingual_str> CheckSigned(const CWallet& wallet, const CMutableTransaction& tx) EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet)
{
    AssertLockHeld(wallet.cs_wallet);
    const auto signatures{WalletBatch{wallet.GetDatabase()}.ReadPQSBSignatures({})};
    if (!signatures) return Untranslated("Could not read from the wallet");
    for (const auto& [_, signed_tx] : *signatures) {
        if (!IsPending(wallet, *signed_tx)) continue;
        for (const CTxIn& txin : tx.vin) {
            if (std::ranges::any_of(signed_tx->vin, [&](const CTxIn& signed_txin) { return signed_txin.prevout == txin.prevout; })) {
                return Untranslated(strprintf("Transaction %s, which a PQSB lock has signed, spends an input of the transaction", signed_tx->GetHash().ToString()));
            }
        }
    }
    return {};
}

/**
 * Why the key of a lock that has signed should not sign once more, also when reuse is allowed. Another signature
 * shows more secrets of the lock, with which a transaction that the key has signed is easier to forge until it
 * is confirmed. So the key only signs again once every such transaction has PQSB_REUSE_CONFIRMATIONS
 * confirmations or cannot confirm, which leaves the new transaction as the only one at risk. A reorganization
 * can let a transaction confirm that could not before. That adds no risk, as the output of its lock was unspent
 * until then, which a forgery can spend as well.
 */
std::optional<bilingual_str> CheckReuse(const CWallet& wallet, const CScript& script_pubkey) EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet)
{
    AssertLockHeld(wallet.cs_wallet);
    const auto unsettled{[](const Txid& txid) {
        return Untranslated(strprintf("Transaction %s, which the key of this PQSB lock has signed, has fewer than %d confirmations. Another signature makes a forgery of it much easier.", txid.ToString(), PQSB_REUSE_CONFIRMATIONS));
    }};
    const auto signatures{WalletBatch{wallet.GetDatabase()}.ReadPQSBSignatures((HashWriter{} << script_pubkey).GetSHA256())};
    if (!signatures) return Untranslated("Could not read from the wallet");
    // A signed transaction that the wallet does not have may be sent by whoever has it.
    for (const auto& [_, signed_tx] : *signatures) {
        if (IsPending(wallet, *signed_tx)) return unsettled(signed_tx->GetHash());
    }
    if (const auto spender{FindSpender(wallet, script_pubkey, /*unsettled=*/true)}) return unsettled(*spender);
    return {};
}

//! Hash of what the key of a lock signs of a transaction, without the nonce.
uint256 UnsignedHash(CMutableTransaction tx, unsigned int nIn, bool output_nonce)
{
    if (!output_nonce) {
        tx.nLockTime = 0;
        tx.vin.at(nIn).nSequence = 0;
    }
    for (CTxIn& txin : tx.vin) txin.scriptSig.clear();
    return (HashWriter{} << output_nonce << TX_NO_WITNESS(tx)).GetHash();
}
} // namespace

util::Result<uint64_t> SignPQSB(CWallet& wallet, CMutableTransaction& tx, unsigned int nIn, const PQSBSignOptions& options)
{
    AssertLockNotHeld(wallet.cs_wallet);
    if (options.output_nonce && (tx.vout.empty() || tx.vout.back() != CTxOut{0, pqsb::NonceScript()})) return util::Error{Untranslated("The last output is not for the nonce of a PQSB input")};
    const uint256 unsigned_hash{UnsignedHash(tx, nIn, options.output_nonce)};
    CTxOut spent;
    CKey cosigner;
    std::optional<pqsb::SecretKey> secret;
    std::pair<const CWallet*, uint256> signing{&wallet, {}};
    const auto search{std::make_shared<Search>(tx.vin.at(nIn).prevout)};
    const btcsignals::scoped_connection unload{wallet.NotifyUnload.connect([search] { search->abort = true; })};
    // A wallet that is being unloaded has sent that notification already, and no call can stop a search in it.
    if (wallet.m_unloading) return util::Error{Untranslated("The wallet is being unloaded")};
    // A wallet that is locked gives up its secrets, which a search has as well.
    const btcsignals::scoped_connection locked{wallet.NotifyStatusChanged.connect([search](CWallet* changed) {
        if (changed->IsLocked()) search->abort = true;
    })};
    std::vector<COutPoint> reserved;
    bool reuse{false};
    const auto key_signed{[](const Txid& txid) {
        return util::Error{Untranslated(strprintf("The key of this PQSB lock has signed transaction %s. Another signature makes a forgery of either much easier.", txid.ToString()))};
    }};
    {
        LOCK(wallet.cs_wallet);
        if (const auto error{CheckSpend(wallet, tx)}) return util::Error{*error};
        const COutPoint& prevout{tx.vin[nIn].prevout};
        spent = Assert(wallet.GetWalletTx(prevout.hash))->GetTx()->vout[prevout.n];
        const auto solving_provider{wallet.GetSolvingProvider(spent.scriptPubKey)};
        const auto lock{solving_provider ? pqsb::GetLock(*solving_provider, spent.scriptPubKey) : std::nullopt};
        if (!lock) return util::Error{Untranslated("Not an output of a PQSB lock of this wallet")};

        const auto derived{DeriveLock(wallet, spent.scriptPubKey, *lock)};
        if (!derived) return util::Error{Untranslated("The PQSB lock does not derive from secrets of this wallet that are available")};
        cosigner = derived->key;
        secret.emplace(lock->params, derived->seed);
        // The inverse of PQSBLevel.
        search->level = 56 + 8 * static_cast<int>(pqsb::MAX_SIG_LEN - lock->params.first_sig_len);

        signing.second = (HashWriter{} << spent.scriptPubKey).GetSHA256();
        const auto signatures{WalletBatch{wallet.GetDatabase()}.ReadPQSBSignatures(signing.second)};
        if (!signatures) return util::Error{Untranslated("Could not read from the wallet")};
        if (const auto it{signatures->find(unsigned_hash)}; it != signatures->end()) {
            // The key has signed this transaction, which can have that signature again.
            const CTransaction& signed_tx{*it->second};
            // The wallet does not take a transaction again that it has, which is one that was abandoned.
            if (const CWalletTx* abandoned{FindSigned(wallet, signed_tx)}) {
                return util::Error{Untranslated(strprintf("The wallet has transaction %s, which the key of this PQSB lock has signed. Send it again with sendrawtransaction.", abandoned->GetHash().ToString()))};
            }
            if (options.check_only) return uint64_t{0};
            tx.nLockTime = signed_tx.nLockTime;
            tx.vin[nIn].nSequence = signed_tx.vin.at(nIn).nSequence;
            tx.vin[nIn].scriptWitness = signed_tx.vin[nIn].scriptWitness;
            if (options.output_nonce) tx.vout.back() = signed_tx.vout.back();
            return uint64_t{0};
        }
        // A restored backup may have the transaction of a signature without the record of it.
        const auto spender{FindSpender(wallet, spent.scriptPubKey)};
        if ((spender || !signatures->empty()) && !options.allow_key_reuse) return key_signed(spender ? *spender : signatures->begin()->second->GetHash());
        // Reuse is for a payment to a lock whose key has signed, which would be lost otherwise. It allows nothing else.
        if (const auto error{options.allow_key_reuse ? CheckReuse(wallet, spent.scriptPubKey) : std::nullopt}) return util::Error{*error};
        reuse = spender || !signatures->empty();
        // An output to the lock itself could only be spent with another signature of its key.
        if (std::ranges::any_of(tx.vout, [&](const CTxOut& txout) { return txout.scriptPubKey == spent.scriptPubKey; })) {
            return util::Error{Untranslated("The transaction pays to the PQSB lock that it spends, whose key should sign one transaction only")};
        }
        // Another transaction for an input of a signed one would put both at risk while neither is confirmed.
        if (const auto error{CheckSigned(wallet, tx)}) return util::Error{*error};
        {
            LOCK(g_signing_mutex);
            if (g_signing.contains(signing)) return util::Error{Untranslated("The key of this PQSB lock is signing another transaction")};
            if (options.check_only) return uint64_t{0};
            g_signing.emplace(signing, search);
        }
        // Coin selection must not take the inputs while the wallet is unlocked for the search.
        for (const CTxIn& txin : tx.vin) {
            if (!wallet.IsLockedCoin(txin.prevout) && wallet.LockCoin(txin.prevout, /*persist=*/false)) reserved.push_back(txin.prevout);
        }
    }

    const std::string input{strprintf("%s:%d", search->prevout.hash.ToString(), search->prevout.n)};
    wallet.WalletLogPrintf("Searching for the signature of PQSB input %s at level %d with %d threads", input, search->level, options.threads);
    CMutableTransaction signed_tx{tx};
    const auto tries{pqsb::Sign(*secret, cosigner, signed_tx, nIn, spent, {.threads = options.threads, .interrupted = [&](uint64_t nonces) {
        search->nonces += nonces;
        return search->abort || wallet.chain().shutdownRequested();
    }, .output_nonce = options.output_nonce})};
    LOCK(wallet.cs_wallet);
    WITH_LOCK(g_signing_mutex, g_signing.erase(signing));
    for (const COutPoint& outpoint : reserved) wallet.UnlockCoin(outpoint);
    // A search that was told to stop may have found a signature before it did.
    if (!tries || search->abort || wallet.IsLocked()) {
        wallet.WalletLogPrintf("The search for the signature of PQSB input %s was interrupted after %d nonces", input, search->nonces.load());
        return util::Error{Untranslated(wallet.IsLocked() ? "Signing was interrupted, the wallet was locked" : "Signing was interrupted")};
    }
    // The search took time, in which an input may have been spent or reorganized away, or another lock may have signed for it.
    if (const auto error{CheckSpend(wallet, signed_tx)}) return util::Error{*error};
    if (const auto error{CheckSigned(wallet, tx)}) return util::Error{*error};
    // A transaction may have arrived that another copy of the wallet signed with the key of the lock.
    if (const auto spender{options.allow_key_reuse ? std::nullopt : FindSpender(wallet, spent.scriptPubKey)}) return key_signed(*spender);
    if (const auto error{options.allow_key_reuse ? CheckReuse(wallet, spent.scriptPubKey) : std::nullopt}) return util::Error{*error};
    // Until the wallet has the transaction, coin selection must not take its inputs for another one. A coin
    // that was locked before gets a lock that the wallet file has as well, and it has the locks before the
    // signature, so that a crash between the two leaves no signature without them.
    for (const CTxIn& txin : signed_tx.vin) {
        wallet.UnlockCoin(txin.prevout);
        if (!wallet.LockCoin(txin.prevout, /*persist=*/true)) return util::Error{Untranslated("Could not write to the wallet")};
    }
    if (!WalletBatch{wallet.GetDatabase()}.WritePQSBSignature(signing.second, unsigned_hash, CTransaction{signed_tx})) return util::Error{Untranslated("Could not write to the wallet")};
    tx = std::move(signed_tx);
    wallet.WalletLogPrintf("Signed PQSB input %s at level %d with transaction %s after %d nonces in %d s", input, search->level, tx.GetHash().ToString(), *tries, Ticks<std::chrono::seconds>(SteadyClock::now() - search->start));
    if (reuse) LogWarning("[%s] The key of the PQSB lock of input %s has signed before, so transaction %s is much easier to forge until it is confirmed", wallet.LogName(), input, tx.GetHash().ToString());
    return *tries;
}

std::vector<PQSBSearch> GetPQSBSearches(const CWallet& wallet)
{
    LOCK(g_signing_mutex);
    std::vector<PQSBSearch> searches;
    for (const auto& [key, search] : g_signing) {
        if (key.first == &wallet) searches.emplace_back(search->prevout, search->level, search->nonces, Ticks<std::chrono::seconds>(SteadyClock::now() - search->start) * 1s);
    }
    return searches;
}

std::vector<CTransactionRef> GetPQSBSignatures(const CWallet& wallet)
{
    LOCK(wallet.cs_wallet);
    std::vector<CTransactionRef> txs;
    const auto signatures{WalletBatch{wallet.GetDatabase()}.ReadPQSBSignatures({})};
    if (!signatures) return txs;
    for (const auto& [_, tx] : *signatures) {
        if (IsPending(wallet, *tx)) txs.push_back(tx);
    }
    return txs;
}

util::Result<std::map<CScript, bool>> GetPQSBLocks(const CWallet& wallet, const std::vector<COutput>& outputs)
{
    AssertLockHeld(wallet.cs_wallet);
    std::map<CScript, bool> locks;
    for (const COutput& output : outputs) {
        const CScript& script_pubkey{output.txout.scriptPubKey};
        if (!script_pubkey.IsPayToWitnessScriptHash() || locks.contains(script_pubkey)) continue;
        const auto provider{wallet.GetSolvingProvider(script_pubkey)};
        if (provider && pqsb::GetLock(*provider, script_pubkey)) locks.emplace(script_pubkey, false);
    }
    if (locks.empty()) return locks;
    // The two signs by which SignPQSB takes the key of a lock to have signed.
    for (const auto& [_, wtx] : wallet.mapWallet) {
        const CTransactionRef tx{wtx.GetTx()};
        for (const CTxIn& txin : tx->vin) {
            const CWalletTx* prev{wallet.GetWalletTx(txin.prevout.hash)};
            const CTransactionRef prev_tx{prev ? prev->GetTx() : nullptr};
            if (!prev_tx || txin.prevout.n >= prev_tx->vout.size()) continue;
            if (const auto it{locks.find(prev_tx->vout[txin.prevout.n].scriptPubKey)}; it != locks.end()) it->second = true;
        }
    }
    WalletBatch batch{wallet.GetDatabase()};
    for (auto& [script_pubkey, key_signed] : locks) {
        if (key_signed) continue;
        const auto signatures{batch.ReadPQSBSignatures((HashWriter{} << script_pubkey).GetSHA256())};
        if (!signatures) return util::Error{Untranslated("Could not read from the wallet")};
        key_signed = !signatures->empty();
    }
    return locks;
}

size_t AbortPQSBSearches(const CWallet& wallet)
{
    LOCK(g_signing_mutex);
    size_t aborted{0};
    for (const auto& [key, search] : g_signing) {
        if (key.first == &wallet) aborted += !search->abort.exchange(true);
    }
    return aborted;
}

util::Result<std::optional<uint64_t>> SignPQSB(CWallet& wallet, PartiallySignedTransaction& psbtx, const PQSBSignOptions& options, std::optional<int> sighash_type)
{
    // A wallet without private keys prepares the PSBT for the wallet that signs.
    if (wallet.IsWalletFlagSet(WALLET_FLAG_DISABLE_PRIVATE_KEYS)) return std::optional<uint64_t>{};
    std::vector<COutPoint> prevouts;
    prevouts.reserve(psbtx.inputs.size());
    for (const PSBTInput& input : psbtx.inputs) prevouts.push_back(input.GetOutPoint());
    const auto found{WITH_LOCK(wallet.cs_wallet, return FindPQSBInput(wallet, prevouts))};
    if (!found) return util::Error{util::ErrorString(found)};
    if (!*found) return std::optional<uint64_t>{};
    const unsigned int nIn{**found};
    if (PSBTInputSigned(psbtx.inputs[nIn])) return std::optional<uint64_t>{};
    // The secrets of a lock commit to this sighash type.
    for (const std::optional<int>& type : {psbtx.inputs[nIn].sighash_type, sighash_type}) {
        if (type && *type != SIGHASH_ALL && *type != SIGHASH_DEFAULT) return util::Error{Untranslated("A PQSB input is signed with the sighash type ALL")};
    }
    auto tx{psbtx.GetUnsignedTx()};
    if (!tx) return util::Error{Untranslated("The PSBT has no valid transaction")};
    // The search replaces the locktime, which is lost if it still delays the transaction.
    {
        LOCK(wallet.cs_wallet);
        int64_t mtp{0};
        wallet.chain().findBlock(wallet.GetLastBlockHash(), interfaces::FoundBlock().mtpTime(mtp));
        if (tx->nLockTime >= (tx->nLockTime < LOCKTIME_THRESHOLD ? int64_t{wallet.GetLastBlockHeight()} + 1 : mtp)) {
            return util::Error{Untranslated("The signature of a PQSB input chooses the locktime, so the transaction cannot have one that is not reached yet")};
        }
    }
    // It replaces the sequence number of the input as well, and with it a relative lock time.
    if (tx->version >= 2 && !(tx->vin[nIn].nSequence & CTxIn::SEQUENCE_LOCKTIME_DISABLE_FLAG)) {
        return util::Error{Untranslated("The signature of a PQSB input chooses its sequence number, so the input cannot have a relative lock time")};
    }

    // The search sets the locktime, which every signature covers.
    for (const PSBTInput& input : psbtx.inputs) {
        if (PSBTInputSigned(input) || !input.partial_sigs.empty() || !input.m_tap_key_sig.empty() || !input.m_tap_script_sigs.empty() || !input.m_musig2_partial_sigs.empty()) {
            return util::Error{Untranslated("The PQSB input has to be signed before the other inputs")};
        }
        if (input.time_locktime || input.height_locktime) return util::Error{Untranslated("The signature of a PQSB input chooses the locktime")};
    }
    // The key of the lock signs once, so it only signs a transaction that the wallet can complete.
    PartiallySignedTransaction others{psbtx};
    // An input whose script wants a locktime has to accept the ones that the search can choose.
    others.fallback_locktime = LOCKTIME_THRESHOLD;
    bool complete;
    const bool failed{wallet.FillPSBT(others, {.sign = true, .sighash_type = sighash_type, .bip32_derivs = false}, complete).has_value()};
    for (unsigned int i{0}; i < others.inputs.size(); ++i) {
        if (i != nIn && (failed || !PSBTInputSigned(others.inputs[i]))) return util::Error{Untranslated("The wallet cannot sign the other inputs")};
    }
    PQSBSignOptions tx_options{options};
    tx_options.output_nonce = false;
    const auto tries{SignPQSB(wallet, *tx, nIn, tx_options)};
    if (!tries) return util::Error{util::ErrorString(tries)};
    psbtx.fallback_locktime = tx->nLockTime;
    psbtx.inputs[nIn].sequence = tx->vin[nIn].nSequence;
    psbtx.inputs[nIn].final_script_witness = tx->vin[nIn].scriptWitness;
    // The signature is for these inputs and outputs.
    if (psbtx.m_tx_modifiable) psbtx.m_tx_modifiable->reset(0).reset(1);
    // The wallet adds no data to an input that is signed, and a signature is verified with the output that it spends.
    if (!psbtx.inputs[nIn].non_witness_utxo) {
        LOCK(wallet.cs_wallet);
        if (const CWalletTx* wtx{wallet.GetWalletTx(prevouts[nIn].hash)}) psbtx.inputs[nIn].non_witness_utxo = wtx->GetTx();
    }
    return std::optional<uint64_t>{*tries};
}
} // namespace wallet
