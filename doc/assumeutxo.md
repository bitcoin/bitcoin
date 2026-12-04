# AssumeUTXO commitment

Bitcoin Core provides the newest AssumeUTXO UTXO-set commitment for each production network.
Older commitments can be restored as `m_assumeutxo_data` in `src/kernel/chainparams.cpp` for research or compatibility testing.

Existing snapshots can still resume, but new imports are disabled.

## Checking the commitment during block validation

When a node syncing from genesis connects the committed block, it flushes the coins cache and hashes the UTXO set, which can take several minutes.
If the hash differs from the commitment or the node cannot compute it, the node logs the failure and warns GUI and RPC users without stopping synchronization.
The warning lasts until shutdown.

Reindexing or a reorganization can trigger the same check when the block is connected again.
Restarting beyond the commitment height does not repeat the check.

## Reproducing the commitment

The `dumptxoutset` RPC can generate a snapshot for the current tip (using type `latest`) or a specified earlier height or block hash (using the `rollback` option).
Use it at the configured height to reproduce the hardcoded commitment:

```
$ bitcoin-cli -rpcclienttimeout=0 -named dumptxoutset utxo.dat rollback=965000
```

Rollback uses a temporary copy of the UTXO set.

`dumptxoutset` can take several minutes, so use `-rpcclienttimeout=0` to disable the client timeout.
