// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <wallet/pqsb.h>

#include <chainparams.h>
#include <hash.h>
#include <key.h>
#include <key_io.h>
#include <policy/policy.h>
#include <psbt.h>
#include <script/descriptor.h>
#include <script/pqsb_sign.h>
#include <script/script.h>
#include <script/signingprovider.h>
#include <script/solver.h>
#include <sync.h>
#include <tinyformat.h>
#include <util/bip32.h>
#include <util/btcsignals.h>
#include <util/check.h>
#include <util/overflow.h>
#include <util/strencodings.h>
#include <util/time.h>
#include <util/translation.h>
#include <wallet/imports.h>
#include <wallet/scriptpubkeyman.h>
#include <wallet/transaction.h>
#include <wallet/walletdb.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <map>
#include <memory>
#include <set>
#include <vector>

namespace wallet {
namespace {
//! A wallet transaction that spends an output with this script.
std::optional<Txid> FindSpender(const CWallet& wallet, const CScript& script_pubkey) EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet)
{
    AssertLockHeld(wallet.cs_wallet);
    for (const auto& [txid, wtx] : wallet.mapWallet) {
        const CTransactionRef tx{wtx.GetTx()};
        for (const CTxIn& txin : tx->vin) {
            const CWalletTx* prev{wallet.GetWalletTx(txin.prevout.hash)};
            const CTransactionRef prev_tx{prev ? prev->GetTx() : nullptr};
            if (prev_tx && txin.prevout.n < prev_tx->vout.size() && prev_tx->vout[txin.prevout.n].scriptPubKey == script_pubkey) return txid;
        }
    }
    return {};
}
} // namespace

namespace {
constexpr std::array LEVELS{56, 64, 72, 80, 88, 91};
} // namespace

std::optional<pqsb::Params> PQSBLevel(int bits)
{
    if (std::ranges::find(LEVELS, bits) == LEVELS.end()) return {};
    // A byte less in the first signature is worth eight bits.
    return bits == 91 ? pqsb::Params{8, 4, 110, 54} : pqsb::Params{9, 4, 79, static_cast<uint32_t>(55 + (88 - bits) / 8)};
}

std::optional<pqsb::Lock> GetPQSBLock(const SigningProvider& provider, const CScript& script_pubkey)
{
    std::vector<std::vector<unsigned char>> solutions;
    CScript script;
    if (Solver(script_pubkey, solutions) != TxoutType::WITNESS_V0_SCRIPTHASH || !provider.GetCScript(CScriptID{RIPEMD160(solutions[0])}, script)) return {};
    return pqsb::ParseScript(script);
}

namespace {
constexpr uint32_t HARDENED{0x80000000};
//! Provisional purpose of the BIP 32 paths of locks, "PQSB" in ASCII.
constexpr uint32_t PURPOSE{0x50515342};

std::vector<uint32_t> Path(int level, bool seed, uint32_t index)
{
    return {PURPOSE | HARDENED, (Params().IsTestChain() ? 1U : 0U) | HARDENED, static_cast<uint32_t>(level) | HARDENED, (seed ? 1U : 0U) | HARDENED, index | HARDENED};
}

struct DerivedLock {
    pqsb::Lock lock;
    //! Key of the script with its origin, and the seed of the hash-based secrets.
    CKey key, seed;
    KeyOriginInfo origin;
};

std::optional<DerivedLock> DeriveLock(const CExtKey& master, int level, uint32_t index)
{
    const auto params{PQSBLevel(level)};
    const auto key{DeriveExtKey(master, Path(level, /*seed=*/false, index))}, seed{DeriveExtKey(master, Path(level, /*seed=*/true, index))};
    if (!params || !key || !seed) return {};
    return DerivedLock{{*params, pqsb::SecretKey{*params, seed->first.key}.Commitments(), key->first.key.GetPubKey()}, key->first.key, seed->first.key, key->second};
}

//! Level and index of the lock whose script has the key of this origin.
std::optional<std::pair<int, uint32_t>> ParsePath(const std::vector<uint32_t>& path)
{
    if (path.size() != 5 || path != Path(static_cast<int>(path[2] & ~HARDENED), /*seed=*/false, path[4] & ~HARDENED)) return {};
    return std::pair{static_cast<int>(path[2] & ~HARDENED), path[4] & ~HARDENED};
}

//! Index and address of the locks of a level that the wallet derived from an HD key.
std::map<uint32_t, CTxDestination> Locks(const CWallet& wallet, const CExtKey& master, int level) EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet)
{
    AssertLockHeld(wallet.cs_wallet);
    const auto [_, master_origin]{*Assert(DeriveExtKey(master, {}))};
    std::map<uint32_t, CTxDestination> locks;
    for (ScriptPubKeyMan* spk_man : wallet.GetAllScriptPubKeyMans()) {
        const auto* desc_spk_man{dynamic_cast<DescriptorScriptPubKeyMan*>(spk_man)};
        if (!desc_spk_man || desc_spk_man->IsHDEnabled()) continue;
        for (const CScript& script_pubkey : desc_spk_man->GetScriptPubKeys()) {
            const auto provider{desc_spk_man->GetSolvingProvider(script_pubkey)};
            const auto lock{provider ? GetPQSBLock(*provider, script_pubkey) : std::nullopt};
            KeyOriginInfo origin;
            CTxDestination dest;
            if (!lock || !provider->GetKeyOrigin(lock->pubkey.GetID(), origin) || !std::ranges::equal(origin.fingerprint, master_origin.fingerprint)) continue;
            // A descriptor from elsewhere can claim any origin.
            const auto path{ParsePath(origin.path)};
            const auto derived{path && path->first == level ? DeriveLock(master, level, path->second) : std::nullopt};
            if (derived && derived->lock == *lock && ExtractDestination(script_pubkey, dest)) locks.emplace(path->second, dest);
        }
    }
    return locks;
}

