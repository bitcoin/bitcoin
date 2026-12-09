// Copyright (c) 2014-2025 The Dash Core developers
// Distributed under the MIT/X11 software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <governance/object.h>

#include <bls/bls.h>
#include <evo/deterministicmns.h>
#include <masternode/meta.h>
#include <masternode/sync.h>

#include <chainparams.h>
#include <index/txindex.h>
#include <key_io.h>
#include <logging.h>
#include <node/interface_ui.h>
#include <timedata.h>
#include <tinyformat.h>
#include <util/std23.h>
#include <util/strencodings.h>
#include <util/time.h>
#include <validation.h>
#include <validationinterface.h>

#include <univalue.h>

#include <algorithm>
#include <iostream>
#include <string>

namespace {

constexpr size_t MAX_DATA_SIZE = 512;
constexpr size_t MAX_NAME_SIZE = 40;

bool GetDataValue(const UniValue& objJSON, const std::string& strKey, std::string& strValueRet, std::string& strErrorMessages)
{
    try {
        strValueRet = objJSON[strKey].get_str();
        return true;
    } catch (std::exception& e) {
        strErrorMessages += std::string(e.what()) + std::string(";");
    } catch (...) {
        strErrorMessages += "Unknown exception;";
    }
    return false;
}

bool GetDataValue(const UniValue& objJSON, const std::string& strKey, int64_t& nValueRet, std::string& strErrorMessages)
{
    try {
        const UniValue& uValue = objJSON[strKey];
        if (uValue.getType() == UniValue::VNUM) {
            nValueRet = uValue.getInt<int64_t>();
            return true;
        }
    } catch (std::exception& e) {
        strErrorMessages += std::string(e.what()) + std::string(";");
    } catch (...) {
        strErrorMessages += "Unknown exception;";
    }
    return false;
}

bool GetDataValue(const UniValue& objJSON, const std::string& strKey, double& dValueRet, std::string& strErrorMessages)
{
    try {
        const UniValue& uValue = objJSON[strKey];
        if (uValue.getType() == UniValue::VNUM) {
            dValueRet = uValue.get_real();
            return true;
        }
    } catch (std::exception& e) {
        strErrorMessages += std::string(e.what()) + std::string(";");
    } catch (...) {
        strErrorMessages += "Unknown exception;";
    }
    return false;
}

bool ValidateType(const UniValue& objJSON, std::string& strErrorMessages)
{
    int64_t nType;
    if (!GetDataValue(objJSON, "type", nType, strErrorMessages)) {
        strErrorMessages += "type field not found;";
        return false;
    }

    if (nType != std23::to_underlying(GovernanceObject::PROPOSAL)) {
        strErrorMessages += strprintf("type is not %d;", std23::to_underlying(GovernanceObject::PROPOSAL));
        return false;
    }

    return true;
}

bool ValidateName(const UniValue& objJSON, std::string& strErrorMessages)
{
    std::string strName;
    if (!GetDataValue(objJSON, "name", strName, strErrorMessages)) {
        strErrorMessages += "name field not found;";
        return false;
    }

    if (strName.size() > MAX_NAME_SIZE) {
        strErrorMessages += strprintf("name exceeds %lu characters;", MAX_NAME_SIZE);
        return false;
    }

    if (strName.empty()) {
        strErrorMessages += "name cannot be empty;";
        return false;
    }

    static constexpr std::string_view strAllowedChars{"-_abcdefghijklmnopqrstuvwxyz0123456789"};

    strName = ToLower(strName);

    if (strName.find_first_not_of(strAllowedChars) != std::string::npos) {
        strErrorMessages += "name contains invalid characters;";
        return false;
    }

    return true;
}

bool ValidateStartEndEpoch(const UniValue& objJSON, bool fCheckExpiration, std::string& strErrorMessages)
{
    int64_t nStartEpoch = 0;
    int64_t nEndEpoch = 0;

    if (!GetDataValue(objJSON, "start_epoch", nStartEpoch, strErrorMessages)) {
        strErrorMessages += "start_epoch field not found;";
        return false;
    }

    if (!GetDataValue(objJSON, "end_epoch", nEndEpoch, strErrorMessages)) {
        strErrorMessages += "end_epoch field not found;";
        return false;
    }

    if (nEndEpoch <= nStartEpoch) {
        strErrorMessages += "end_epoch <= start_epoch;";
        return false;
    }

    const auto now{std::chrono::time_point_cast<std::chrono::seconds>(GetAdjustedTime())};
    if (fCheckExpiration && NodeSeconds{std::chrono::seconds{nEndEpoch}} <= now) {
        strErrorMessages += "expired;";
        return false;
    }

    return true;
}

bool ValidatePaymentAmount(const UniValue& objJSON, std::string& strErrorMessages)
{
    double dValue = 0.0;

    if (!GetDataValue(objJSON, "payment_amount", dValue, strErrorMessages)) {
        strErrorMessages += "payment_amount field not found;";
        return false;
    }

    if (dValue <= 0.0) {
        strErrorMessages += "payment_amount is negative;";
        return false;
    }

    // TODO: Should check for an amount which exceeds the budget but this is
    // currently difficult because start and end epochs are defined in terms of
    // clock time instead of block height.

    return true;
}

bool ValidatePaymentAddress(const UniValue& objJSON, bool fAllowScript, std::string& strErrorMessages)
{
    std::string strPaymentAddress;

    if (!GetDataValue(objJSON, "payment_address", strPaymentAddress, strErrorMessages)) {
        strErrorMessages += "payment_address field not found;";
        return false;
    }

    if (std::find_if(strPaymentAddress.begin(), strPaymentAddress.end(), IsSpace) != strPaymentAddress.end()) {
        strErrorMessages += "payment_address can't have whitespaces;";
        return false;
    }

    CTxDestination dest = DecodeDestination(strPaymentAddress);
    if (!IsValidDestination(dest)) {
        strErrorMessages += "payment_address is invalid;";
        return false;
    }

    const ScriptHash *scriptID = std::get_if<ScriptHash>(&dest);
    if (!fAllowScript && scriptID) {
        strErrorMessages += "script addresses are not supported;";
        return false;
    }

    return true;
}

/*
  The purpose of this function is to replicate the behavior of the
  Python urlparse function used by sentinel (urlparse.py).  This function
  should return false whenever urlparse raises an exception and true
  otherwise.
 */
bool CheckURL(const std::string& strURLIn)
{
    std::string strRest(strURLIn);
    std::string::size_type nPos = strRest.find(':');

    if (nPos != std::string::npos) {
        if (nPos < strRest.size()) {
            strRest = strRest.substr(nPos + 1);
        } else {
            strRest = "";
        }
    }

    // Process netloc
    if ((strRest.size() > 2) && (strRest.substr(0, 2) == "//")) {
        static constexpr std::string_view strNetlocDelimiters{"/?#"};

        strRest = strRest.substr(2);

        std::string::size_type nPos2 = strRest.find_first_of(strNetlocDelimiters);

        std::string strNetloc = strRest.substr(0, nPos2);

        if ((strNetloc.find('[') != std::string::npos) && (strNetloc.find(']') == std::string::npos)) {
            return false;
        }

        if ((strNetloc.find(']') != std::string::npos) && (strNetloc.find('[') == std::string::npos)) {
            return false;
        }
    }

    return true;
}

bool ValidateURL(const UniValue& objJSON, std::string& strErrorMessages)
{
    std::string strURL;
    if (!GetDataValue(objJSON, "url", strURL, strErrorMessages)) {
        strErrorMessages += "url field not found;";
        return false;
    }

    if (std::find_if(strURL.begin(), strURL.end(), IsSpace) != strURL.end()) {
        strErrorMessages += "url can't have whitespaces;";
        return false;
    }

    if (strURL.size() < 4U) {
        strErrorMessages += "url too short;";
        return false;
    }

    if (!CheckURL(strURL)) {
        strErrorMessages += "url invalid;";
        return false;
    }

    return true;
}

bool ParseProposalJSON(const std::string& strHexData, UniValue& objJSONOut, std::string& strErrorMessages)
{
    if (strHexData.empty()) return false;

    std::vector<unsigned char> v = ParseHex(strHexData);
    if (v.size() > MAX_DATA_SIZE) {
        strErrorMessages = strprintf("data exceeds %lu characters;", MAX_DATA_SIZE);
        return false;
    }

    const std::string strJSONData(v.begin(), v.end());
    if (strJSONData.empty()) return false;

    try {
        UniValue obj(UniValue::VOBJ);
        obj.read(strJSONData);
        if (!obj.isObject()) {
            throw std::runtime_error("Proposal must be a JSON object");
        }
        objJSONOut = obj;
        return true;
    } catch (std::exception& e) {
        strErrorMessages += std::string(e.what()) + std::string(";");
    } catch (...) {
        strErrorMessages += "Unknown exception;";
    }
    return false;
}

} // namespace

