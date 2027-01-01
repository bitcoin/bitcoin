// Copyright (c) 2009-2010 Satoshi Nakamoto
// Copyright (c) 2009-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_KEY_IO_H
#define BITCOIN_KEY_IO_H

#include <addresstype.h>
#include <key.h>
#include <pubkey.h>

#include <string>
#include <string_view>
#include <utility>
#include <vector>

class CChainParams;

CKey DecodeSecret(std::string_view str);
std::string EncodeSecret(const CKey& key);

CExtKey DecodeExtKey(std::string_view str);
std::string EncodeExtKey(const CExtKey& extkey);
CExtPubKey DecodeExtPubKey(std::string_view str);
std::string EncodeExtPubKey(const CExtPubKey& extpubkey);

/** Decode a base58-encoded extended key string as either an xprv or xpub, using a single
 *  base58 decode. The first element of the returned pair is valid if the string encodes
 *  an extended private key; the second if it encodes an extended public key. */
std::pair<CExtKey, CExtPubKey> DecodeExtKeyOrPubKey(std::string_view str);

/** Stamp an extended public key with this network's version bytes. Keys parsed from a
 *  descriptor carry none, since the base58 prefix is stripped on decoding, and they are
 *  needed whenever the key is serialized with its version, as BIP 174 does for
 *  PSBT_GLOBAL_XPUB. */
void SetExtPubKeyVersion(CExtPubKey& extpubkey);

std::string EncodeDestination(const CTxDestination& dest);
CTxDestination DecodeDestination(const std::string& str);
CTxDestination DecodeDestination(const std::string& str, std::string& error_msg, std::vector<int>* error_locations = nullptr);
bool IsValidDestinationString(const std::string& str);
bool IsValidDestinationString(const std::string& str, const CChainParams& params);

#endif // BITCOIN_KEY_IO_H