/**
 * The keys of a lock, if it is the one that an HD key of the wallet derives at the origin of the key of its
 * script. One path has one lock, so secrets that have signed for a script are not used for another script.
 */
std::optional<DerivedLock> DeriveLock(const CWallet& wallet, const SigningProvider& provider, const pqsb::Lock& lock) EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet)
{
    AssertLockHeld(wallet.cs_wallet);
    KeyOriginInfo origin;
    const auto path{provider.GetKeyOrigin(lock.pubkey.GetID(), origin) ? ParsePath(origin.path) : std::nullopt};
    if (!path) return {};
    for (const auto& [xpub, _] : wallet.GetHDPubKeys(CWallet::HDKeyFilter::All)) {
        const auto master{wallet.GetExtKey(xpub)};
        auto derived{master ? DeriveLock(*master, path->first, path->second) : std::nullopt};
        if (derived && derived->lock == lock) return derived;
    }
    return {};
}
} // namespace

namespace {
struct NextLock {
    uint32_t index;
    //! Its address, if the wallet has the lock.
    std::optional<CTxDestination> dest;
    //! The descriptors that the wallet lacks of this lock and of the PQSB_LOOKAHEAD ones after it.
    std::vector<ImportDescriptorRequest> missing;
};

//! The next lock of a level to hand out.
util::Result<NextLock> FindNextLock(const CWallet& wallet, int level) EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet)
{
    AssertLockHeld(wallet.cs_wallet);
    const pqsb::Params params{*Assert(PQSBLevel(level))};
    const auto xpubs{wallet.GetHDPubKeys(CWallet::HDKeyFilter::Active)};
    const auto master{xpubs.size() == 1 ? wallet.GetExtKey(xpubs.begin()->first) : std::nullopt};
    if (!master) return util::Error{Untranslated("PQSB locks derive from the HD key of the wallet, which needs to have one with its private key")};

    NextLock next{0, {}, {}};
    WalletBatch{wallet.GetDatabase()}.ReadPQSBNext(level, next.index);
    // Locks are handed out in order, so all up to the last one that was paid have been. A restored backup does
    // not know of the ones that were handed out after it.
    std::set<CScript> paid;
    for (const auto& [_, txo] : wallet.GetTXOs()) paid.insert(txo.GetTxOut().scriptPubKey);
    const std::map<uint32_t, CTxDestination> locks{Locks(wallet, *master, level)};
    for (const auto& [index, lock_dest] : locks) {
        if (paid.contains(GetScriptForDestination(lock_dest))) next.index = std::max(next.index, index + 1);
    }
    if (next.index >= HARDENED - PQSB_LOOKAHEAD) return util::Error{Untranslated("The wallet has no more PQSB locks of this level")};
    if (const auto it{locks.find(next.index)}; it != locks.end()) next.dest = it->second;

    for (uint32_t index{next.index}; index <= next.index + PQSB_LOOKAHEAD; ++index) {
        if (locks.contains(index)) continue;
        const auto derived{DeriveLock(*master, level, index)};
        if (!derived) return util::Error{Untranslated("Could not derive the keys of a PQSB lock")};
        std::string commitments;
        for (const uint160& commitment : derived->lock.commitments) commitments += HexStr(commitment);
        const std::string descriptor{strprintf("wsh(pqsb(%u,%u,%u,%s,[%s%s]%s))", params.positions, params.pins, params.first_sig_len, commitments,
                                               HexStr(derived->origin.fingerprint), FormatHDKeypath(derived->origin.path), EncodeSecret(derived->key))};
        next.missing.emplace_back().descriptor = descriptor + "#" + GetDescriptorChecksum(descriptor);
    }
    return next;
}
} // namespace