std::ostream& operator<<(std::ostream& os, governance_exception_type_enum_t eType)
{
    switch (eType) {
    case GOVERNANCE_EXCEPTION_NONE:
        os << "GOVERNANCE_EXCEPTION_NONE";
        break;
    case GOVERNANCE_EXCEPTION_WARNING:
        os << "GOVERNANCE_EXCEPTION_WARNING";
        break;
    case GOVERNANCE_EXCEPTION_PERMANENT_ERROR:
        os << "GOVERNANCE_EXCEPTION_PERMANENT_ERROR";
        break;
    case GOVERNANCE_EXCEPTION_TEMPORARY_ERROR:
        os << "GOVERNANCE_EXCEPTION_TEMPORARY_ERROR";
        break;
    case GOVERNANCE_EXCEPTION_INTERNAL_ERROR:
        os << "GOVERNANCE_EXCEPTION_INTERNAL_ERROR";
        break;
    }
    return os;
}

CGovernanceException::CGovernanceException(const std::string& strMessageIn,
                                           governance_exception_type_enum_t eTypeIn,
                                           int nNodePenaltyIn) :
    strMessage{strprintf("%s:%s", eTypeIn, strMessageIn)},
    eType{eTypeIn},
    nNodePenalty{nNodePenaltyIn}
{
}

