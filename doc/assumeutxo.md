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

Before importing, the node must be at genesis and its block index must already contain the header chain through the snapshot's base block.
Startup fails if the required headers are missing, reindexing is unfinished, the chainstate has advanced, or block data beyond genesis is stored.
With the receiver started with `-networkactive=0`, use `submitheader` to populate its block index without downloading blocks, then restart with `-loadtxoutset`.
The import finishes before networking and normal RPC operation begin.
Existing snapshot chainstates resume without this option.

```
$ bitcoind -loadtxoutset=/path/to/input
```

Remove `-loadtxoutset` after the first successful import.
After the snapshot has loaded, the node syncs from the snapshot base to the
network tip. Blocks before the snapshot base are not downloaded or validated.

### Pruning

A pruned node can load a snapshot. To save space, it's possible to delete the
snapshot file once startup finishes.

The pre-snapshot chainstate remains on disk but is not advanced.

### Indexes

Indexes stop and report that they are not synced because historical blocks are
not downloaded. Restart with `-reindex` to rebuild them from genesis.

## Checking the commitment during block validation

When block connection reaches the corresponding block, ordinary block validation
verifies the provided AssumeUTXO hash and raises a GUI/RPC warning on a mismatch.
The node flushes pending changes to disk, hashes the UTXO set, and compares
the hash with the commitment. This can take several minutes. The check also runs
during reindexing or a reorg, and does not run retroactively after startup beyond
that height.

## Generating a snapshot

The RPC command `dumptxoutset` can be used to generate a snapshot for the current
tip (using type "latest") or a recent height (using type "rollback"). A generated
snapshot from one node can then be loaded
into another node that meets the requirements above. However, keep in mind that the snapshot hash needs to be
configured in the chainparams to make it usable. If there is no snapshot hash for
the height you have chosen already, you will need to change the code there and
re-compile.

Using the type parameter "rollback", `dumptxoutset` can also be used to verify the
hardcoded snapshot hash in the source code by regenerating the snapshot and
comparing the hash.

Example usage:

```
$ bitcoin-cli -rpcclienttimeout=0 -named dumptxoutset /path/to/output rollback=965000
```

Rollback operates on a temporary copy of the UTXO set and can take several minutes.