util::Result<CTxDestination> CreatePQSBDestination(CWallet& wallet, int level, const std::string& label)
{
    auto planned{WITH_LOCK(wallet.cs_wallet, return FindNextLock(wallet, level))};
    if (!planned) return util::Error{util::ErrorString(planned)};
    // The locks after the one that is handed out are added first, for a backup to have them.
    for (const ImportResult& result : ProcessDescriptorsImport(wallet, planned->missing)) {
        // The error of a single descriptor quotes it with its private key.
        if (result.error) return util::Error{result.error->is_general_error ? result.error->wallet_error.message : Untranslated("Could not add a PQSB lock to the wallet")};
    }
    // The wallet has not looked for payments to a lock that it did not have. Only its first lock of a level is new.
    if (!planned->dest && planned->index > 0) {
        return util::Error{Untranslated("The wallet has payments to all PQSB locks of this level that it knew, as after restoring a backup. It added more locks. Rescan the blockchain and call again.")};
    }

    LOCK(wallet.cs_wallet);
    // Another call may have handed out the lock in the meantime.
    const auto next{FindNextLock(wallet, level)};
    if (!next) return util::Error{util::ErrorString(next)};
    if (!next->dest || !WalletBatch{wallet.GetDatabase()}.WritePQSBNext(level, next->index + 1)) return util::Error{Untranslated("Could not add a PQSB lock to the wallet")};
    wallet.SetAddressBook(*next->dest, label, AddressPurpose::RECEIVE);
    return *next->dest;
}

bool HidesPQSBXpub(const CWallet& wallet, const std::vector<uint32_t>& path)
{
    AssertLockHeld(wallet.cs_wallet);
    if (!path.empty()) return path[0] == (PURPOSE | HARDENED);
    // Any lock counts, also one that was imported, as its descriptor may claim an origin that it does not have.
    for (ScriptPubKeyMan* spk_man : wallet.GetAllScriptPubKeyMans()) {
        // A lock is no ranged descriptor.
        if (spk_man->IsHDEnabled()) continue;
        for (const CScript& script_pubkey : spk_man->GetScriptPubKeys()) {
            const auto provider{spk_man->GetSolvingProvider(script_pubkey)};
            if (provider && GetPQSBLock(*provider, script_pubkey)) return true;
        }
    }
    return false;
}

std::vector<std::string> HiddenPQSBXpubs(const CWallet& wallet)
{
    AssertLockHeld(wallet.cs_wallet);
    std::vector<std::string> xpubs;
    if (!HidesPQSBXpub(wallet)) return xpubs;
    const auto hd_keys{wallet.GetHDPubKeys(CWallet::HDKeyFilter::All)};
    xpubs.reserve(hd_keys.size());
    for (const auto& [xpub, _] : hd_keys) xpubs.push_back(EncodeExtPubKey(xpub));
    return xpubs;
}

util::Result<std::optional<COutPoint>> FindPQSBInput(const CWallet& wallet, std::span<const COutPoint> prevouts)
{
    AssertLockHeld(wallet.cs_wallet);
    std::optional<COutPoint> found;
    for (const COutPoint& prevout : prevouts) {
        const CWalletTx* wtx{wallet.GetWalletTx(prevout.hash)};
        if (!wtx || prevout.n >= wtx->GetTx()->vout.size()) continue;
        const CScript& script_pubkey{wtx->GetTx()->vout[prevout.n].scriptPubKey};
        const auto provider{wallet.GetSolvingProvider(script_pubkey)};
        if (!provider || !GetPQSBLock(*provider, script_pubkey)) continue;
        if (found) return util::Error{Untranslated("A transaction cannot spend more than one output of a PQSB lock")};
        found = prevout;
    }
    return found;
}

