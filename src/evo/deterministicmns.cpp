// Copyright (c) 2018-2025 The Dash Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <evo/deterministicmns.h>

#include <chainparams.h>
#include <coins.h>
#include <consensus/validation.h>
#include <deploymentstatus.h>
#include <evo/dmn_types.h>
#include <evo/dmnstate.h>
#include <evo/evodb.h>
#include <evo/providertx.h>
#include <evo/simplifiedmns.h>
#include <evo/specialtx.h>
#include <masternode/meta.h>
#include <node/blockstorage.h>
#include <script/standard.h>
#include <shutdown.h>
#include <stats/client.h>
#include <uint256.h>
#include <util/helpers.h>

#include <univalue.h>

#include <functional>
#include <memory>
#include <ranges>

static const std::string DB_LIST_SNAPSHOT = "dmn_S3";
static const std::string DB_LIST_DIFF = "dmn_D4";        // Bumped for nVersion-first format
static const std::string DB_LIST_DIFF_LEGACY = "dmn_D3"; // Legacy format key
static const std::string DB_LIST_REPAIRED = "dmn_R1";

uint64_t CDeterministicMN::GetInternalId() const
{
    // can't get it if it wasn't set yet
    assert(internalId != std::numeric_limits<uint64_t>::max());
    return internalId;
}

CSimplifiedMNListEntry CDeterministicMN::to_sml_entry() const
{
    const CDeterministicMNState& state{*pdmnState};
    return CSimplifiedMNListEntry(proTxHash, state.confirmedHash, state.netInfo, state.pubKeyOperator,
                                  state.keyIDVoting, !state.IsBanned(), state.platformHTTPPort, state.platformNodeID,
                                  state.scriptPayout, GetOwnerPayouts(state), state.shares,
                                  state.scriptOperatorPayout, state.nVersion, nType);
}

std::string CDeterministicMN::ToString() const
{
    return strprintf("CDeterministicMN(proTxHash=%s, collateralOutpoint=%s, nOperatorReward=%f, state=%s", proTxHash.ToString(), collateralOutpoint.ToStringShort(), static_cast<double>(nOperatorReward) / 100, pdmnState->ToString());
}

bool CDeterministicMNList::IsMNValid(const uint256& proTxHash) const
{
    auto p = mnMap.find(proTxHash);
    if (p == nullptr) {
        return false;
    }
    return !(*p)->pdmnState->IsBanned();
}

bool CDeterministicMNList::IsMNPoSeBanned(const uint256& proTxHash) const
{
    auto p = mnMap.find(proTxHash);
    if (p == nullptr) {
        return false;
    }
    return (*p)->pdmnState->IsBanned();
}

CDeterministicMNCPtr CDeterministicMNList::GetMN(const uint256& proTxHash) const
{
    auto p = mnMap.find(proTxHash);
    if (p == nullptr) {
        return nullptr;
    }
    return *p;
}

CDeterministicMNCPtr CDeterministicMNList::GetValidMN(const uint256& proTxHash) const
{
    auto dmn = GetMN(proTxHash);
    if (dmn && dmn->pdmnState->IsBanned()) {
        return nullptr;
    }
    return dmn;
}

CDeterministicMNCPtr CDeterministicMNList::GetMNByOperatorKey(const CBLSPublicKey& pubKey) const
{
    const auto it = std::ranges::find_if(mnMap, [&pubKey](const auto& p) {
        return p.second->pdmnState->pubKeyOperator.Get() == pubKey;
    });
    if (it == mnMap.end()) {
        return nullptr;
    }
    return it->second;
}

CDeterministicMNCPtr CDeterministicMNList::GetMNByCollateral(const COutPoint& collateralOutpoint) const
{
    auto dmn = GetUniquePropertyMN(collateralOutpoint);
    if (dmn && dmn->collateralOutpoint != collateralOutpoint) {
        return nullptr;
    }
    return dmn;
}

CDeterministicMNCPtr CDeterministicMNList::GetValidMNByCollateral(const COutPoint& collateralOutpoint) const
{
    auto dmn = GetMNByCollateral(collateralOutpoint);
    if (dmn && dmn->pdmnState->IsBanned()) {
        return nullptr;
    }
    return dmn;
}

CDeterministicMNCPtr CDeterministicMNList::GetMNByService(const CService& service) const
{
    return GetUniquePropertyMN(service);
}

CDeterministicMNCPtr CDeterministicMNList::GetMNByInternalId(uint64_t internalId) const
{
    auto proTxHash = mnInternalIdMap.find(internalId);
    if (!proTxHash) {
        return nullptr;
    }
    return GetMN(*proTxHash);
}

static int CompareByLastPaid_GetHeight(const CDeterministicMN& dmn)
{
    int height = dmn.pdmnState->nLastPaidHeight;
    if (dmn.pdmnState->nPoSeRevivedHeight != -1 && dmn.pdmnState->nPoSeRevivedHeight > height) {
        height = dmn.pdmnState->nPoSeRevivedHeight;
    } else if (height == 0) {
        height = dmn.pdmnState->nRegisteredHeight;
    }
    return height;
}

static bool CompareByLastPaid(const CDeterministicMN& _a, const CDeterministicMN& _b)
{
    int ah = CompareByLastPaid_GetHeight(_a);
    int bh = CompareByLastPaid_GetHeight(_b);
    if (ah == bh) {
        return _a.proTxHash < _b.proTxHash;
    } else {
        return ah < bh;
    }
}
static bool CompareByLastPaid(const CDeterministicMN* _a, const CDeterministicMN* _b)
{
    return CompareByLastPaid(*_a, *_b);
}

CDeterministicMNCPtr CDeterministicMNList::GetMNPayee(gsl::not_null<const CBlockIndex*> pindexPrev) const
{
    if (mnMap.size() == 0) {
        return nullptr;
    }

    // The flag is-v19-activate is used for optimization; we don't need to go over all masternodes every pre-v19 block
    const bool isv19Active{DeploymentActiveAfter(pindexPrev, Params().GetConsensus(), Consensus::DEPLOYMENT_V19)};
    const bool isMNRewardReallocation{DeploymentActiveAfter(pindexPrev, Params().GetConsensus(), Consensus::DEPLOYMENT_MN_RR)};
    // EvoNodes are rewarded 4 blocks in a row until MNRewardReallocation (Platform release)
    // For optimization purposes we also check if v19 active to avoid loop over all masternodes
    CDeterministicMNCPtr best = nullptr;
    if (isv19Active && !isMNRewardReallocation) {
        ForEachMNShared(/*onlyValid=*/true, [&](const auto& dmn) {
            if (dmn->pdmnState->nLastPaidHeight == nHeight) {
                // We found the last MN Payee.
                // If the last payee is an EvoNode, we need to check its consecutive payments and pay him again if needed
                if (dmn->nType == MnType::Evo && dmn->pdmnState->nConsecutivePayments < dmn_types::Evo.voting_weight) {
                    best = dmn;
                }
            }
        });

        if (best != nullptr) return best;

        // Note: If the last payee was a regular MN or if the payee is an EvoNode that was removed from the mnList then that's fine.
        // We can proceed with classic MN payee selection
    }

    ForEachMNShared(/*onlyValid=*/true, [&](const auto& dmn) {
        if (best == nullptr || CompareByLastPaid(dmn.get(), best.get())) {
            best = dmn;
        }
    });

    return best;
}

std::vector<CDeterministicMNCPtr> CDeterministicMNList::GetProjectedMNPayees(gsl::not_null<const CBlockIndex* const> pindexPrev, int nCount) const
{
    if (nCount < 0 ) {
        return {};
    }
    const bool isMNRewardReallocation = DeploymentActiveAfter(pindexPrev, Params().GetConsensus(),
                                                              Consensus::DEPLOYMENT_MN_RR);
    const auto counts = GetCounts();
    const auto weighted_count = isMNRewardReallocation ? counts.enabled() : counts.m_valid_weighted;
    nCount = std::min(nCount, int(weighted_count));

    std::vector<CDeterministicMNCPtr> result;
    result.reserve(weighted_count);

    int remaining_evo_payments{0};
    CDeterministicMNCPtr evo_to_be_skipped{nullptr};
    if (!isMNRewardReallocation) {
        ForEachMNShared(/*onlyValid=*/true, [&](const auto& dmn) {
            if (dmn->pdmnState->nLastPaidHeight == nHeight) {
                // We found the last MN Payee.
                // If the last payee is an EvoNode, we need to check its consecutive payments and pay him again if needed
                if (dmn->nType == MnType::Evo && dmn->pdmnState->nConsecutivePayments < dmn_types::Evo.voting_weight) {
                    remaining_evo_payments = dmn_types::Evo.voting_weight - dmn->pdmnState->nConsecutivePayments;
                    for ([[maybe_unused]] auto _ : util::irange(remaining_evo_payments)) {
                        result.emplace_back(dmn);
                        evo_to_be_skipped = dmn;
                    }
                }
            }
        });
    }

    ForEachMNShared(/*onlyValid=*/true, [&](const auto& dmn) {
        if (dmn == evo_to_be_skipped) return;
        for ([[maybe_unused]] auto _ : util::irange(isMNRewardReallocation ? 1 : GetMnType(dmn->nType).voting_weight)) {
            result.emplace_back(dmn);
        }
    });

    if (evo_to_be_skipped != nullptr) {
        // if EvoNode is in the middle of payments, add entries for already paid ones to the end of the list
        for ([[maybe_unused]] auto _ : util::irange(evo_to_be_skipped->pdmnState->nConsecutivePayments)) {
            result.emplace_back(evo_to_be_skipped);
        }
    }

    std::sort(result.begin() + remaining_evo_payments, result.end(), [&](const CDeterministicMNCPtr& a, const CDeterministicMNCPtr& b) {
        return CompareByLastPaid(a.get(), b.get());
    });

    result.resize(nCount);

    return result;
}