CGovernanceObject::CGovernanceObject()
{
    // PARSE JSON DATA STORAGE (VCHDATA)
    LoadData();
}

CGovernanceObject::CGovernanceObject(const uint256& nHashParentIn, int nRevisionIn, int64_t nTimeIn,
                                     const uint256& nCollateralHashIn, const std::string& strDataHexIn) :
    cs(),
    m_obj{nHashParentIn, nRevisionIn, nTimeIn, nCollateralHashIn, strDataHexIn}
{
    // PARSE JSON DATA STORAGE (VCHDATA)
    LoadData();
}

CGovernanceObject::CGovernanceObject(const uint256& nHashParentIn, int nRevisionIn, NodeClock::time_point time,
                                     const uint256& nCollateralHashIn, const std::string& strDataHexIn) :
    CGovernanceObject{nHashParentIn, nRevisionIn, TicksSinceEpoch<std::chrono::seconds>(time), nCollateralHashIn, strDataHexIn}
{
}

CGovernanceObject::CGovernanceObject(const CGovernanceObject& other) :
    cs(),
    m_obj{other.m_obj},
    fCachedLocalValidity(other.fCachedLocalValidity),
    strLocalValidityError(other.strLocalValidityError),
    fUnparsable(other.fUnparsable)
{
    LOCK(other.cs);
    nDeletionTime = other.nDeletionTime;
    fCachedFunding = other.fCachedFunding;
    fCachedValid = other.fCachedValid;
    fCachedDelete = other.fCachedDelete;
    fCachedEndorsed = other.fCachedEndorsed;
    fDirtyCache = other.fDirtyCache;
    fExpired = other.fExpired;
    mapCurrentMNVotes = other.mapCurrentMNVotes;
    fileVotes = other.fileVotes;
}