namespace {
struct Search {
    const COutPoint prevout;
    const SteadyClock::time_point start{SteadyClock::now()};
    std::atomic<uint64_t> nonces{0};
    std::atomic<bool> abort{false};
};
//! The searches for a signature that run, by wallet and script of the lock. A key takes part in one at a time.
GlobalMutex g_signing_mutex;
std::map<std::pair<const CWallet*, uint256>, std::shared_ptr<Search>> g_signing GUARDED_BY(g_signing_mutex);

//! Why the key of a lock, which signs once, should not sign this transaction that spends an output of spent_tx.
std::optional<bilingual_str> CheckSpend(const CWallet& wallet, const CMutableTransaction& tx, const CWalletTx& spent_tx) EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet)
{
    AssertLockHeld(wallet.cs_wallet);
    // A payment that is replaced or reorganized leaves another output, which takes another signature to spend.
    if (wallet.GetTxDepthInMainChain(spent_tx) < 1 || wallet.IsTxImmatureCoinBase(spent_tx)) return Untranslated("The output of a PQSB lock has to be confirmed before its key signs");

    std::optional<CAmount> fee{0};
    for (const CTxIn& txin : tx.vin) {
        const CWalletTx* prev{wallet.GetWalletTx(txin.prevout.hash)};
        if (!prev || txin.prevout.n >= prev->GetTx()->vout.size()) return Untranslated("The wallet does not know all inputs of the transaction");
        if (!(fee = CheckedAdd(*fee, prev->GetTx()->vout[txin.prevout.n].nValue))) return Untranslated("The inputs of the transaction are too large");
    }
    for (const CTxOut& txout : tx.vout) {
        if (!MoneyRange(txout.nValue) || (*fee -= txout.nValue) < 0) return Untranslated("The outputs of the transaction are larger than its inputs");
    }
    std::string reason;
    if (!IsStandardTx(CTransaction{tx}, MAX_OP_RETURN_RELAY, DEFAULT_PERMIT_BAREMULTISIG, wallet.chain().relayDustFee(), reason)) {
        return Untranslated(strprintf("The transaction is not standard (%s)", reason));
    }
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
    std::vector<COutPoint> reserved;
    {
        LOCK(wallet.cs_wallet);
        const COutPoint& prevout{tx.vin[nIn].prevout};
        const CWalletTx* wtx{wallet.GetWalletTx(prevout.hash)};
        if (!wtx || prevout.n >= wtx->GetTx()->vout.size() || wallet.IsSpent(prevout)) return util::Error{Untranslated("Not an unspent output of this wallet")};
        if (const auto error{CheckSpend(wallet, tx, *wtx)}) return util::Error{*error};
        spent = wtx->GetTx()->vout[prevout.n];
        const auto solving_provider{wallet.GetSolvingProvider(spent.scriptPubKey)};
        const auto lock{solving_provider ? GetPQSBLock(*solving_provider, spent.scriptPubKey) : std::nullopt};
        if (!lock) return util::Error{Untranslated("Not an output of a PQSB lock of this wallet")};

        const auto derived{DeriveLock(wallet, *solving_provider, *lock)};
        if (!derived) return util::Error{Untranslated("The PQSB lock does not derive from an HD key of this wallet whose private key is available")};
        cosigner = derived->key;
        secret.emplace(lock->params, derived->seed);

        signing.second = (HashWriter{} << spent.scriptPubKey).GetSHA256();
        const auto signatures{WalletBatch{wallet.GetDatabase()}.ReadPQSBSignatures(signing.second)};
        if (!signatures) return util::Error{Untranslated("Could not read from the wallet")};
        if (const auto it{signatures->find(unsigned_hash)}; it != signatures->end()) {
            // The key has signed this transaction, which can have that signature again.
            const CTransaction& signed_tx{*it->second};
            tx.nLockTime = signed_tx.nLockTime;
            tx.vin[nIn].nSequence = signed_tx.vin.at(nIn).nSequence;
            tx.vin[nIn].scriptWitness = signed_tx.vin[nIn].scriptWitness;
            if (options.output_nonce) tx.vout.back() = signed_tx.vout.back();
            return uint64_t{0};
        }
        // A restored backup may have the transaction of a signature without the record of it.
        const auto spender{FindSpender(wallet, spent.scriptPubKey)};
        if ((spender || !signatures->empty()) && !options.allow_key_reuse) {
            return util::Error{Untranslated(strprintf("The key of this PQSB lock has signed transaction %s. Another signature makes a forgery of either much easier.",
                                                      (spender ? *spender : signatures->begin()->second->GetHash()).ToString()))};
        }
        if (!WITH_LOCK(g_signing_mutex, return g_signing.emplace(signing, search).second)) return util::Error{Untranslated("The key of this PQSB lock is signing another transaction")};
        // Coin selection must not take the inputs while the wallet is unlocked for the search.
        for (const CTxIn& txin : tx.vin) {
            if (!wallet.IsLockedCoin(txin.prevout) && wallet.LockCoin(txin.prevout, /*persist=*/false)) reserved.push_back(txin.prevout);
        }
    }

    const btcsignals::scoped_connection unload{wallet.NotifyUnload.connect([search] { search->abort = true; })};
    const auto tries{pqsb::Sign(*secret, cosigner, tx, nIn, spent, {.threads = options.threads, .interrupted = [&](uint64_t nonces) {
        search->nonces += nonces;
        return search->abort || wallet.chain().shutdownRequested();
    }, .output_nonce = options.output_nonce})};
    LOCK(wallet.cs_wallet);
    WITH_LOCK(g_signing_mutex, g_signing.erase(signing));
    for (const COutPoint& outpoint : reserved) wallet.UnlockCoin(outpoint);
    if (!tries) return util::Error{Untranslated("Signing was interrupted")};
    // The search took time, in which the output may have been reorganized away.
    const CWalletTx* wtx{wallet.GetWalletTx(tx.vin[nIn].prevout.hash)};
    if (!wtx || wallet.GetTxDepthInMainChain(*wtx) < 1) return util::Error{Untranslated("The output of the PQSB lock is not confirmed any more")};
    if (!WalletBatch{wallet.GetDatabase()}.WritePQSBSignature(signing.second, unsigned_hash, CTransaction{tx})) return util::Error{Untranslated("Could not write to the wallet")};
    wallet.WalletLogPrintf("Signed PQSB input %s after %d nonces", tx.vin[nIn].prevout.ToString(), *tries);
    return *tries;
}