gsl::not_null<std::shared_ptr<const CSimplifiedMNList>> CDeterministicMNList::to_sml() const
{
    LOCK(m_cached_sml_mutex);
    if (!m_cached_sml) {
        std::vector<std::unique_ptr<CSimplifiedMNListEntry>> sml_entries;
        sml_entries.reserve(mnMap.size());

        ForEachMN(/*onlyValid=*/false, [&sml_entries](const auto& dmn) {
            sml_entries.emplace_back(std::make_unique<CSimplifiedMNListEntry>(dmn.to_sml_entry()));
        });
        m_cached_sml = std::make_shared<CSimplifiedMNList>(std::move(sml_entries));
    }

    return m_cached_sml;
}

int CDeterministicMNList::CalcMaxPoSePenalty() const
{
    // Maximum PoSe penalty is dynamic and equals the number of registered MNs
    // It's however at least 100.
    // This means that the max penalty is usually equal to a full payment cycle
    return std::max(100, static_cast<int>(GetCounts().total()));
}

int CDeterministicMNList::CalcPenalty(int percent) const
{
    assert(percent > 0);
    return (CalcMaxPoSePenalty() * percent) / 100;
}

void CDeterministicMNList::PoSePunish(const uint256& proTxHash, int penalty, bool debugLogs)
{
    assert(penalty > 0);

    auto dmn = GetMN(proTxHash);
    if (!dmn) {
        throw(std::runtime_error(strprintf("%s: Can't find a masternode with proTxHash=%s", __func__, proTxHash.ToString())));
    }

    int maxPenalty = CalcMaxPoSePenalty();

    auto newState = std::make_shared<CDeterministicMNState>(*dmn->pdmnState);
    newState->nPoSePenalty += penalty;
    newState->nPoSePenalty = std::min(maxPenalty, newState->nPoSePenalty);

    if (!dmn->pdmnState->IsBanned()) {
        if (newState->nPoSePenalty >= maxPenalty) {
            newState->BanIfNotBanned(nHeight);
        }
        if (debugLogs) {
            LogPrintf("CDeterministicMNList::%s -- %s MN %s at height %d, penalty %d->%d (max=%d)\n", __func__,
                      newState->IsBanned() ? "banned" : "punished", proTxHash.ToString(), nHeight,
                      dmn->pdmnState->nPoSePenalty, newState->nPoSePenalty, maxPenalty);
        }
    }
    UpdateMN(proTxHash, newState);
}

void CDeterministicMNList::DecreaseScores()
{
    std::vector<CDeterministicMNCPtr> toDecrease;
    toDecrease.reserve(GetCounts().total() / 10);
    // only iterate and decrease for valid ones (not PoSe banned yet)
    // if a MN ever reaches the maximum, it stays in PoSe banned state until revived
    ForEachMNShared(/*onlyValid=*/true, [&toDecrease](const auto& dmn) {
        // There is no reason to check if this MN is banned here since onlyValid=true will only run on non-banned MNs
        if (dmn->pdmnState->nPoSePenalty > 0) {
            toDecrease.emplace_back(dmn);
        }
    });

    for (const auto& proTxHash : toDecrease) {
        PoSeDecrease(*proTxHash);
    }
}

void CDeterministicMNList::PoSeDecrease(const CDeterministicMN& dmn)
{
    assert(dmn.pdmnState->nPoSePenalty > 0 && !dmn.pdmnState->IsBanned());

    auto newState = std::make_shared<CDeterministicMNState>(*dmn.pdmnState);
    newState->nPoSePenalty--;
    UpdateMN(dmn, newState);
}

CDeterministicMNListDiff CDeterministicMNList::BuildDiff(const CDeterministicMNList& to) const
{
    CDeterministicMNListDiff diffRet;

    for (const auto& p : to.mnMap) {
        const auto& toPtr = p.second;
        auto fromPtr = GetMN(toPtr->proTxHash);
        if (fromPtr == nullptr) {
            diffRet.addedMNs.emplace_back(toPtr);
        } else if (fromPtr != toPtr || fromPtr->pdmnState != toPtr->pdmnState) {
            CDeterministicMNStateDiff stateDiff(*fromPtr->pdmnState, *toPtr->pdmnState);
            if (stateDiff.fields) {
                diffRet.updatedMNs.emplace(toPtr->GetInternalId(), std::move(stateDiff));
            }
        }
    }
    if (mnMap.size() + diffRet.addedMNs.size() != to.mnMap.size()) {
        for (auto& fromPtr : mnMap) {
            const auto toPtr = to.GetMN(fromPtr.second->proTxHash);
            if (toPtr == nullptr) {
                diffRet.removedMns.emplace(fromPtr.second->GetInternalId());
                if (mnMap.size() + diffRet.addedMNs.size() - diffRet.removedMns.size() == to.mnMap.size()) break;
            }
        };
    }

    // added MNs need to be sorted by internalId so that these are added in correct order when the diff is applied later
    // otherwise internalIds will not match with the original list
    std::sort(diffRet.addedMNs.begin(), diffRet.addedMNs.end(), [](const CDeterministicMNCPtr& a, const CDeterministicMNCPtr& b) {
        return a->GetInternalId() < b->GetInternalId();
    });

    return diffRet;
}

void CDeterministicMNList::ApplyDiff(gsl::not_null<const CBlockIndex*> pindex, const CDeterministicMNListDiff& diff)
{
    blockHash = pindex->GetBlockHash();
    nHeight = pindex->nHeight;

    for (const auto& id : diff.removedMns) {
        auto dmn = GetMNByInternalId(id);
        if (!dmn) {
            throw std::runtime_error(strprintf("%s: can't find a removed masternode, id=%d", __func__, id));
        }
        RemoveMN(dmn->proTxHash);
    }
    for (const auto& dmn : diff.addedMNs) {
        AddMN(dmn);
    }
    for (const auto& p : diff.updatedMNs) {
        auto dmn = GetMNByInternalId(p.first);
        if (!dmn) {
            throw std::runtime_error(strprintf("%s: can't find an updated masternode, id=%d", __func__, p.first));
        }
        UpdateMN(*dmn, p.second);
    }
}

void CDeterministicMNList::ApplyDiffForSnapshot(const uint256& block_hash, int height,
                                                uint32_t total_registered_count,
                                                const CDeterministicMNListDiff& diff)
{
    if (height < 0) throw std::runtime_error("negative historical MN-list height");
    for (const auto& dmn : diff.addedMNs) {
        if (GetMNByInternalId(dmn->GetInternalId()) || GetMN(dmn->proTxHash)) {
            throw std::runtime_error("historical MN-diff addition reuses an existing identity");
        }
    }
    blockHash = block_hash;
    nHeight = height;

    for (const auto& id : diff.removedMns) {
        auto dmn = GetMNByInternalId(id);
        if (!dmn) throw std::runtime_error(strprintf("%s: can't find a removed masternode, id=%d", __func__, id));
        RemoveMN(dmn->proTxHash);
    }
    // A historical diff spans many blocks, so surviving MNs can have exchanged
    // a unique property (an address, an operator key) between the endpoints,
    // and a new registration can hold an address an updated MN gave up.
    // Sequential UpdateMN() would reject the first claimant as a duplicate:
    // release every updated MN's old properties before any new state claims.
    std::vector<CDeterministicMNCPtr> updated;
    updated.reserve(diff.updatedMNs.size());
    for (const auto& [id, state_diff] : diff.updatedMNs) {
        auto dmn = GetMNByInternalId(id);
        if (!dmn) throw std::runtime_error(strprintf("%s: can't find an updated masternode, id=%d", __func__, id));
        auto new_state = std::make_shared<CDeterministicMNState>(*dmn->pdmnState);
        state_diff.ApplyToState(*new_state);
        auto new_dmn = std::make_shared<CDeterministicMN>(*dmn);
        new_dmn->pdmnState = std::move(new_state);
        RemoveMN(dmn->proTxHash);
        updated.push_back(std::move(new_dmn));
    }
    for (const auto& dmn : updated) {
        AddMN(dmn, /*fBumpTotalCount=*/false);
    }
    for (const auto& dmn : diff.addedMNs) {
        AddMN(dmn, /*fBumpTotalCount=*/false);
    }
    nTotalRegisteredCount = total_registered_count;
}

