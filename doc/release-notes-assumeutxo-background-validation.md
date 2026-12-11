AssumeUTXO validation
---------------------

AssumeUTXO no longer downloads or validates blocks before the snapshot base. (#36598)
Ordinary initial block download checks the latest commitment for the network.
If the hash differs or cannot be computed, the node logs the failure and warns GUI and RPC users for the current session without stopping synchronization.
Older snapshots can no longer be loaded, and nodes using a retired commitment cannot resume their snapshot chainstate. (#36543)
The check flushes pending changes and hashes the UTXO set, which can take several minutes.
Snapshot loading reuses the active chainstate instead of keeping a second chainstate for historical validation.
The `getchainstates` RPC and the `backgroundvalidation` field in `getblockchaininfo` have been removed.
Snapshot nodes remain limited to serving the available block range, and indexes stop and report that they are not synced.
Restart with `-reindex` to rebuild from genesis when the missing history is needed.