std::vector<PQSBSearch> GetPQSBSearches(const CWallet& wallet)
{
    LOCK(g_signing_mutex);
    std::vector<PQSBSearch> searches;
    for (const auto& [key, search] : g_signing) {
        if (key.first == &wallet) searches.emplace_back(search->prevout, search->nonces, Ticks<std::chrono::seconds>(SteadyClock::now() - search->start) * 1s);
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
        if (!wallet.GetWalletTx(tx->GetHash())) txs.push_back(tx);
    }
    return txs;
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

util::Result<std::optional<uint64_t>> SignPQSB(CWallet& wallet, PartiallySignedTransaction& psbtx, const PQSBSignOptions& options)
{
    // A wallet without private keys prepares the PSBT for the wallet that signs.
    if (wallet.IsWalletFlagSet(WALLET_FLAG_DISABLE_PRIVATE_KEYS)) return std::optional<uint64_t>{};
    std::vector<COutPoint> prevouts;
    prevouts.reserve(psbtx.inputs.size());
    for (const PSBTInput& input : psbtx.inputs) prevouts.push_back(input.GetOutPoint());
    const auto prevout{WITH_LOCK(wallet.cs_wallet, return FindPQSBInput(wallet, prevouts))};
    if (!prevout) return util::Error{util::ErrorString(prevout)};
    if (!*prevout) return std::optional<uint64_t>{};
    const unsigned int nIn{static_cast<unsigned int>(std::ranges::find(prevouts, **prevout) - prevouts.begin())};
    if (PSBTInputSigned(psbtx.inputs[nIn])) return std::optional<uint64_t>{};

    // The search sets the locktime, which every signature covers.
    for (const PSBTInput& input : psbtx.inputs) {
        if (PSBTInputSigned(input) || !input.partial_sigs.empty() || !input.m_tap_key_sig.empty() || !input.m_tap_script_sigs.empty() || !input.m_musig2_partial_sigs.empty()) {
            return util::Error{Untranslated("The PQSB input has to be signed before the other inputs")};
        }
        if (input.time_locktime || input.height_locktime) return util::Error{Untranslated("The signature of a PQSB input chooses the locktime")};
    }
    // The key of the lock signs once, so it only signs a transaction that the wallet can complete.
    PartiallySignedTransaction others{psbtx};
    bool complete;
    const bool failed{wallet.FillPSBT(others, {.sign = true, .bip32_derivs = false}, complete).has_value()};
    for (unsigned int i{0}; i < others.inputs.size(); ++i) {
        if (i != nIn && (failed || !PSBTInputSigned(others.inputs[i]))) return util::Error{Untranslated("The wallet cannot sign the other inputs")};
    }
    auto tx{psbtx.GetUnsignedTx()};
    if (!tx) return util::Error{Untranslated("The PSBT has no valid transaction")};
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

util::Result<PQSBSpend> SpendPQSB(CWallet& wallet, CMutableTransaction tx, const PQSBSignOptions& options)
{
    Assert(tx.vin.size() == 1);
    const auto tries{SignPQSB(wallet, tx, 0, options)};
    if (!tries) return util::Error{util::ErrorString(tries)};
    PQSBSpend spend{MakeTransactionRef(std::move(tx)), *tries};
    wallet.CommitTransaction(spend.tx);
    return spend;
}
} // namespace wallet
