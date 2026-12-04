// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

//! @file
//! @brief Home for simple enum and struct type definitions.
//!
//! These can be used internally by functions in the libbitcoin_kernel library,
//! but also used externally by node, wallet, and GUI code.
//!
//! This file is intended to define only simple types that do not have external
//! dependencies. More complicated types should be defined in dedicated header
//! files.

#ifndef BITCOIN_KERNEL_TYPES_H
#define BITCOIN_KERNEL_TYPES_H

namespace kernel {
//! Information about chainstate that notifications are sent from.
struct ChainstateRole {
    //! Whether this is a notification from a chainstate validated from genesis.
    bool validated{true};

    //! Whether this is a notification from an inactive chainstate that is not
    //! syncing to the network tip.
    bool historical{false};
};
} // namespace kernel

#endif // BITCOIN_KERNEL_TYPES_H