void CDeterministicMNList::AddMN(const CDeterministicMNCPtr& dmn, bool fBumpTotalCount)
{
    assert(dmn != nullptr);

    if (mnMap.find(dmn->proTxHash)) {
        throw(std::runtime_error(strprintf("%s: Can't add a masternode with a duplicate proTxHash=%s", __func__, dmn->proTxHash.ToString())));
    }
    if (mnInternalIdMap.find(dmn->GetInternalId())) {
        throw(std::runtime_error(strprintf("%s: Can't add a masternode with a duplicate internalId=%d", __func__, dmn->GetInternalId())));
    }

    // All mnUniquePropertyMap's updates must be atomic.
    // Using this temporary map as a checkpoint to roll back to in case of any issues.
    decltype(mnUniquePropertyMap) mnUniquePropertyMapSaved = mnUniquePropertyMap;

    if (!AddUniqueProperty(*dmn, dmn->collateralOutpoint)) {
        mnUniquePropertyMap = mnUniquePropertyMapSaved;
        throw(std::runtime_error(strprintf("%s: Can't add a masternode %s with a duplicate collateralOutpoint=%s", __func__,
                dmn->proTxHash.ToString(), dmn->collateralOutpoint.ToStringShort())));
    }
    for (const auto& entry : dmn->pdmnState->netInfo->GetEntries()) {
        if (const auto service_opt{entry.GetAddrPort()}) {
            if (!AddUniqueProperty(*dmn, *service_opt)) {
                mnUniquePropertyMap = mnUniquePropertyMapSaved;
                throw std::runtime_error(strprintf("%s: Can't add a masternode %s with a duplicate address=%s", __func__,
                                                   dmn->proTxHash.ToString(), service_opt->ToStringAddrPort()));
            }
        } else if (const auto domain_opt{entry.GetDomainPort()}) {
            if (!AddUniqueProperty(*dmn, *domain_opt)) {
                mnUniquePropertyMap = mnUniquePropertyMapSaved;
                throw std::runtime_error(strprintf("%s: Can't add a masternode %s with a duplicate address=%s",
                                                   __func__, dmn->proTxHash.ToString(), domain_opt->ToStringAddrPort()));
            }
        } else {
            mnUniquePropertyMap = mnUniquePropertyMapSaved;
            throw std::runtime_error(
                strprintf("%s: Can't add a masternode %s with invalid address", __func__, dmn->proTxHash.ToString()));
        }
    }
    if (dmn->pdmnState->IsShared()) {
        // A shared masternode has a null keyIDOwner; each share owner key takes its place. Share
        // owner keys deliberately land in the same uniqueness namespace as keyIDOwner
        // (GetUniquePropertyHash is an untagged SerializeHash of the value), which is what makes
        // owner-key reuse between shared and non-shared masternodes impossible in both directions.
        for (const auto& share : dmn->pdmnState->shares) {
            if (!AddUniqueProperty(*dmn, share.keyIDOwner)) {
                mnUniquePropertyMap = mnUniquePropertyMapSaved;
                throw(std::runtime_error(strprintf("%s: Can't add a masternode %s with a duplicate share ownerKeyID=%s", __func__,
                        dmn->proTxHash.ToString(), EncodeDestination(PKHash(share.keyIDOwner)))));
            }
        }
    } else if (!AddUniqueProperty(*dmn, dmn->pdmnState->keyIDOwner)) {
        mnUniquePropertyMap = mnUniquePropertyMapSaved;
        throw(std::runtime_error(strprintf("%s: Can't add a masternode %s with a duplicate keyIDOwner=%s", __func__,
                dmn->proTxHash.ToString(), EncodeDestination(PKHash(dmn->pdmnState->keyIDOwner)))));
    }
    if (dmn->pdmnState->pubKeyOperator != CBLSLazyPublicKey() && !AddUniqueProperty(*dmn, dmn->pdmnState->pubKeyOperator)) {
        mnUniquePropertyMap = mnUniquePropertyMapSaved;
        throw(std::runtime_error(strprintf("%s: Can't add a masternode %s with a duplicate pubKeyOperator=%s", __func__,
                dmn->proTxHash.ToString(), dmn->pdmnState->pubKeyOperator.ToString())));
    }

    if (dmn->nType == MnType::Evo) {
        if (dmn->pdmnState->platformNodeID != uint160() && !AddUniqueProperty(*dmn, dmn->pdmnState->platformNodeID)) {
            mnUniquePropertyMap = mnUniquePropertyMapSaved;
            throw(std::runtime_error(strprintf("%s: Can't add a masternode %s with a duplicate platformNodeID=%s", __func__,
                                               dmn->proTxHash.ToString(), dmn->pdmnState->platformNodeID.ToString())));
        }
    }

    mnMap = mnMap.set(dmn->proTxHash, dmn);
    mnInternalIdMap = mnInternalIdMap.set(dmn->GetInternalId(), dmn->proTxHash);
    InvalidateSMLCache();
    if (fBumpTotalCount) {
        // nTotalRegisteredCount acts more like a checkpoint, not as a limit,
        nTotalRegisteredCount = std::max(dmn->GetInternalId() + 1, static_cast<uint64_t>(nTotalRegisteredCount));
    }
}

void CDeterministicMNList::UpdateMN(const CDeterministicMN& oldDmn, const std::shared_ptr<const CDeterministicMNState>& pdmnState)
{
    auto dmn = std::make_shared<CDeterministicMN>(oldDmn);
    auto oldState = dmn->pdmnState;

    // All mnUniquePropertyMap's updates must be atomic.
    // Using this temporary map as a checkpoint to roll back to in case of any issues.
    decltype(mnUniquePropertyMap) mnUniquePropertyMapSaved = mnUniquePropertyMap;

    auto updateNetInfo = [this](const CDeterministicMN& dmn, const std::shared_ptr<NetInfoInterface>& oldInfo,
                                const std::shared_ptr<NetInfoInterface>& newInfo) -> std::string {
        if (util::shared_ptr_not_equal(oldInfo, newInfo)) {
            // We track each individual entry in netInfo as opposed to netInfo itself (preventing us from
            // using UpdateUniqueProperty()), so we need to successfully purge all old entries and insert
            // new entries to successfully update.
            for (const auto& old_entry : oldInfo->GetEntries()) {
                if (const auto service_opt{old_entry.GetAddrPort()}) {
                    if (!DeleteUniqueProperty(dmn, *service_opt)) {
                        return "internal error"; // This shouldn't be possible
                    }
                } else if (const auto domain_opt{old_entry.GetDomainPort()}) {
                    if (!DeleteUniqueProperty(dmn, *domain_opt)) {
                        return "internal error"; // This shouldn't be possible
                    }
                } else {
                    return "invalid address";
                }
            }
            for (const auto& new_entry : newInfo->GetEntries()) {
                if (const auto service_opt{new_entry.GetAddrPort()}) {
                    if (!AddUniqueProperty(dmn, *service_opt)) {
                        return strprintf("duplicate (%s)", service_opt->ToStringAddrPort());
                    }
                } else if (const auto domain_opt{new_entry.GetDomainPort()}) {
                    if (!AddUniqueProperty(dmn, *domain_opt)) {
                        return strprintf("duplicate (%s)", domain_opt->ToStringAddrPort());
                    }
                } else {
                    return "invalid address";
                }
            }
        }
        return "";
    };

    assert(oldState->netInfo && pdmnState->netInfo);
    if (auto err = updateNetInfo(*dmn, oldState->netInfo, pdmnState->netInfo); !err.empty()) {
        mnUniquePropertyMap = mnUniquePropertyMapSaved;
        throw(std::runtime_error(strprintf("%s: Can't update masternode %s with addresses, reason=%s", __func__,
                                           oldDmn.proTxHash.ToString(), err)));
    }
    if (!UpdateUniqueProperty(*dmn, oldState->keyIDOwner, pdmnState->keyIDOwner)) {
        mnUniquePropertyMap = mnUniquePropertyMapSaved;
        throw(std::runtime_error(strprintf("%s: Can't update a masternode %s with a duplicate keyIDOwner=%s", __func__,
                oldDmn.proTxHash.ToString(), EncodeDestination(PKHash(pdmnState->keyIDOwner)))));
    }
    if (!UpdateUniqueProperty(*dmn, oldState->pubKeyOperator, pdmnState->pubKeyOperator)) {
        mnUniquePropertyMap = mnUniquePropertyMapSaved;
        throw(std::runtime_error(strprintf("%s: Can't update a masternode %s with a duplicate pubKeyOperator=%s", __func__,
                oldDmn.proTxHash.ToString(), pdmnState->pubKeyOperator.ToString())));
    }
    if (dmn->nType == MnType::Evo) {
        if (!UpdateUniqueProperty(*dmn, oldState->platformNodeID, pdmnState->platformNodeID)) {
            mnUniquePropertyMap = mnUniquePropertyMapSaved;
            throw(std::runtime_error(strprintf("%s: Can't update a masternode %s with a duplicate platformNodeID=%s", __func__,
                                               oldDmn.proTxHash.ToString(), pdmnState->platformNodeID.ToString())));
        }
    }

    dmn->pdmnState = pdmnState;
    mnMap = mnMap.set(oldDmn.proTxHash, dmn);
    LOCK(m_cached_sml_mutex);
    if (m_cached_sml && oldDmn.to_sml_entry() != dmn->to_sml_entry()) {
        m_cached_sml = nullptr;
    }
}

