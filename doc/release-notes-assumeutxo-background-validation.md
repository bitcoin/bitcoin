AssumeUTXO validation
---------------------

Ordinary initial block download checks the latest commitment for the network. (#36543)
If the hash differs or cannot be computed, the node logs the failure and warns GUI and RPC users for the current session without stopping synchronization.
The check flushes pending changes and hashes the UTXO set, which can take several minutes.

The `getchainstates` RPC and the `backgroundvalidation` field in `getblockchaininfo` have been removed. (#36598)
