AssumeUTXO background validation
--------------------------------

AssumeUTXO no longer downloads or validates blocks before the snapshot base. (#36598)
The `getchainstates` RPC and the `backgroundvalidation` field in `getblockchaininfo` have been removed.
Snapshot nodes remain limited to serving the available block range, and indexes stop and report that they are not synced.
Restart with `-reindex` to rebuild from genesis when the missing history is needed.