void CDeterministicMNList::UpdateMN(const uint256& proTxHash, const std::shared_ptr<const CDeterministicMNState>& pdmnState)
{
    auto oldDmn = mnMap.find(proTxHash);
    if (!oldDmn) {
        throw(std::runtime_error(strprintf("%s: Can't find a masternode with proTxHash=%s", __func__, proTxHash.ToString())));
    }
    UpdateMN(**oldDmn, pdmnState);
}

void CDeterministicMNList::UpdateMN(const CDeterministicMN& oldDmn, const CDeterministicMNStateDiff& stateDiff)
{
    auto oldState = oldDmn.pdmnState;
    auto newState = std::make_shared<CDeterministicMNState>(*oldState);
    stateDiff.ApplyToState(*newState);
    UpdateMN(oldDmn, newState);
}

void CDeterministicMNList::RemoveMN(const uint256& proTxHash)
{
    auto dmn = GetMN(proTxHash);
    if (!dmn) {
        throw(std::runtime_error(strprintf("%s: Can't find a masternode with proTxHash=%s", __func__, proTxHash.ToString())));
    }

    // All mnUniquePropertyMap's updates must be atomic.
    // Using this temporary map as a checkpoint to roll back to in case of any issues.
    decltype(mnUniquePropertyMap) mnUniquePropertyMapSaved = mnUniquePropertyMap;

    if (!DeleteUniqueProperty(*dmn, dmn->collateralOutpoint)) {
        mnUniquePropertyMap = mnUniquePropertyMapSaved;
        throw(std::runtime_error(strprintf("%s: Can't delete a masternode %s with a collateralOutpoint=%s", __func__,
                proTxHash.ToString(), dmn->collateralOutpoint.ToStringShort())));
    }
    for (const auto& entry : dmn->pdmnState->netInfo->GetEntries()) {
        if (const auto service_opt{entry.GetAddrPort()}) {
            if (!DeleteUniqueProperty(*dmn, *service_opt)) {
                mnUniquePropertyMap = mnUniquePropertyMapSaved;
                throw std::runtime_error(strprintf("%s: Can't delete a masternode %s with an address=%s", __func__,
                                                   proTxHash.ToString(), service_opt->ToStringAddrPort()));
            }
        } else if (const auto domain_opt{entry.GetDomainPort()}) {
            if (!DeleteUniqueProperty(*dmn, *domain_opt)) {
                mnUniquePropertyMap = mnUniquePropertyMapSaved;
                throw std::runtime_error(strprintf("%s: Can't delete a masternode %s with an address=%s", __func__,
                                                   proTxHash.ToString(), domain_opt->ToStringAddrPort()));
            }
        } else {
            mnUniquePropertyMap = mnUniquePropertyMapSaved;
            throw std::runtime_error(strprintf("%s: Can't delete a masternode %s with invalid address", __func__,
                                               dmn->proTxHash.ToString()));
        }
    }
    if (dmn->pdmnState->IsShared()) {
        // Shared masternodes have a null keyIDOwner; the share owner keys were registered instead
        for (const auto& share : dmn->pdmnState->shares) {
            if (!DeleteUniqueProperty(*dmn, share.keyIDOwner)) {
                mnUniquePropertyMap = mnUniquePropertyMapSaved;
                throw(std::runtime_error(strprintf("%s: Can't delete a masternode %s with a share ownerKeyID=%s", __func__,
                        proTxHash.ToString(), EncodeDestination(PKHash(share.keyIDOwner)))));
            }
        }
    } else if (!DeleteUniqueProperty(*dmn, dmn->pdmnState->keyIDOwner)) {
        mnUniquePropertyMap = mnUniquePropertyMapSaved;
        throw(std::runtime_error(strprintf("%s: Can't delete a masternode %s with a keyIDOwner=%s", __func__,
                proTxHash.ToString(), EncodeDestination(PKHash(dmn->pdmnState->keyIDOwner)))));
    }
    if (dmn->pdmnState->pubKeyOperator != CBLSLazyPublicKey() &&
        !DeleteUniqueProperty(*dmn, dmn->pdmnState->pubKeyOperator)) {
        mnUniquePropertyMap = mnUniquePropertyMapSaved;
        throw(std::runtime_error(strprintf("%s: Can't delete a masternode %s with a pubKeyOperator=%s", __func__,
                proTxHash.ToString(), dmn->pdmnState->pubKeyOperator.ToString())));
    }

    if (dmn->nType == MnType::Evo) {
        if (dmn->pdmnState->platformNodeID != uint160() && !DeleteUniqueProperty(*dmn, dmn->pdmnState->platformNodeID)) {
            mnUniquePropertyMap = mnUniquePropertyMapSaved;
            throw(std::runtime_error(strprintf("%s: Can't delete a masternode %s with a platformNodeID=%s", __func__,
                                               dmn->proTxHash.ToString(), dmn->pdmnState->platformNodeID.ToString())));
        }
    }

    mnMap = mnMap.erase(proTxHash);
    mnInternalIdMap = mnInternalIdMap.erase(dmn->GetInternalId());
    InvalidateSMLCache();
}

CDeterministicMNManager::CDeterministicMNManager(CEvoDB& evoDb, CMasternodeMetaMan& mn_metaman) :
    m_evoDb{evoDb},
    m_mn_metaman{mn_metaman}
{
}

CDeterministicMNManager::~CDeterministicMNManager() = default;

