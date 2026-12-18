UTXO snapshot loading
---------------------

AssumeUTXO snapshot loading has been removed. (#36598)
The hidden `loadtxoutset` RPC returns `RPC_METHOD_NOT_FOUND` with migration guidance.
The `getchainstates` RPC and the `backgroundvalidation` field in `getblockchaininfo` have also been removed.
`getchaintxstats` now always returns `txcount` for blocks on the active chain.

If you loaded a snapshot, finish background validation and restart once with a version that supports it before upgrading.
This moves the validated snapshot into the ordinary chainstate directory.
Alternatively, delete the datadir's `chainstate_snapshot` directory and restart with `-reindex` to discard the snapshot, rebuild the block index, and download any missing blocks.
`-reindex-chainstate` preserves the block index, so startup still fails if it contains assumed transaction counts or a gap in chain validity.

The `dumptxoutset` RPC remains available.