bool CGovernanceObject::ProcessVote(CMasternodeMetaMan& mn_metaman, bool fRateChecksEnabled,
                                    const CDeterministicMNList& tip_mn_list, const CGovernanceVote& vote,
                                    CGovernanceException& exception)
{
    assert(mn_metaman.IsValid());

    LOCK(cs);

    // do not process already known valid votes twice
    if (fileVotes.HasVote(vote.GetHash())) {
        // nothing to do here, not an error
        std::string msg{strprintf("CGovernanceObject::%s -- Already known valid vote", __func__)};
        LogPrint(BCLog::GOBJECT, "%s\n", msg);
        exception = CGovernanceException(msg, GOVERNANCE_EXCEPTION_NONE);
        return false;
    }

    auto dmn = tip_mn_list.GetMNByCollateral(vote.GetMasternodeOutpoint());
    if (!dmn) {
        std::string msg{strprintf("CGovernanceObject::%s -- Masternode %s not found", __func__,
            vote.GetMasternodeOutpoint().ToStringShort())};
        const int penalty{tip_mn_list.IsCollateralAlias(vote.GetMasternodeOutpoint()) ? 0 : 20};
        exception = CGovernanceException(msg, GOVERNANCE_EXCEPTION_PERMANENT_ERROR, penalty);
        return false;
    }

    vote_signal_enum_t eSignal = vote.GetSignal();
    if (eSignal == VOTE_SIGNAL_NONE) {
        std::string msg{strprintf("CGovernanceObject::%s -- Vote signal: none", __func__)};
        LogPrint(BCLog::GOBJECT, "%s\n", msg);
        exception = CGovernanceException(msg, GOVERNANCE_EXCEPTION_WARNING);
        return false;
    }
    if (eSignal < VOTE_SIGNAL_NONE || eSignal >= VOTE_SIGNAL_UNKNOWN) {
        std::string msg{strprintf("CGovernanceObject::%s -- Unsupported vote signal: %s", __func__,
            CGovernanceVoting::ConvertSignalToString(vote.GetSignal()))};
        LogPrint(BCLog::GOBJECT, "%s\n", msg);
        exception = CGovernanceException(msg, GOVERNANCE_EXCEPTION_PERMANENT_ERROR, 20);
        return false;
    }
    vote_instance_t currentInstance;
    if (const auto it = mapCurrentMNVotes.find(vote.GetMasternodeOutpoint()); it != mapCurrentMNVotes.end()) {
        if (const auto it2 = it->second.mapInstances.find(static_cast<int>(eSignal)); it2 != it->second.mapInstances.end()) {
            currentInstance = it2->second;
        }
    }

    // Reject obsolete votes
    if (vote.GetTimestamp() < currentInstance.nCreationTime) {
        std::string msg{strprintf("CGovernanceObject::%s -- Obsolete vote", __func__)};
        LogPrint(BCLog::GOBJECT, "%s\n", msg);
        exception = CGovernanceException(msg, GOVERNANCE_EXCEPTION_NONE);
        return false;
    } else if (vote.GetTimestamp() == currentInstance.nCreationTime) {
        // Someone is doing something fishy, there can be no two votes from the same masternode
        // with the same timestamp for the same object and signal and yet different hash/outcome.
        std::string msg{strprintf("CGovernanceObject::%s -- Invalid vote, same timestamp for the different outcome", __func__)};
        if (vote.GetOutcome() < currentInstance.eOutcome) {
            // This is an arbitrary comparison, we have to agree on some way
            // to pick the "winning" vote.
            msg += ", rejected";
            LogPrint(BCLog::GOBJECT, "%s\n", msg);
            exception = CGovernanceException(msg, GOVERNANCE_EXCEPTION_NONE);
            return false;
        }
        msg += ", accepted";
        LogPrint(BCLog::GOBJECT, "%s\n", msg);
    }

    auto vote_time_update{currentInstance.last_update};
    if (fRateChecksEnabled) {
        const auto now{std::chrono::time_point_cast<std::chrono::seconds>(GetAdjustedTime())};
        if (currentInstance.last_update > now - GOVERNANCE_UPDATE_MIN) {
            std::string msg{strprintf("CGovernanceObject::%s -- Masternode voting too often, MN outpoint = %s, "
                                      "governance object hash = %s, last update = %d, current time = %d",
                __func__, vote.GetMasternodeOutpoint().ToStringShort(), GetHash().ToString(),
                TicksSinceEpoch<std::chrono::seconds>(currentInstance.last_update), TicksSinceEpoch<std::chrono::seconds>(now))};
            LogPrint(BCLog::GOBJECT, "%s\n", msg);
            exception = CGovernanceException(msg, GOVERNANCE_EXCEPTION_TEMPORARY_ERROR);
            return false;
        }
        vote_time_update = std::chrono::time_point_cast<std::chrono::seconds>(now);
    }

    bool onlyVotingKeyAllowed = m_obj.type == GovernanceObject::PROPOSAL && vote.GetSignal() == VOTE_SIGNAL_FUNDING;

    // Finally check that the vote is actually valid (done last because of cost of signature verification)
    if (!vote.IsValid(tip_mn_list, onlyVotingKeyAllowed)) {
        std::string msg{strprintf("CGovernanceObject::%s -- Invalid vote, MN outpoint = %s, governance object hash = %s, "
                                  "vote hash = %s",
            __func__, vote.GetMasternodeOutpoint().ToStringShort(), GetHash().ToString(), vote.GetHash().ToString())};
        LogPrint(BCLog::GOBJECT, "%s\n", msg);
        exception = CGovernanceException(msg, GOVERNANCE_EXCEPTION_PERMANENT_ERROR, 20);
        return false;
    }

    mn_metaman.AddGovernanceVote(dmn->proTxHash, vote.GetParentHash());

    mapCurrentMNVotes[vote.GetMasternodeOutpoint()].mapInstances[static_cast<int>(eSignal)] =
        vote_instance_t(vote.GetOutcome(), vote_time_update, vote.GetTimestamp());
    fileVotes.AddVote(vote);
    fDirtyCache = true;
    // SEND NOTIFICATION TO SCRIPT/ZMQ
    GetMainSignals().NotifyGovernanceVote(std::make_shared<CDeterministicMNList>(tip_mn_list),
                                          std::make_shared<const CGovernanceVote>(vote), vote.GetHash().ToString());
    uiInterface.NotifyGovernanceChanged();
    return true;
}

void CGovernanceObject::ClearMasternodeVotes(const CDeterministicMNList& tip_mn_list)
{
    LOCK(cs);

    auto it = mapCurrentMNVotes.begin();
    while (it != mapCurrentMNVotes.end()) {
        if (!tip_mn_list.HasMNByCollateral(it->first)) {
            fileVotes.RemoveVotesFromMasternode(it->first);
            mapCurrentMNVotes.erase(it++);
            fDirtyCache = true;
        } else {
            ++it;
        }
    }
}

std::set<uint256> CGovernanceObject::RemoveInvalidVotes(const CDeterministicMNList& tip_mn_list, const COutPoint& mnOutpoint)
{
    LOCK(cs);

    auto it = mapCurrentMNVotes.find(mnOutpoint);
    if (it == mapCurrentMNVotes.end()) {
        // don't even try as we don't have any votes from this MN
        return {};
    }

    auto removedVotes = fileVotes.RemoveInvalidVotes(tip_mn_list, mnOutpoint, m_obj.type == GovernanceObject::PROPOSAL);
    if (removedVotes.empty()) {
        return {};
    }

    auto nParentHash = GetHash();
    for (auto jt = it->second.mapInstances.begin(); jt != it->second.mapInstances.end(); ) {
        CGovernanceVote tmpVote{mnOutpoint, nParentHash, static_cast<vote_signal_enum_t>(jt->first), jt->second.eOutcome};
        tmpVote.SetTime(jt->second.nCreationTime);
        if (removedVotes.count(tmpVote.GetHash())) {
            jt = it->second.mapInstances.erase(jt);
        } else {
            ++jt;
        }
    }
    if (it->second.mapInstances.empty()) {
        mapCurrentMNVotes.erase(it);
    }

    std::string removedStr;
    for (const auto& h : removedVotes) {
        removedStr += strprintf("  %s\n", h.ToString());
    }
    LogPrintf("CGovernanceObject::%s -- Removed %d invalid votes for %s from MN %s:\n%s", __func__, removedVotes.size(), nParentHash.ToString(), mnOutpoint.ToString(), removedStr); /* Continued */
    fDirtyCache = true;

    return removedVotes;
}