bool CDeterministicMNManager::ProcessBlock(const CBlock& block, gsl::not_null<const CBlockIndex*> pindex,
                                           BlockValidationState& state, const CDeterministicMNList& newList,
                                           MNListUpdates& updatesRet)
{
    AssertLockHeld(::cs_main);

    const auto& consensusParams = Params().GetConsensus();
    if (!DeploymentActiveAt(*pindex, consensusParams, Consensus::DEPLOYMENT_DIP0003)) {
        return true;
    }

    CDeterministicMNList oldList;
    CDeterministicMNListDiff diff;

    int nHeight = pindex->nHeight;

    try {
        newList.to_sml(); // to populate the SML cache

        LOCK(cs);

        oldList = GetListForBlockInternal(pindex->pprev);
        diff = oldList.BuildDiff(newList);

        // A WriteDerived mismatch is local EvoDB corruption, not a statement
        // about the block: abort the node with M_ERROR instead of marking the
        // block consensus-invalid and punishing the peer that relayed it.
        if (!m_evoDb.WriteDerived(std::make_pair(DB_LIST_DIFF, newList.GetBlockHash()), diff)) {
            const std::string msg = strprintf("CDeterministicMNManager::%s -- EvoDB list diff mismatch for block %s",
                                              __func__, newList.GetBlockHash().ToString());
            AbortNode(msg);
            return state.Error(msg);
        }
        if ((nHeight % DISK_SNAPSHOT_PERIOD) == 0 || pindex->pprev == m_initial_snapshot_index) {
            if (!m_evoDb.WriteDerived(std::make_pair(DB_LIST_SNAPSHOT, newList.GetBlockHash()), newList)) {
                const std::string msg = strprintf("CDeterministicMNManager::%s -- EvoDB list snapshot mismatch for block %s",
                                                  __func__, newList.GetBlockHash().ToString());
                AbortNode(msg);
                return state.Error(msg);
            }
            mnListsCache.insert_or_assign(newList.GetBlockHash(), newList);
            LogPrintf("CDeterministicMNManager::%s -- Wrote snapshot. nHeight=%d, mapCurMNs.allMNsCount=%d\n",
                __func__, nHeight, newList.GetCounts().total());
        }

        // apply platform unban for platform revive too, after all persistent
        // payload checks have succeeded
        for (int i = 1; i < static_cast<int>(block.vtx.size()); i++) {
            const CTransaction& tx = *block.vtx[i];
            if (!tx.IsSpecialTxVersion() || tx.nType != TRANSACTION_PROVIDER_UPDATE_SERVICE) {
                // only interested in revive transactions
                continue;
            }
            const auto opt_proTx = GetTxPayload<CProUpServTx>(tx);
            if (!opt_proTx) continue; // should not happen but does not matter

            if (!m_mn_metaman.ResetPlatformBan(opt_proTx->proTxHash, nHeight)) {
                LogPrint(BCLog::LLMQ, "%s -- MN %s is failed to Platform revived at height %d\n", __func__,
                         opt_proTx->proTxHash.ToString(), nHeight);
            }
        }

        diff.nHeight = pindex->nHeight;
        mnListDiffsCache.emplace(pindex->GetBlockHash(), diff);
        mnListsCache.insert_or_assign(newList.GetBlockHash(), newList);
    } catch (const std::exception& e) {
        LogPrintf("CDeterministicMNManager::%s -- internal error: %s\n", __func__, e.what());
        return state.Invalid(BlockValidationResult::BLOCK_CONSENSUS, "failed-dmn-block");
    }

    updatesRet = {.old_list = oldList, .new_list = newList, .diff = diff};

    if (::g_stats_client->active()) {
        const auto counts{newList.GetCounts()};
        ::g_stats_client->gauge("masternodes.count", counts.total());
        ::g_stats_client->gauge("masternodes.weighted_count", counts.m_total_weighted);
        ::g_stats_client->gauge("masternodes.enabled", counts.enabled());
        ::g_stats_client->gauge("masternodes.weighted_enabled", counts.m_valid_weighted);
        ::g_stats_client->gauge("masternodes.evo.count", counts.m_total_evo);
        ::g_stats_client->gauge("masternodes.evo.enabled", counts.m_valid_evo);
        ::g_stats_client->gauge("masternodes.mn.count", counts.m_total_mn);
        ::g_stats_client->gauge("masternodes.mn.enabled", counts.m_valid_mn);
    }

    if (nHeight == consensusParams.DIP0003EnforcementHeight) {
        if (!consensusParams.DIP0003EnforcementHash.IsNull() && consensusParams.DIP0003EnforcementHash != pindex->GetBlockHash()) {
            LogPrintf("CDeterministicMNManager::%s -- DIP3 enforcement block has wrong hash: hash=%s, expected=%s, nHeight=%d\n", __func__,
                    pindex->GetBlockHash().ToString(), consensusParams.DIP0003EnforcementHash.ToString(), nHeight);
            return state.Invalid(BlockValidationResult::BLOCK_CONSENSUS, "bad-dip3-enf-block");
        }
        LogPrintf("CDeterministicMNManager::%s -- DIP3 is enforced now. nHeight=%d\n", __func__, nHeight);
    }
    return true;
}

bool CDeterministicMNManager::UndoBlock(gsl::not_null<const CBlockIndex*> pindex, MNListUpdates& updatesRet)
{
    int nHeight = pindex->nHeight;
    uint256 blockHash = pindex->GetBlockHash();

    CDeterministicMNList prevList;
    CDeterministicMNListDiff diff;
    {
        LOCK(cs);
        m_evoDb.Read(std::make_pair(DB_LIST_DIFF, blockHash), diff);

        if (diff.HasChanges()) {
            // need to call this before erasing
            prevList = GetListForBlockInternal(pindex->pprev);
        }

        mnListsCache.erase(blockHash);
        mnListDiffsCache.erase(blockHash);
    }
    if (diff.HasChanges()) {
        CDeterministicMNList curList{prevList};
        curList.ApplyDiff(pindex, diff);

        auto inversedDiff{curList.BuildDiff(prevList)};
        updatesRet = {.old_list = curList, .new_list = prevList, .diff = inversedDiff};
    }

    const auto& consensusParams = Params().GetConsensus();
    if (nHeight == consensusParams.DIP0003EnforcementHeight) {
        LogPrintf("CDeterministicMNManager::%s -- DIP3 is not enforced anymore. nHeight=%d\n", __func__, nHeight);
    }

    return true;
}

void CDeterministicMNManager::UpdatedBlockTip(gsl::not_null<const CBlockIndex*> pindex)
{
    LOCK(cs);

    tipIndex = pindex;
}

CDeterministicMNList CDeterministicMNManager::GetListForBlockInternal(gsl::not_null<const CBlockIndex*> pindex)
{
    CDeterministicMNList snapshot;

    if (!DeploymentActiveAt(*pindex, Params().GetConsensus(), Consensus::DEPLOYMENT_DIP0003)) {
        return snapshot;
    }

    AssertLockHeld(cs);

    if (tipIndex != nullptr && mnListsCache.size() > MAX_CACHED_LISTS) {
        CleanupCache(tipIndex->nHeight);
    }

    std::list<const CBlockIndex*> listDiffIndexes;

    while (true) {
        // try using cache before reading from disk
        auto itLists = mnListsCache.find(pindex->GetBlockHash());
        if (itLists != mnListsCache.end()) {
            snapshot = itLists->second;
            break;
        }

        if (m_evoDb.Read(std::make_pair(DB_LIST_SNAPSHOT, pindex->GetBlockHash()), snapshot)) {
            mnListsCache.emplace(pindex->GetBlockHash(), snapshot);
            break;
        }

        // no snapshot found yet, check diffs
        auto itDiffs = mnListDiffsCache.find(pindex->GetBlockHash());
        if (itDiffs != mnListDiffsCache.end()) {
            listDiffIndexes.emplace_front(pindex);
            pindex = pindex->pprev;
            continue;
        }

        CDeterministicMNListDiff diff;
        if (!m_evoDb.Read(std::make_pair(DB_LIST_DIFF, pindex->GetBlockHash()), diff)) {
            if (DeploymentActiveAt(*pindex, Params().GetConsensus(), Consensus::DEPLOYMENT_DIP0003) &&
                m_evoDb.HasDualChainstateMarker()) {
                // In a dual-chainstate run a missing diff for a DIP3-active
                // block means data pending in the other chainstate's unflushed
                // overlay or EvoDB inconsistency; fabricating an "initial
                // snapshot" would cache an empty masternode list and clobber
                // m_initial_snapshot_index. Fail loudly instead; the message
                // carries the sentinel matched by IsBlockDataUnavailableError
                // so serving paths do not penalize peers. Single-chainstate
                // nodes keep the legacy fallback below: an EvoDB that predates
                // the current DIP3 activation height (e.g. the functional-test
                // cached chain) bootstraps an empty list here and rebuilds via
                // ProcessBlock from that point on.
                throw BlockDataUnavailableError(strprintf(
                    "CDeterministicMNManager::%s -- masternode list diff for block %s %s",
                    __func__, pindex->GetBlockHash().ToString(), BLOCK_DATA_UNAVAILABLE_SUFFIX));
            }
            // no snapshot and no diff on disk means that it's the initial snapshot
            m_initial_snapshot_index = pindex;
            snapshot = CDeterministicMNList(pindex->GetBlockHash(), pindex->nHeight, 0);
            mnListsCache.emplace(pindex->GetBlockHash(), snapshot);
            LogPrintf("CDeterministicMNManager::%s -- initial snapshot. blockHash=%s nHeight=%d\n",
                    __func__, snapshot.GetBlockHash().ToString(), snapshot.GetHeight());
            break;
        }

        diff.nHeight = pindex->nHeight;
        mnListDiffsCache.emplace(pindex->GetBlockHash(), std::move(diff));
        listDiffIndexes.emplace_front(pindex);
        pindex = pindex->pprev;
    }

    for (const auto& diffIndex : listDiffIndexes) {
        const auto& diff = mnListDiffsCache.at(diffIndex->GetBlockHash());
        snapshot.ApplyDiff(diffIndex, diff);

        static constexpr int MINI_SNAPSHOT_INTERVAL = 32;
        if (!node::fReindex && snapshot.GetHeight() % MINI_SNAPSHOT_INTERVAL == 0) {
            // Add this temporary mini-snapshot to the cache.
            // Persistent masternode list snapshots are stored in evo-db every 576 blocks.
            // To answer GetListForBlock() between these snapshots, the node must rebuild
            // state by applying up to 575 diffs from the nearest persistent snapshot.
            // If GetListForBlock() is called repeatedly in that range, the work multiplies
            // (up to 575 diffs * number of calls).
            // Mini-snapshots reduce this overhead by caching intermediate states
            // every MINI_SNAPSHOT_INTERVAL blocks. Unlike persistent snapshots, these live
            // only in memory and are cleaned up after a short time by the scheduled cleanup().
            // There is also separate in-memory caching for the current tip and active quorums,
            // but this mini-snapshot cache specifically speeds up repeated requests
            // for nearby historical blocks.
            mnListsCache.emplace(snapshot.GetBlockHash(), snapshot);
        }
    }

    if (tipIndex) {
        // always keep a snapshot for the tip
        if (const auto snapshot_hash = snapshot.GetBlockHash(); snapshot_hash == tipIndex->GetBlockHash()) {
            mnListsCache.emplace(snapshot_hash, snapshot);
        } else {
            // keep snapshots for yet alive quorums
            if (std::ranges::any_of(Params().GetConsensus().llmqs, [&snapshot, this](
                                                                       const auto& params) EXCLUSIVE_LOCKS_REQUIRED(cs) {
                    AssertLockHeld(cs);
                    return (snapshot.GetHeight() % params.dkgInterval == 0) &&
                           (snapshot.GetHeight() + params.dkgInterval * (params.keepOldConnections + 1) >=
                            tipIndex->nHeight);
                })) {
                mnListsCache.emplace(snapshot_hash, snapshot);
            }
        }
    }

    assert(snapshot.GetHeight() != -1);
    return snapshot;
}

