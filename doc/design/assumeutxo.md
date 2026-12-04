# Assumeutxo Design

For notes on the usage of Assumeutxo, please refer to [the usage doc](/doc/assumeutxo.md).

## General background

- [assumeutxo proposal](https://github.com/jamesob/assumeutxo-docs/tree/2019-04-proposal/proposal)
- [Github issue](https://github.com/bitcoin/bitcoin/issues/15605)
- [draft PR](https://github.com/bitcoin/bitcoin/pull/15606)

## Design notes

- The concept of UTXO snapshots is treated as an implementation detail that lives
  behind the ChainstateManager interface. The external presentation of the changes
  required to facilitate the use of UTXO snapshots is the understanding that there are
  now certain regions of the chain that can be temporarily assumed to be valid.
  In certain cases, e.g. wallet rescanning, this is very similar to dealing with
  a pruned chain.

  Logic outside ChainstateManager should try not to know about snapshots, instead
  preferring to work in terms of more general states like assumed-valid. The exception
  is `node::HistoricalReplayVerifier`, which validates the snapshot.

## Loading a snapshot

There is a single `Chainstate` object at all times. `loadtxoutset` calls
`ChainstateManager::ActivateSnapshot()`, which loads the snapshot into a temporary
chainstate and checks its hash against the compiled value in
`CMainParams::m_assumeutxo_data` (see `PopulateAndValidateSnapshot()`). The chainstate
keeps syncing during that time.

The coins of the snapshot then replace the coins of the chainstate, which continues from
the base block of the snapshot while it is only assumed to be valid. That block has to
be a descendant of the tip the chainstate had. The previous coins stay open and are
used to validate the snapshot, so no block is connected twice.

## Background validation

`node::HistoricalReplayVerifier` connects the blocks before the snapshot to the previous
coins of the chainstate, on its own thread and with `Chainstate::ConnectBlock()`. It
selects no chain, and `BlockChecked` is the only ValidationInterface callback it sends.

- Blocks for the tip are downloaded with priority over the blocks the verifier needs.
- The chainstate gets most of the cache until it leaves IBD. After that most of it goes
  to the verifier (see `MaybeRebalanceCaches()`).
- A prune lock keeps the blocks the verifier still needs. It is taken when the snapshot
  is loaded, and the verifier narrows it whenever it writes its coins to disk.
- Indexes need blocks in order, so they follow what the verifier has written to disk
  (see `ChainstateManager::ValidatedTip()`) until the snapshot is validated.

Validation does not start the verifier. A program that uses validation without it, like
a libbitcoinkernel application, keeps working on the snapshot and leaves it unvalidated.

Once the verifier has connected the base block of the snapshot, it hashes its UTXO set
without holding `cs_main` and compares the hash with the value in `m_assumeutxo_data`
(see `HistoricalReplayVerifier::Validate()`). If it matches, the chainstate is fully
validated from then on, without a restart.

If the hash does not match, or if a block before the snapshot is invalid, the snapshot
is invalid and the node stops with a fatal error (see `HandleInvalidSnapshot()`).

## Data on disk

While a snapshot is not validated, the datadir has two coins databases:

- `chainstate_snapshot` has the coins of the chainstate.
- `chainstate` has the coins of the verifier.

`chainstate_snapshot` also has a file `base_blockhash` with the serialized `uint256` of
the base block of the snapshot, which startup needs to continue from the snapshot. The
result of the validation is recorded there with an empty file, `snapshot_validated` or
`snapshot_invalid`.

If the node is shut down before the snapshot is validated, both databases are detected
during the next startup and the validation resumes. After the validation, the next
startup acts on its result (see `LoadChainstate()`):

- A validated `chainstate_snapshot` replaces `chainstate`. It is then indistinguishable
  from coins that were built by the traditional IBD process, apart from the
  `base_blockhash` file that stays in it.
- An invalid `chainstate_snapshot` is renamed to `chainstate_snapshot_INVALID`, and the
  node continues from `chainstate`.