uint256 CGovernanceObject::GetHash() const
{
    return m_obj.GetHash();
}

uint256 CGovernanceObject::GetDataHash() const
{
    CHashWriter ss(SER_GETHASH, PROTOCOL_VERSION);
    ss << GetDataAsHexString();

    return ss.GetHash();
}

uint256 CGovernanceObject::GetSignatureHash() const
{
    return SerializeHash(*this);
}

void CGovernanceObject::SetMasternodeOutpoint(const COutPoint& outpoint)
{
    m_obj.masternodeOutpoint = outpoint;
}

void CGovernanceObject::SetSignature(Span<const uint8_t> sig)
{
    m_obj.vchSig.assign(sig.begin(), sig.end());
}

bool CGovernanceObject::CheckSignature(const CBLSPublicKey& pubKey) const
{
    CBLSSignature sig;
    sig.SetBytes(m_obj.vchSig, false);
    if (!sig.VerifyInsecure(pubKey, GetSignatureHash(), false)) {
        LogPrintf("CGovernanceObject::CheckSignature -- VerifyInsecure() failed\n");
        return false;
    }
    return true;
}

/**
   Return the actual object from the vchData JSON structure.

   Returns an empty object on error.
 */
UniValue CGovernanceObject::GetJSONObject() const
{
    UniValue obj(UniValue::VOBJ);
    if (m_obj.vchData.empty()) {
        return obj;
    }

    UniValue objResult(UniValue::VOBJ);
    GetData(objResult);

    if (objResult.isObject()) {
        obj = objResult;
    } else {
        const std::vector<UniValue>& arr1 = objResult.getValues();
        const std::vector<UniValue>& arr2 = arr1.at(0).getValues();
        obj = arr2.at(1);
    }

    return obj;
}

UniValue CGovernanceObject::GetStateJson(const ChainstateManager& chainman, const CDeterministicMNList& tip_mn_list, const std::string& local_valid_key) const
{
    UniValue ret(UniValue::VOBJ);
    ret.pushKV("DataHex", GetDataAsHexString());
    ret.pushKV("DataString", GetDataAsPlainString());
    ret.pushKV("Hash", GetHash().ToString());
    ret.pushKV("CollateralHash", GetCollateralHash().ToString());
    ret.pushKV("ObjectType", std23::to_underlying(GetObjectType()));
    ret.pushKV("CreationTime", GetCreationTime());
    if (const COutPoint& outpoint = GetMasternodeOutpoint(); outpoint != COutPoint{}) {
        ret.pushKV("SigningMasternode", outpoint.ToStringShort());
    }
    std::string strError;
    ret.pushKV(local_valid_key, WITH_LOCK(::cs_main, return IsValidLocally(tip_mn_list, chainman, strError, /*fCheckCollateral=*/false)));
    ret.pushKV("IsValidReason", strError.c_str());
    LOCK(cs);
    ret.pushKV("fCachedValid", fCachedValid);
    ret.pushKV("fCachedFunding", fCachedFunding);
    ret.pushKV("fCachedDelete", fCachedDelete);
    ret.pushKV("fCachedEndorsed", fCachedEndorsed);
    return ret;
}

/**
*   LoadData
*   --------------------------------------------------------
*
*   Attempt to load data from vchData
*
*/

void CGovernanceObject::LoadData()
{
    if (m_obj.vchData.empty()) {
        return;
    }

    try {
        // ATTEMPT TO LOAD JSON STRING FROM VCHDATA
        UniValue objResult(UniValue::VOBJ);
        GetData(objResult);
        LogPrint(BCLog::GOBJECT, "CGovernanceObject::LoadData -- GetDataAsPlainString = %s\n", GetDataAsPlainString());
        UniValue obj = GetJSONObject();
        m_obj.type = GovernanceObject(obj["type"].getInt<int>());
    } catch (std::exception& e) {
        fUnparsable = true;
        LogPrintf("%s\n", strprintf("CGovernanceObject::LoadData -- Error parsing JSON, e.what() = %s", e.what()));
        return;
    } catch (...) {
        fUnparsable = true;
        LogPrintf("%s\n", strprintf("CGovernanceObject::LoadData -- Unknown Error parsing JSON"));
        return;
    }
}

/**
*   GetData - Example usage:
*   --------------------------------------------------------
*
*   Decode governance object data into UniValue(VOBJ)
*
*/

void CGovernanceObject::GetData(UniValue& objResult) const
{
    UniValue o(UniValue::VOBJ);
    std::string s = GetDataAsPlainString();
    o.read(s);
    objResult = o;
}

UniValue CGovernanceObject::GetInnerJson() const
{
    return m_obj.ToJson();
}

