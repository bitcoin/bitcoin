// Copyright (c) 2019-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_UTIL_MACROS_H
#define BITCOIN_UTIL_MACROS_H

#define PASTE(x, y) x ## y
#define PASTE2(x, y) PASTE(x, y)

// Use __LINE__ to keep generated identifiers in header definitions
// consistent across translation units. Invocations with the same
// prefix in the same scope must expand on distinct lines.
#define BITCOIN_UNIQUE_NAME(name) PASTE2(name, __LINE__)

/**
 * Converts the parameter X to a string after macro replacement on X has been performed.
 * Don't merge these into one macro!
 */
#define STRINGIZE(X) DO_STRINGIZE(X)
#define DO_STRINGIZE(X) #X

#endif // BITCOIN_UTIL_MACROS_H