CDeterministicMNList CDeterministicMNManager::GetListAtChainTip()
{
    LOCK(cs);
    if (!tipIndex) {
        return {};
    }
    return GetListForBlockInternal(tipIndex);
}

bool CDeterministicMNManager::IsProTxWithCollateral(const CTransactionRef& tx, uint32_t n)
{
    if (!tx->IsSpecialTxVersion() || tx->nType != TRANSACTION_PROVIDER_REGISTER) {
        return false;
    }
    const auto opt_proTx = GetTxPayload<CProRegTx>(*tx);
    if (!opt_proTx) {
        return false;
    }
    auto& proTx = *opt_proTx;

    if (!proTx.collateralOutpoint.hash.IsNull()) {
        return false;
    }
    if (proTx.collateralOutpoint.n >= tx->vout.size() || proTx.collateralOutpoint.n != n) {
        return false;
    }


    if (const CAmount expectedCollateral = GetMnType(proTx.nType).collat_amount; tx->vout[n].nValue != expectedCollateral) {
        return false;
    }
    return true;
}

void CDeterministicMNManager::CleanupCache(int nHeight)
{
    AssertLockHeld(cs);

    std::vector<uint256> toDeleteLists;
    std::vector<uint256> toDeleteDiffs;
    for (const auto& p : mnListsCache) {
        if (p.second.GetHeight() + LIST_DIFFS_CACHE_SIZE < nHeight) {
            // too old, drop it
            toDeleteLists.emplace_back(p.first);
            continue;
        }
        if (tipIndex != nullptr && p.first == tipIndex->GetBlockHash()) {
            // it's a snapshot for the tip, keep it
            continue;
        }
        bool fQuorumCache = std::ranges::any_of(Params().GetConsensus().llmqs, [&nHeight, &p](const auto& params) {
            return (p.second.GetHeight() % params.dkgInterval == 0) &&
                   (p.second.GetHeight() + params.dkgInterval * (params.keepOldConnections + 1) >= nHeight);
        });
        if (fQuorumCache) {
            // at least one quorum could be using it, keep it
            continue;
        }
        // none of the above, drop it
        toDeleteLists.emplace_back(p.first);
    }
    for (const auto& h : toDeleteLists) {
        mnListsCache.erase(h);
    }
    for (const auto& p : mnListDiffsCache) {
        if (p.second.nHeight + LIST_DIFFS_CACHE_SIZE < nHeight) {
            toDeleteDiffs.emplace_back(p.first);
        }
    }
    for (const auto& h : toDeleteDiffs) {
        mnListDiffsCache.erase(h);
    }

}

//end

bool CDeterministicMNManager::IsMigrationRequired() const
{
    // Check if there are any legacy format diffs in the database
    // by looking for DB_LIST_DIFF_LEGACY entries

    AssertLockHeld(::cs_main);

    std::unique_ptr<CDBIterator> pcursor{m_evoDb.GetRawDB().NewIterator()};
    auto start{std::make_tuple(DB_LIST_DIFF_LEGACY, uint256{})};
    pcursor->Seek(start);

    // If we find any entries with the legacy key, migration is needed
    if (pcursor->Valid()) {
        decltype(start) k;
        if (pcursor->GetKey(k) && std::get<0>(k) == DB_LIST_DIFF_LEGACY) {
            LogPrintf("CDeterministicMNManager::%s -- Migration to nVersion-first format is needed\n", __func__);
            pcursor.reset();
            return true;
        }
    }

    LogPrintf("CDeterministicMNManager::%s -- Migration to nVersion-first format is not needed\n", __func__);
    pcursor.reset();
    return false; // No legacy format found
}

bool CDeterministicMNManager::MigrateLegacyDiffs(const CBlockIndex* const tip_index)
{
    // CRITICAL: This migration converts ALL stored CDeterministicMNListDiff entries
    // from legacy database key (DB_LIST_DIFF_LEGACY) to new key (DB_LIST_DIFF) format

    AssertLockHeld(::cs_main);

    LogPrintf("CDeterministicMNManager::%s -- Starting migration to nVersion-first format\n", __func__);

    std::vector<const CBlockIndex*> keys_to_erase;

    CDBBatch batch(m_evoDb.GetRawDB());
    std::unique_ptr<CDBIterator> pcursor{m_evoDb.GetRawDB().NewIterator()};

    // Keep track of the list to get correct nVersion at the current height
    CDeterministicMNList snapshot;

    const auto start_height{Params().GetConsensus().DeploymentHeight(Consensus::DEPLOYMENT_DIP0003)};
    for (auto current_height : std::views::iota(start_height, tip_index->nHeight + 1)) {
        auto current_index = tip_index->GetAncestor(current_height);
        auto target_key{std::make_tuple(DB_LIST_DIFF_LEGACY, current_index->GetBlockHash())};
        pcursor->Seek(target_key);

        decltype(target_key) key;
        if (!pcursor->Valid() || !pcursor->GetKey(key) || std::get<0>(key) != DB_LIST_DIFF_LEGACY) {
            break;
        }

        if (std::get<1>(key) != current_index->GetBlockHash()) {
            throw std::ios_base::failure("Invalid data, we must have legacy diffs for each height");
        }

        // Use legacy-aware deserialization for DB_LIST_DIFF_LEGACY entries
        CDataStream s(SER_DISK, CLIENT_VERSION);
        if (!m_evoDb.GetRawDB().ReadDataStream(key, s)) {
            break;
        }

        CDeterministicMNListDiff legacyDiff;
        legacyDiff.UnserializeLegacyFormat(s); // Use legacy format deserializer
        snapshot.ApplyDiff(current_index, legacyDiff);

        CDeterministicMNListDiff convertedDiff;
        convertedDiff.addedMNs = legacyDiff.addedMNs;
        convertedDiff.removedMns = legacyDiff.removedMns;

        // The conversion is already done by UnserializeLegacyFormat()!
        // CDeterministicMNStateDiffLegacy.ToNewFormat() was called during deserialization
        // So legacyDiff.updatedMNs already contains properly converted CDeterministicMNStateDiff objects

        // Copy the already-converted state diffs but make sure pubKeyOperator, nVersion and fields are set properly
        for (auto& [internalId, stateDiff] : legacyDiff.updatedMNs) {
            auto dmn = snapshot.GetMNByInternalId(internalId);
            if (!dmn) {
                // shouldn't happen
                throw std::runtime_error(strprintf("%s: can't find an updated masternode, id=%d", __func__, internalId));
            }
            if (!(stateDiff.fields & CDeterministicMNStateDiff::Field_nVersion)) {
                if ((stateDiff.fields & CDeterministicMNStateDiff::Field_pubKeyOperator) ||
                    (stateDiff.fields & CDeterministicMNStateDiff::Field_netInfo)) {
                    stateDiff.fields |= CDeterministicMNStateDiff::Field_nVersion;
                    stateDiff.state.nVersion = dmn->pdmnState->nVersion;
                }
            }
            if (stateDiff.fields & CDeterministicMNStateDiff::Field_pubKeyOperator) {
                stateDiff.state.pubKeyOperator.SetLegacy(stateDiff.state.nVersion == ProTxVersion::LegacyBLS);
            }
            convertedDiff.updatedMNs.emplace(internalId, stateDiff);
        }

        // Write the converted diff to new database key
        batch.Write(std::make_pair(DB_LIST_DIFF, std::get<1>(key)), convertedDiff);
        keys_to_erase.push_back(current_index);

        if (batch.SizeEstimate() >= (1 << 24)) {
            LogPrintf("CDeterministicMNManager::%s -- Writing new diffs, height=%d...\n", __func__, current_height);
            m_evoDb.GetRawDB().WriteBatch(batch);
            batch.Clear();
        }
    }
    pcursor.reset();

    LogPrintf("CDeterministicMNManager::%s -- Writing new diffs, height=%d...\n", __func__, tip_index->nHeight);
    m_evoDb.GetRawDB().WriteBatch(batch);
    batch.Clear();
    LogPrintf("CDeterministicMNManager::%s -- Wrote %d new diffs\n", __func__, keys_to_erase.size());

    // Delete all found legacy format entries
    for (const auto& index : keys_to_erase) {
        batch.Erase(std::make_pair(DB_LIST_DIFF_LEGACY, index->GetBlockHash()));

        if (batch.SizeEstimate() >= (1 << 24)) {
            LogPrintf("CDeterministicMNManager::%s -- Erasing found legacy diffs, height=%d...\n", __func__,
                      index->nHeight);
            m_evoDb.GetRawDB().WriteBatch(batch);
            batch.Clear();
        }
    }

    LogPrintf("CDeterministicMNManager::%s -- Erasing found legacy diffs, height=%d...\n", __func__, tip_index->nHeight);
    m_evoDb.GetRawDB().WriteBatch(batch);
    batch.Clear();
    LogPrintf("CDeterministicMNManager::%s -- Erased %d found legacy diffs\n", __func__, keys_to_erase.size());

    // Delete all dangling legacy format entries
    std::unique_ptr<CDBIterator> pcursor_dangling{m_evoDb.GetRawDB().NewIterator()};
    auto start{std::make_tuple(DB_LIST_DIFF_LEGACY, uint256{})};
    pcursor_dangling->Seek(start);
    int count{0};
    while (pcursor_dangling->Valid()) {
        decltype(start) key;
        if (!pcursor_dangling->GetKey(key) || std::get<0>(key) != DB_LIST_DIFF_LEGACY) {
            break;
        }
        LogPrintf("CDeterministicMNManager::%s -- Erasing dangling legacy diff, hash=%s\n", __func__,
                  std::get<1>(key).ToString());
        batch.Erase(std::make_pair(DB_LIST_DIFF_LEGACY, std::get<1>(key)));
        pcursor_dangling->Next();
        ++count;
    }
    pcursor_dangling.reset();

    m_evoDb.GetRawDB().WriteBatch(batch);
    batch.Clear();
    LogPrintf("CDeterministicMNManager::%s -- Erased %d dangling legacy diffs\n", __func__, count);

    LogPrintf("CDeterministicMNManager::%s -- Compacting database...\n", __func__);
    m_evoDb.GetRawDB().CompactFull();

    // flush it to disk
    if (!m_evoDb.CommitRootTransaction()) {
        LogPrintf("CDeterministicMNManager::%s -- Failed to commit to evoDB\n", __func__);
        return false;
    }

    // Clear caches to force reload with new format
    LOCK(cs);
    mnListsCache.clear();
    mnListDiffsCache.clear();

    LogPrintf("CDeterministicMNManager::%s -- Successfully migrated %d diffs to nVersion-first format\n", __func__,
              keys_to_erase.size());

    return true;
}