UniValue CGovernanceObject::GetVotesJson(const CDeterministicMNList& tip_mn_list, vote_signal_enum_t signal) const
{
    UniValue obj(UniValue::VOBJ);
    obj.pushKV("AbsoluteYesCount", GetAbsoluteYesCount(tip_mn_list, signal));
    obj.pushKV("YesCount", GetYesCount(tip_mn_list, signal));
    obj.pushKV("NoCount", GetNoCount(tip_mn_list, signal));
    obj.pushKV("AbstainCount", GetAbstainCount(tip_mn_list, signal));
    return obj;
}

/**
*   GetData - As
*   --------------------------------------------------------
*
*/
std::string CGovernanceObject::GetDataAsHexString() const
{
    return m_obj.GetDataAsHexString();
}

std::string CGovernanceObject::GetDataAsPlainString() const
{
    return m_obj.GetDataAsPlainString();
}

void CGovernanceObject::UpdateLocalValidity(const CDeterministicMNList& tip_mn_list, const ChainstateManager& chainman)
{
    AssertLockHeld(::cs_main);
    // THIS DOES NOT CHECK COLLATERAL, THIS IS CHECKED UPON ORIGINAL ARRIVAL
    fCachedLocalValidity = IsValidLocally(tip_mn_list, chainman, strLocalValidityError, false);
}


bool CGovernanceObject::IsValidLocally(const CDeterministicMNList& tip_mn_list, const ChainstateManager& chainman, std::string& strError, bool fCheckCollateral) const
{
    bool fMissingConfirmations = false;

    return IsValidLocally(tip_mn_list, chainman, strError, fMissingConfirmations, fCheckCollateral);
}

bool CGovernanceObject::IsValidLocally(const CDeterministicMNList& tip_mn_list, const ChainstateManager& chainman, std::string& strError, bool& fMissingConfirmations, bool fCheckCollateral) const
{
    AssertLockHeld(::cs_main);

    fMissingConfirmations = false;

    if (fUnparsable) {
        strError = "Object data unparsable";
        return false;
    }

    switch (m_obj.type) {
    case GovernanceObject::PROPOSAL: {
        // Note: It's ok to have expired proposals
        // they are going to be cleared by CGovernanceManager::CheckAndRemove()
        // TODO: should they be tagged as "expired" to skip vote downloading?
        std::string strValidationError;
        if (!governance::ValidateProposal(GetDataAsHexString(), strValidationError, /*fCheckExpiration=*/false)) {
            strError = strprintf("Invalid proposal data, error messages: %s", strValidationError);
            return false;
        }
        if (fCheckCollateral && !IsCollateralValid(chainman, strError, fMissingConfirmations)) {
            strError = "Invalid proposal collateral";
            return false;
        }
        return true;
    }
    case GovernanceObject::TRIGGER: {
        if (!fCheckCollateral) {
            // nothing else we can check here (yet?)
            return true;
        }

        std::string strOutpoint = m_obj.masternodeOutpoint.ToStringShort();
        auto dmn = tip_mn_list.GetMNByCollateral(m_obj.masternodeOutpoint);
        if (!dmn) {
            strError = "Failed to find Masternode by UTXO, missing masternode=" + strOutpoint;
            return false;
        }

        // Check that we have a valid MN signature
        if (!CheckSignature(dmn->pdmnState->pubKeyOperator.Get())) {
            strError = "Invalid masternode signature for: " + strOutpoint + ", pubkey = " + dmn->pdmnState->pubKeyOperator.ToString();
            return false;
        }

        return true;
    }
    default: {
        strError = strprintf("Invalid object type %d", std23::to_underlying(m_obj.type));
        return false;
    }
    }
}

CAmount CGovernanceObject::GetMinCollateralFee() const
{
    // Only 1 type has a fee for the moment but switch statement allows for future object types
    switch (m_obj.type) {
        case GovernanceObject::PROPOSAL: {
            return GOVERNANCE_PROPOSAL_FEE_TX;
        }
        case GovernanceObject::TRIGGER: {
            return 0;
        }
        default: {
            return MAX_MONEY;
        }
    }
}

