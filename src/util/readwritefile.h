// Copyright (c) 2015-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_UTIL_READWRITEFILE_H
#define BITCOIN_UTIL_READWRITEFILE_H

#include <util/expected.h>
#include <util/fs.h>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <utility>
#include <vector>

/** Read full contents of a file and return them in a std::string.
 * Returns a pair <status, string>.
 * If an error occurred, status will be false, otherwise status will be true and the data will be returned in string.
 *
 * @param maxsize Puts a maximum size limit on the file that is read. If the file is larger than this, truncated data
 *         (with len > maxsize) will be returned.
 */
std::pair<bool,std::string> ReadBinaryFile(const fs::path &filename, size_t maxsize=std::numeric_limits<size_t>::max());

/** Write contents of std::string to a file.
 * @return true on success.
 */
bool WriteBinaryFile(const fs::path &filename, const std::string &data);

/**
 * Read a file that has possibly been created by a malicious actor.
 * @param[in] path Path to the file to read.
 * @param[in] must_size The file must be exactly this number of bytes.
 * @return The contents of the file (`must_size` bytes) or error string.
 */
util::Expected<std::vector<uint8_t>, std::string> ReadMaliciousFile(const fs::path& path, size_t must_size);

#endif // BITCOIN_UTIL_READWRITEFILE_H
