# AssumeUTXO commitment

Bitcoin Core provides the newest AssumeUTXO UTXO-set commitment for each production network.
Older commitments can be restored as `m_assumeutxo_data` in `src/kernel/chainparams.cpp` for research or compatibility testing.

## Checking the commitment during block validation

When block connection reaches the corresponding block, ordinary block validation verifies the provided AssumeUTXO hash and raises a GUI/RPC warning on a mismatch.
The node flushes pending changes to disk, hashes the UTXO set, and compares the hash with the commitment.
This can take several minutes.
The check also runs during reindexing or a reorganization, and does not run retroactively after startup beyond that height.

## Reproducing the commitment

The `dumptxoutset` RPC can generate a snapshot for the current tip (using type `latest`) or a specified earlier height or block hash (using the `rollback` option).
Use it at the configured height to reproduce the hardcoded commitment:

```
$ bitcoin-cli -rpcclienttimeout=0 -named dumptxoutset utxo.dat rollback=965000
```

Rollback uses a temporary copy of the UTXO set.

`dumptxoutset` can take several minutes, so use `-rpcclienttimeout=0` to disable the client timeout.