bool CGovernanceObject::IsCollateralValid(const ChainstateManager& chainman, std::string& strError, bool& fMissingConfirmations) const
{
    AssertLockHeld(::cs_main);

    strError = "";
    fMissingConfirmations = false;
    uint256 nExpectedHash = GetHash();

    CTransactionRef txCollateral;
    uint256 nBlockHash;
    if (g_txindex) {
        g_txindex->FindTx(m_obj.collateralHash, nBlockHash, txCollateral);
    }

    if (!txCollateral) {
        strError = strprintf("Can't find collateral tx %s", m_obj.collateralHash.ToString());
        LogPrintf("CGovernanceObject::IsCollateralValid -- %s\n", strError);
        return false;
    }

    if (nBlockHash == uint256()) {
        strError = strprintf("Collateral tx %s is not mined yet", txCollateral->ToString());
        LogPrintf("CGovernanceObject::IsCollateralValid -- %s\n", strError);
        return false;
    }

    if (txCollateral->vout.empty()) {
        strError = "tx vout is empty";
        LogPrintf("CGovernanceObject::IsCollateralValid -- %s\n", strError);
        return false;
    }

    // LOOK FOR SPECIALIZED GOVERNANCE SCRIPT (PROOF OF BURN)

    CScript findScript;
    findScript << OP_RETURN << ToByteVector(nExpectedHash);

    CAmount nMinFee = GetMinCollateralFee();

    LogPrint(BCLog::GOBJECT, "CGovernanceObject::IsCollateralValid -- txCollateral->vout.size() = %s, findScript = %s, nMinFee = %lld\n",
                txCollateral->vout.size(), HexStr(findScript), nMinFee);

    bool foundOpReturn = false;
    for (const auto& output : txCollateral->vout) {
        LogPrint(BCLog::GOBJECT, "CGovernanceObject::IsCollateralValid -- txout = %s, output.nValue = %lld, output.scriptPubKey = %s\n",
                    output.ToString(), output.nValue, HexStr(output.scriptPubKey));
        if (!output.scriptPubKey.IsPayToPublicKeyHash() && !output.scriptPubKey.IsUnspendable()) {
            strError = strprintf("Invalid Script %s", txCollateral->ToString());
            LogPrintf("CGovernanceObject::IsCollateralValid -- %s\n", strError);
            return false;
        }
        if (output.scriptPubKey == findScript && output.nValue >= nMinFee) {
            foundOpReturn = true;
        }
    }

    if (!foundOpReturn) {
        strError = strprintf("Couldn't find opReturn %s in %s", nExpectedHash.ToString(), txCollateral->ToString());
        LogPrintf("CGovernanceObject::IsCollateralValid -- %s\n", strError);
        return false;
    }

    // GET CONFIRMATIONS FOR TRANSACTION

    AssertLockHeld(::cs_main);
    int nConfirmationsIn = 0;
    if (nBlockHash != uint256()) {
        const CBlockIndex* pindex = chainman.m_blockman.LookupBlockIndex(nBlockHash);
        if (pindex && chainman.ActiveChain().Contains(pindex)) {
            nConfirmationsIn += chainman.ActiveChain().Height() - pindex->nHeight + 1;
        }
    }

    if (nConfirmationsIn < GOVERNANCE_FEE_CONFIRMATIONS) {
        strError = strprintf("Collateral requires at least %d confirmations to be relayed throughout the network (it has only %d)", GOVERNANCE_FEE_CONFIRMATIONS, nConfirmationsIn);
        if (nConfirmationsIn >= GOVERNANCE_MIN_RELAY_FEE_CONFIRMATIONS) {
            fMissingConfirmations = true;
            strError += ", pre-accepted -- waiting for required confirmations";
        } else {
            strError += ", rejected -- try again later";
        }
        LogPrintf("CGovernanceObject::IsCollateralValid -- %s\n", strError);

        return false;
    }

    strError = "valid";
    return true;
}

int CGovernanceObject::CountMatchingVotes(const CDeterministicMNList& tip_mn_list, vote_signal_enum_t eVoteSignalIn, vote_outcome_enum_t eVoteOutcomeIn) const
{
    AssertLockHeld(cs);

    int nCount = 0;
    for (const auto& [outpoint, recVote] : mapCurrentMNVotes) {
        auto it2 = recVote.mapInstances.find(eVoteSignalIn);
        if (it2 != recVote.mapInstances.end() && it2->second.eOutcome == eVoteOutcomeIn) {
            // 4x times weight vote for EvoNode owners.
            // No need to check if v19 is active since no EvoNode are allowed to register before v19s
            auto dmn = tip_mn_list.GetMNByCollateral(outpoint);
            if (dmn != nullptr) nCount += GetMnType(dmn->nType).voting_weight;
        }
    }
    return nCount;
}

/**
*   Get specific vote counts for each outcome (funding, validity, etc)
*/

int CGovernanceObject::GetAbsoluteYesCount(const CDeterministicMNList& tip_mn_list, vote_signal_enum_t eVoteSignalIn) const
{
    AssertLockNotHeld(cs);
    return GetYesCount(tip_mn_list, eVoteSignalIn) - GetNoCount(tip_mn_list, eVoteSignalIn);
}

int CGovernanceObject::GetAbsoluteNoCount(const CDeterministicMNList& tip_mn_list, vote_signal_enum_t eVoteSignalIn) const
{
    AssertLockNotHeld(cs);
    return GetNoCount(tip_mn_list, eVoteSignalIn) - GetYesCount(tip_mn_list, eVoteSignalIn);
}

int CGovernanceObject::GetYesCount(const CDeterministicMNList& tip_mn_list, vote_signal_enum_t eVoteSignalIn) const
{
    AssertLockNotHeld(cs);
    return WITH_LOCK(cs, return CountMatchingVotes(tip_mn_list, eVoteSignalIn, VOTE_OUTCOME_YES));
}

int CGovernanceObject::GetNoCount(const CDeterministicMNList& tip_mn_list, vote_signal_enum_t eVoteSignalIn) const
{
    AssertLockNotHeld(cs);
    return WITH_LOCK(cs, return CountMatchingVotes(tip_mn_list, eVoteSignalIn, VOTE_OUTCOME_NO));
}

