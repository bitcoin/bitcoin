# Assumeutxo Usage

Assumeutxo is a feature that allows fast bootstrapping of a bitcoind instance.

For notes on the design of Assumeutxo, please refer to [the design doc](/doc/design/assumeutxo.md).

## Loading a snapshot

There is currently no canonical source for snapshots, but any downloaded snapshot
will be checked against a hash that's been hardcoded in source code. If there is
no source for the snapshot you need, you can generate it yourself using
`dumptxoutset` on another node that is already synced (see
[Generating a snapshot](#generating-a-snapshot)).

Each release supports only the newest AssumeUTXO commitment for each production
network. To load an older snapshot for research or other purposes, use a release
that contains its commitment or restore that commitment as `m_assumeutxo_data`
in `src/kernel/chainparams.cpp` and recompile.

Once you've obtained the snapshot, you can use the RPC command `loadtxoutset` to
load it.

```
$ bitcoin-cli -rpcclienttimeout=0 loadtxoutset /path/to/input
```

After the snapshot has loaded, the node syncs from the snapshot base to the
network tip. Blocks before the snapshot base are not downloaded or validated.

### Pruning

A pruned node can load a snapshot. To save space, it's possible to delete the
snapshot file as soon as `loadtxoutset` finishes.

The pre-snapshot chainstate remains on disk but is not advanced.

### Indexes

Indexes stop and report that they are not synced because historical blocks are
not downloaded. Restart with `-reindex` to rebuild them from genesis.

## Checking the commitment during block validation

When a node syncing from genesis connects the committed block, it flushes the coins cache and hashes the UTXO set, which can take several minutes.
If the hash differs from the commitment or the node cannot compute it, the node logs the failure and warns GUI and RPC users without stopping synchronization.
The warning lasts until shutdown.

Reindexing or a reorganization can trigger the same check when the block is connected again.
Restarting beyond the commitment height does not repeat the check.

## Generating a snapshot

The RPC command `dumptxoutset` can be used to generate a snapshot for the current
tip (using type "latest") or a recent height (using type "rollback"). A generated
snapshot from one node can then be loaded
on any other node. However, keep in mind that the snapshot hash needs to be
configured in the chainparams to make it usable. If there is no snapshot hash for
the height you have chosen already, you will need to change the code there and
re-compile.

Using the type parameter "rollback", `dumptxoutset` can also be used to verify the
hardcoded snapshot hash in the source code by regenerating the snapshot and
comparing the hash.

Example usage:

```
$ bitcoin-cli -rpcclienttimeout=0 dumptxoutset /path/to/output rollback
```

Rollback operates on a temporary copy of the UTXO set and can take several minutes.