CDeterministicMNManager::RecalcDiffsResult CDeterministicMNManager::RecalculateAndRepairDiffs(
    const CBlockIndex* start_index, const CBlockIndex* stop_index, BuildListFromBlockFunc build_list_func, bool repair)
{
    RecalcDiffsResult result;
    result.start_height = start_index->nHeight;
    result.stop_height = stop_index->nHeight;

    const auto& consensus_params = Params().GetConsensus();

    // Clamp start height to DIP0003 activation (no snapshots/diffs exist before this)
    if (start_index->nHeight < consensus_params.DIP0003Height) {
        start_index = stop_index->GetAncestor(consensus_params.DIP0003Height);
        if (!start_index) {
            result.verification_errors.push_back(strprintf("Stop height %d is below DIP0003 activation height %d",
                                                           stop_index->nHeight, consensus_params.DIP0003Height));
            return result;
        }
        LogPrintf("CDeterministicMNManager::%s -- Clamped start height from %d to DIP0003 activation height %d\n",
                  __func__, result.start_height, consensus_params.DIP0003Height);
        // Update result to reflect the clamped start height
        result.start_height = start_index->nHeight;
    }

    // Collect all snapshot blocks in the range
    std::vector<const CBlockIndex*> snapshot_blocks = CollectSnapshotBlocks(start_index, stop_index, consensus_params);

    if (snapshot_blocks.empty()) {
        result.verification_errors.emplace_back("Could not find starting snapshot");
        return result;
    }

    if (snapshot_blocks.size() < 2) {
        result.verification_errors.push_back(strprintf("Need at least 2 snapshots, found %d", snapshot_blocks.size()));
        return result;
    }

    LogPrintf("CDeterministicMNManager::%s -- Processing %d snapshot pairs between heights %d and %d\n", __func__,
              snapshot_blocks.size() - 1, result.start_height, result.stop_height);

    // Storage for recalculated diffs if we plan to repair
    std::vector<std::pair<uint256, CDeterministicMNListDiff>> recalculated_diffs;

    // Snapshots can't be rebuilt from diffs, so in repair mode a missing one means the repair failed
    auto& missing_snapshot_errors = repair ? result.repair_errors : result.verification_errors;

    // Process each pair of consecutive snapshots
    for (size_t i = 0; i < snapshot_blocks.size() - 1; ++i) {
        const CBlockIndex* from_index = snapshot_blocks[i];
        const CBlockIndex* to_index = snapshot_blocks[i + 1];

        // Load the snapshots from disk
        CDeterministicMNList from_snapshot;
        CDeterministicMNList to_snapshot;

        bool has_from_snapshot = m_evoDb.Read(std::make_pair(DB_LIST_SNAPSHOT, from_index->GetBlockHash()), from_snapshot);
        bool has_to_snapshot = m_evoDb.Read(std::make_pair(DB_LIST_SNAPSHOT, to_index->GetBlockHash()), to_snapshot);

        // Handle missing snapshots
        if (!has_from_snapshot) {
            // The initial snapshot at DIP0003 activation might not exist in the database on nodes
            // that synced before the fix to explicitly write it. This is the only acceptable case.
            if (from_index->nHeight == consensus_params.DIP0003Height) {
                // Create an empty initial snapshot (matching what GetListForBlockInternal does)
                from_snapshot = CDeterministicMNList(from_index->GetBlockHash(), from_index->nHeight, 0);
                LogPrintf("CDeterministicMNManager::%s -- Using empty initial snapshot at DIP0003 height %d\n",
                          __func__, from_index->nHeight);
            } else {
                // Any other missing snapshot is critical corruption beyond our repair capability
                missing_snapshot_errors.push_back(strprintf("CRITICAL: Snapshot missing at height %d. "
                    "This cannot be repaired by this tool - full reindex required.", from_index->nHeight));
                return result;
            }
        }

        if (!has_to_snapshot) {
            // Missing target snapshot is always critical - we cannot repair snapshots, only diffs
            missing_snapshot_errors.push_back(strprintf("CRITICAL: Snapshot missing at height %d. "
                "This cannot be repaired by this tool - full reindex required.", to_index->nHeight));
            return result;
        }

        // Log progress periodically (every 100 snapshot pairs) to avoid spam
        if (i % 100 == 0) {
            LogPrintf("CDeterministicMNManager::%s -- Progress: verifying snapshot pair %d/%d (heights %d-%d)\n",
                      __func__, i + 1, snapshot_blocks.size() - 1, from_index->nHeight, to_index->nHeight);
        }

        // Verify this snapshot pair
        bool is_snapshot_pair_valid = VerifySnapshotPair(from_index, to_index, from_snapshot, to_snapshot, result);

        // If repair mode is enabled and verification failed, recalculate diffs from blockchain
        if (repair && !is_snapshot_pair_valid) {
            auto temp_diffs = RepairSnapshotPair(from_index, to_index, from_snapshot, to_snapshot, build_list_func, result);
            if (temp_diffs.empty()) {
                // RepairSnapshotPair failed - this is a critical error, cannot continue
                return result;
            }
            // Only commit diffs if recalculation verification passed
            recalculated_diffs.insert(recalculated_diffs.end(), temp_diffs.begin(), temp_diffs.end());
            result.diffs_recalculated += temp_diffs.size();
        }
    }

    // Write repaired diffs to database
    if (repair) {
        WriteRepairedDiffs(recalculated_diffs);
    }

    return result;
}

bool CDeterministicMNManager::IsRepaired() const { return m_evoDb.Exists(DB_LIST_REPAIRED); }

void CDeterministicMNManager::CompleteRepair()
{
    AssertLockHeld(::cs_main);
    auto dbTx = m_evoDb.BeginTransaction();
    m_evoDb.Write(DB_LIST_REPAIRED, 1);
    dbTx->Commit();
}