int CGovernanceObject::GetAbstainCount(const CDeterministicMNList& tip_mn_list, vote_signal_enum_t eVoteSignalIn) const
{
    AssertLockNotHeld(cs);
    return WITH_LOCK(cs, return CountMatchingVotes(tip_mn_list, eVoteSignalIn, VOTE_OUTCOME_ABSTAIN));
}

CGovernanceObject::UniqueVoterCount CGovernanceObject::GetUniqueVoterCount(const CDeterministicMNList& tip_mn_list, vote_signal_enum_t eVoteSignalIn) const
{
    LOCK(cs);
    UniqueVoterCount result;
    for (const auto& [outpoint, recVote] : mapCurrentMNVotes) {
        if (recVote.mapInstances.count(eVoteSignalIn) == 0) {
            continue;
        }
        auto dmn = tip_mn_list.GetMNByCollateral(outpoint);
        if (!dmn) {
            continue;
        }
        if (dmn->nType == MnType::Evo) {
            ++result.m_evo;
        } else {
            ++result.m_regular;
        }
    }
    return result;
}

bool CGovernanceObject::GetCurrentMNVotes(const COutPoint& mnCollateralOutpoint, vote_rec_t& voteRecord) const
{
    LOCK(cs);

    auto it = mapCurrentMNVotes.find(mnCollateralOutpoint);
    if (it == mapCurrentMNVotes.end()) {
        return false;
    }
    voteRecord = it->second;
    return true;
}

void CGovernanceObject::UpdateSentinelVariables(const CDeterministicMNList& tip_mn_list)
{
    AssertLockNotHeld(cs);

    // CALCULATE MINIMUM SUPPORT LEVELS REQUIRED

    int nWeightedMnCount = static_cast<int>(tip_mn_list.GetCounts().m_valid_weighted);
    if (nWeightedMnCount == 0) return;

    // CALCULATE THE MINIMUM VOTE COUNT REQUIRED FOR FULL SIGNAL

    int nAbsVoteReq = std::max(Params().GetConsensus().nGovernanceMinQuorum, nWeightedMnCount / 10);
    int nAbsDeleteReq = std::max(Params().GetConsensus().nGovernanceMinQuorum, (2 * nWeightedMnCount) / 3);

    // COUNT VOTES AND SET ALL SENTINEL FLAGS IN ONE CRITICAL SECTION

    LOCK(cs);
    const auto absolute_yes_count = [&](vote_signal_enum_t signal) EXCLUSIVE_LOCKS_REQUIRED(cs) {
        return CountMatchingVotes(tip_mn_list, signal, VOTE_OUTCOME_YES) -
               CountMatchingVotes(tip_mn_list, signal, VOTE_OUTCOME_NO);
    };
    const auto absolute_no_count = [&](vote_signal_enum_t signal) EXCLUSIVE_LOCKS_REQUIRED(cs) {
        return CountMatchingVotes(tip_mn_list, signal, VOTE_OUTCOME_NO) -
               CountMatchingVotes(tip_mn_list, signal, VOTE_OUTCOME_YES);
    };

    fDirtyCache = false;
    fCachedFunding = absolute_yes_count(VOTE_SIGNAL_FUNDING) >= nAbsVoteReq;
    if (absolute_yes_count(VOTE_SIGNAL_DELETE) >= nAbsDeleteReq) {
        MarkForDeletion(GetTime<std::chrono::seconds>().count());
    }
    fCachedEndorsed = absolute_yes_count(VOTE_SIGNAL_ENDORSED) >= nAbsVoteReq;
    fCachedValid = absolute_no_count(VOTE_SIGNAL_VALID) < nAbsVoteReq;
}

namespace governance {
bool ValidateProposal(const std::string& strDataHex, std::string& strErrorOut,
                      bool fCheckExpiration, bool fAllowScript)
{
    UniValue objJSON(UniValue::VOBJ);
    if (!ParseProposalJSON(strDataHex, objJSON, strErrorOut)) {
        strErrorOut += "JSON parsing error;";
        return false;
    }
    if (!ValidateType(objJSON, strErrorOut)) {
        strErrorOut += "Invalid type;";
        return false;
    }
    if (!ValidateName(objJSON, strErrorOut)) {
        strErrorOut += "Invalid name;";
        return false;
    }
    if (!ValidateStartEndEpoch(objJSON, fCheckExpiration, strErrorOut)) {
        strErrorOut += "Invalid start:end range;";
        return false;
    }
    if (!ValidatePaymentAmount(objJSON, strErrorOut)) {
        strErrorOut += "Invalid payment amount;";
        return false;
    }
    if (!ValidatePaymentAddress(objJSON, fAllowScript, strErrorOut)) {
        strErrorOut += "Invalid payment address;";
        return false;
    }
    if (!ValidateURL(objJSON, strErrorOut)) {
        strErrorOut += "Invalid URL;";
        return false;
    }
    return true;
}
} // namespace governance