std::vector<const CBlockIndex*> CDeterministicMNManager::CollectSnapshotBlocks(
    const CBlockIndex* start_index, const CBlockIndex* stop_index, const Consensus::Params& consensus_params)
{
    std::vector<const CBlockIndex*> snapshot_blocks;

    // Add the starting snapshot (find the snapshot at or before start)
    // Walk backwards to find a snapshot block (divisible by DISK_SNAPSHOT_PERIOD)
    // or the initial snapshot at DIP0003 activation height
    const CBlockIndex* snapshot_start_index = start_index;
    while (snapshot_start_index && snapshot_start_index->nHeight > consensus_params.DIP0003Height &&
           (snapshot_start_index->nHeight % DISK_SNAPSHOT_PERIOD) != 0) {
        snapshot_start_index = snapshot_start_index->pprev;
    }

    if (!snapshot_start_index) {
        return snapshot_blocks; // Empty vector indicates error
    }

    // Collect all snapshot blocks up to and including the stop block
    snapshot_blocks.push_back(snapshot_start_index);

    // Find all subsequent snapshot heights
    int current_snapshot_height = snapshot_start_index->nHeight;
    while (true) {
        // Calculate next snapshot height
        int next_snapshot_height;
        if (current_snapshot_height == consensus_params.DIP0003Height) {
            // If we're at DIP0003 activation (initial snapshot), next is at first regular interval
            next_snapshot_height = ((consensus_params.DIP0003Height / DISK_SNAPSHOT_PERIOD) + 1) * DISK_SNAPSHOT_PERIOD;
        } else {
            // Otherwise, add DISK_SNAPSHOT_PERIOD
            next_snapshot_height = current_snapshot_height + DISK_SNAPSHOT_PERIOD;
        }

        if (next_snapshot_height > stop_index->nHeight) {
            break;
        }

        const CBlockIndex* next_snapshot_index = stop_index->GetAncestor(next_snapshot_height);
        if (!next_snapshot_index) {
            break;
        }

        snapshot_blocks.push_back(next_snapshot_index);
        current_snapshot_height = next_snapshot_height;
    }

    return snapshot_blocks;
}

bool CDeterministicMNManager::VerifySnapshotPair(
    const CBlockIndex* from_index, const CBlockIndex* to_index, const CDeterministicMNList& from_snapshot,
    const CDeterministicMNList& to_snapshot, RecalcDiffsResult& result)
{
    // Verify this snapshot pair by applying all stored diffs sequentially
    CDeterministicMNList test_list = from_snapshot;

    try {
        for (int nHeight = from_index->nHeight + 1; nHeight <= to_index->nHeight; ++nHeight) {
            const CBlockIndex* pIndex = to_index->GetAncestor(nHeight);
            if (!pIndex) {
                result.verification_errors.push_back(strprintf("Failed to get ancestor at height %d", nHeight));
                return false;
            }

            CDeterministicMNListDiff diff;
            if (!m_evoDb.Read(std::make_pair(DB_LIST_DIFF, pIndex->GetBlockHash()), diff)) {
                result.verification_errors.push_back(strprintf("Failed to read diff at height %d", nHeight));
                return false;
            }

            diff.nHeight = nHeight;
            test_list.ApplyDiff(pIndex, diff);
        }
    } catch (const std::exception& e) {
        result.verification_errors.push_back(strprintf("Exception during verification: %s", e.what()));
        return false;
    }

    // Verify that applying all diffs results in the target snapshot
    bool is_snapshot_pair_valid = test_list.IsEqual(to_snapshot);

    if (is_snapshot_pair_valid) {
        result.snapshots_verified++;
    } else {
        result.verification_errors.push_back(
            strprintf("Verification failed between snapshots at heights %d and %d: "
                      "Applied diffs do not match target snapshot",
                      from_index->nHeight, to_index->nHeight));
    }

    return is_snapshot_pair_valid;
}

std::vector<std::pair<uint256, CDeterministicMNListDiff>> CDeterministicMNManager::RepairSnapshotPair(
    const CBlockIndex* from_index, const CBlockIndex* to_index, const CDeterministicMNList& from_snapshot,
    const CDeterministicMNList& to_snapshot, BuildListFromBlockFunc build_list_func, RecalcDiffsResult& result)
{
    CDeterministicMNList current_list = from_snapshot;
    // Temporary storage for recalculated diffs (one per block in this snapshot interval)
    std::vector<std::pair<uint256, CDeterministicMNListDiff>> temp_diffs;
    temp_diffs.reserve(to_index->nHeight - from_index->nHeight);

    LogPrintf("CDeterministicMNManager::%s -- Repairing: recalculating diffs between snapshots at heights %d and %d\n",
              __func__, from_index->nHeight, to_index->nHeight);

    try {
        for (int nHeight = from_index->nHeight + 1; nHeight <= to_index->nHeight; ++nHeight) {
            const CBlockIndex* pIndex = to_index->GetAncestor(nHeight);

            // Read the actual block from disk
            CBlock block;
            if (!node::ReadBlockFromDisk(block, pIndex, Params().GetConsensus())) {
                result.repair_errors.push_back(strprintf("CRITICAL: Failed to read block at height %d. "
                    "Cannot repair - full reindex required.", nHeight));
                return {}; // Critical error - cannot continue repair
            }

            // Use a dummy coins view to avoid UTXO lookups. At chain tip, coins from
            // historical blocks may already be spent. Since these blocks were fully
            // validated when originally connected, we don't need to re-verify coin
            // availability - we only need to extract special transactions.
            CCoinsView view_dummy;
            CCoinsViewCache view(&view_dummy);

            // Build the new list by processing this block's special transactions
            // Starting from current_list (our trusted state), not from corrupted diffs
            CDeterministicMNList next_list;
            BlockValidationState state;
            if (!build_list_func(block, pIndex->pprev, current_list, view, false, state, next_list)) {
                result.repair_errors.push_back(
                    strprintf("CRITICAL: Failed to build list for block at height %d: %s. "
                              "Cannot repair - full reindex required.", nHeight, state.ToString()));
                return {}; // Critical error - cannot continue repair
            }

            // Set the correct block hash
            next_list.SetBlockHash(pIndex->GetBlockHash());

            // Calculate the diff between current and next
            CDeterministicMNListDiff recalc_diff = current_list.BuildDiff(next_list);
            recalc_diff.nHeight = nHeight;
            // Store in temporary vector for this snapshot pair
            temp_diffs.emplace_back(pIndex->GetBlockHash(), recalc_diff);

            // Move forward
            current_list = next_list; // TODO: make CDeterministicMNList moveable
        }

        // Verify that applying all diffs results in the target snapshot
        if (current_list.IsEqual(to_snapshot)) {
            LogPrintf("CDeterministicMNManager::%s -- Successfully recalculated %d diffs between heights %d and %d\n",
                      __func__, temp_diffs.size(), from_index->nHeight, to_index->nHeight);
            return temp_diffs; // Success - return recalculated diffs
        } else {
            result.repair_errors.push_back(
                strprintf("CRITICAL: Recalculation failed between snapshots at heights %d and %d: "
                          "Applied diffs do not match target snapshot. Cannot repair - full reindex required.",
                          from_index->nHeight, to_index->nHeight));
            return {}; // Failed verification - return empty vector
        }
    } catch (const std::exception& e) {
        result.repair_errors.push_back(strprintf("CRITICAL: Exception during recalculation: %s. "
                                                  "Cannot repair - full reindex required.", e.what()));
        return {}; // Exception - return empty vector
    }
}

void CDeterministicMNManager::WriteRepairedDiffs(
    const std::vector<std::pair<uint256, CDeterministicMNListDiff>>& recalculated_diffs)
{
    AssertLockNotHeld(cs);

    if (recalculated_diffs.empty()) {
        return;
    }

    CDBBatch batch(m_evoDb.GetRawDB());
    const size_t BATCH_SIZE_THRESHOLD = 1 << 24; // 16MB
    size_t diffs_written = 0;

    LogPrintf("CDeterministicMNManager::%s -- Writing %d repaired diffs to database...\n",
              __func__, recalculated_diffs.size());

    for (const auto& [block_hash, diff] : recalculated_diffs) {
        batch.Write(std::make_pair(DB_LIST_DIFF, block_hash), diff);
        diffs_written++;

        // Write batch when it gets too large
        if (batch.SizeEstimate() >= BATCH_SIZE_THRESHOLD) {
            LogPrintf("CDeterministicMNManager::%s -- Flushing batch (%d diffs written so far)...\n",
                      __func__, diffs_written);
            m_evoDb.GetRawDB().WriteBatch(batch);
            batch.Clear();
        }
    }

    // Write any remaining diffs in the batch
    if (batch.SizeEstimate() > 0) {
        LogPrintf("CDeterministicMNManager::%s -- Writing final batch...\n", __func__);
        m_evoDb.GetRawDB().WriteBatch(batch);
        batch.Clear();
    }

    // Clear caches for repaired diffs so next read gets fresh data from disk
    // Must clear both diff cache and list cache since lists were built from old diffs
    LOCK(cs);
    for (const auto& [block_hash, diff] : recalculated_diffs) {
        mnListDiffsCache.erase(block_hash);
        mnListsCache.erase(block_hash);
    }

    LogPrintf("CDeterministicMNManager::%s -- Successfully repaired %d diffs (caches cleared)\n", __func__,
              recalculated_diffs.size());
}
