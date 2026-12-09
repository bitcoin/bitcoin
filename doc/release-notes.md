# Dash Core version v24.0.6

This is a new patch version release. It stops a masternode from casting extra
governance votes once `v24` is active, fixes several denial-of-service issues
in the InstantSend, CoinJoin, governance, DKG and peer connection code,
tightens two ChainLock checks in block validation, and fixes a node abort and
two crashes in the GUI.

Like v24.0.0 to v24.0.5, this release carries the `v24` network upgrade (hard
fork), which is **mandatory** for all nodes: every node must run v24.0.0 or
later before the hard fork activates. Upgrading to v24.0.6 is strongly
recommended for all nodes. Masternodes, miners and nodes that follow
governance should upgrade before `v24` activates (see "Governance" below). The
upgrade itself and everything else introduced in v24 are described in the
[v24.0.0 release notes](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-24.0.0.md),
the fixes for `v24` activation in the
[v24.0.1 release notes](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-24.0.1.md),
the memory leak fix in the
[v24.0.2 release notes](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-24.0.2.md),
further fixes in the
[v24.0.3 release notes](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-24.0.3.md),
and the changes to InstantSend locks in a full mempool in the
[v24.0.5 release notes](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-24.0.5.md).

Please report bugs using the issue tracker at GitHub:

  <https://github.com/dashpay/dash/issues>

# Upgrading and downgrading

## How to Upgrade

If you are running an older version, shut it down. Wait until it has completely
shut down (which might take a few minutes for older versions), then run the
installer (on Windows) or just copy over /Applications/Dash-Qt (on Mac) or
dashd/dash-qt (on Linux).

Upgrading from v24.0.5 needs no further steps. Upgrading from v24.0.0,
v24.0.1, v24.0.2 or v24.0.3 needs none either, with one exception: a
masternode that sets `-maxmempool` below 500 refuses to start since v24.0.5.
Remove the setting or raise it to at least 500 before upgrading. If you are
upgrading from v23.1.x or older, read "How to Upgrade" in the
[v24.0.0 release notes](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-24.0.0.md)
first: the first start migrates the address, spent and timestamp indexes, and
some settings changed.

## Downgrade warning

### Downgrade to v24.0.0, v24.0.1, v24.0.2, v24.0.3 or v24.0.5

Downgrading to v24.0.0, v24.0.1, v24.0.2, v24.0.3 or v24.0.5 is possible and
needs no special steps.

### Downgrade to a version < v24.0.0

There is no supported downgrade after `v24` activation, and downgrading before
activation has caveats. See "Downgrade warning" in the
[v24.0.0 release notes](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-24.0.0.md).

# Release Notes

## Governance

- A masternode can no longer vote with anything but its own collateral. Once
  `v24` is active, a masternode can register Tor, I2P and domain addresses.
  Such an address could be passed off as a collateral outpoint of that
  masternode, which let it cast one more governance vote for each such
  address and sign superblock triggers under that outpoint. Votes and
  triggers are now accepted only for the outpoint that is the masternode's
  collateral.
- v24.0.0 to v24.0.5 still accept and relay such votes once `v24` is active,
  and they count them. Masternodes, miners and nodes that follow governance
  should therefore run v24.0.6 before `v24` activates. A v24.0.6 node ignores
  these votes when an older node relays them and does not penalize that node.
- The limit on how many superblock triggers a masternode may create now also
  applies while a node is still syncing governance data.
- A superblock trigger for an invalid height, or for a height more than two
  superblock cycles ahead, is rejected on every network. A trigger that has
  expired is no longer stored.
- Syncing governance data at startup now takes at most five minutes. A node
  that has not received everything by then finishes the sync and keeps
  requesting the remaining votes afterwards, as it already did when a sync
  stalled.

## ChainLocks

- A block's coinbase names the best ChainLock its miner knew. A node that knows
  a ChainLock for the same height skips verifying that signature again; it now
  does so only if its own ChainLock is for the same block, not merely for the
  same height.
- A node skips checking the payments of a superblock that a ChainLock covers.
  It now skips them only for the blocks on the ChainLocked chain, no longer for
  every block at or below the ChainLocked height.
- Both changes make a node check what a node without that ChainLock already
  checks. No valid block is rejected.

## Denial-of-service fixes

These issues do not affect consensus rules or put funds at risk, but each one
could be used to disturb a node or a quorum.

- InstantSend locks waiting for signature verification are now limited to
  16 MiB in total. The limit was 1024 locks before, and a lock for a
  transaction with very many inputs is large, so a peer could make a node hold
  close to 2 GB of unverified locks.
- A CoinJoin collateral must now have exactly one input and one output, which
  is what every wallet creates. A masternode looked up every input of a
  collateral it was sent, so a peer could stall it with a collateral that had
  tens of thousands of inputs.
- A member of a DKG that sent no contribution can no longer get other members
  excluded from the quorum by complaining about them. One such member could
  make a DKG fail.
- An active masternode briefly protects new inbound connections from eviction
  so that another masternode has time to authenticate. That protection is now
  limited to 2 connections per network group and 16 in total, and to at most a
  quarter of the inbound slots. Without a limit, a flood of idle connections
  could leave a full masternode unable to accept connections from its quorum
  peers. A masternode also closes an evicted connection at once, so a burst of
  new connections no longer evicts more peers than it replaces.

## Masternode list database

- Fixed a node aborting with `EvoDB list diff mismatch` when it connects a
  block for the second time, for example after `invalidateblock`. After a
  restart such a node aborted again on every start. (#8362)

## GUI

- Fixed a crash on shutdown while blocks are still being connected. (#8369)
- Fixed a crash in the transaction list when a transaction with many wallet
  outputs arrives while the wallet is syncing. (#8311)
- On macOS, context menus in the Light and Dark themes no longer show light
  pixels outside their rounded corners. (#8239)

## Startup

- A node that synced from an empty data directory no longer scans every stored
  masternode list on its first restart. Near the chain tip that scan took
  minutes. `-forceevodbrepair` still runs it. (#8316)

# v24.0.6 Change log

See detailed [set of changes][set-of-changes].

# Credits

Thanks to everyone who directly contributed to this release:

- Dmitriy Korniychuk
- Konstantin Akimov
- PastaPastaPasta

As well as everyone that submitted issues and reviewed pull requests.

# Older releases

These releases are considered obsolete. Old release notes can be found here:

- [v24.0.5](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-24.0.5.md) released Dec/3/2026
- [v24.0.3](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-24.0.3.md) released Nov/23/2026
- [v24.0.2](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-24.0.2.md) released Nov/14/2026
- [v24.0.1](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-24.0.1.md) released Nov/13/2026
- [v24.0.0](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-24.0.0.md) released Nov/5/2026
- [v23.1.10](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-23.1.10.md) released Nov/2/2026
- [v23.1.9](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-23.1.9.md) released Oct/29/2026
- [v23.1.8](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-23.1.8.md) released Jul/29/2026
- [v23.1.7](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-23.1.7.md) released Jun/30/2026
- [v23.1.5](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-23.1.5.md) released Jun/19/2026
- [v23.1.4](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-23.1.4.md) released Jun/18/2026
- [v23.1.3](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-23.1.3.md) released May/28/2026
- [v23.1.2](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-23.1.2.md) released Mar/12/2026
- [v23.1.0](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-23.1.0.md) released Feb/15/2026
- [v23.0.2](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-23.0.2.md) released Dec/4/2025
- [v23.0.0](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-23.0.0.md) released Nov/10/2025
- [v22.1.3](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-22.1.3.md) released Jul/15/2025
- [v22.1.2](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-22.1.2.md) released Apr/15/2025
- [v22.1.1](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-22.1.1.md) released Feb/17/2025
- [v22.1.0](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-22.1.0.md) released Feb/10/2025
- [v22.0.0](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-22.0.0.md) released Dec/12/2024
- [v21.1.1](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-21.1.1.md) released Oct/22/2024
- [v21.1.0](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-21.1.0.md) released Aug/8/2024
- [v21.0.2](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-21.0.2.md) released Aug/1/2024
- [v21.0.0](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-21.0.0.md) released Jul/25/2024
- [v20.1.1](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-20.1.1.md) released April/3/2024
- [v20.1.0](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-20.1.0.md) released March/5/2024
- [v20.0.4](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-20.0.4.md) released Jan/13/2024
- [v20.0.3](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-20.0.3.md) released December/26/2023
- [v20.0.2](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-20.0.2.md) released December/06/2023
- [v20.0.1](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-20.0.1.md) released November/18/2023
- [v20.0.0](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-20.0.0.md) released November/15/2023
- [v19.3.0](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-19.3.0.md) released July/31/2023
- [v19.2.0](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-19.2.0.md) released June/19/2023
- [v19.1.0](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-19.1.0.md) released May/22/2023
- [v19.0.0](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-19.0.0.md) released Apr/14/2023
- [v18.2.2](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-18.2.2.md) released Mar/21/2023
- [v18.2.1](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-18.2.1.md) released Jan/17/2023
- [v18.2.0](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-18.2.0.md) released Jan/01/2023
- [v18.1.1](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-18.1.1.md) released January/08/2023
- [v18.1.0](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-18.1.0.md) released October/09/2022
- [v18.0.2](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-18.0.2.md) released October/09/2022
- [v18.0.1](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-18.0.1.md) released August/17/2022
- [v0.17.0.3](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-0.17.0.3.md) released June/07/2021
- [v0.17.0.2](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-0.17.0.2.md) released May/19/2021
- [v0.16.1.1](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-0.16.1.1.md) released November/17/2020
- [v0.16.1.0](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-0.16.1.0.md) released November/14/2020
- [v0.16.0.1](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-0.16.0.1.md) released September/30/2020
- [v0.15.0.0](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-0.15.0.md) released February/18/2020
- [v0.14.0.5](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-0.14.0.5.md) released December/08/2019
- [v0.14.0.4](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-0.14.0.4.md) released November/22/2019
- [v0.14.0.3](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-0.14.0.3.md) released August/15/2019
- [v0.14.0.2](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-0.14.0.2.md) released July/4/2019
- [v0.14.0.1](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-0.14.0.1.md) released May/31/2019
- [v0.14.0](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-0.14.0.md) released May/22/2019
- [v0.13.3](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-0.13.3.md) released Apr/04/2019
- [v0.13.2](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-0.13.2.md) released Mar/15/2019
- [v0.13.1](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-0.13.1.md) released Feb/9/2019
- [v0.13.0](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-0.13.0.md) released Jan/14/2019
- [v0.12.3.4](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-0.12.3.4.md) released Dec/14/2018
- [v0.12.3.3](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-0.12.3.3.md) released Sep/19/2018
- [v0.12.3.2](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-0.12.3.2.md) released Jul/09/2018
- [v0.12.3.1](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-0.12.3.1.md) released Jul/03/2018
- [v0.12.2.3](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-0.12.2.3.md) released Jan/12/2018
- [v0.12.2.2](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-0.12.2.2.md) released Dec/17/2017
- [v0.12.2](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-0.12.2.md) released Nov/08/2017
- [v0.12.0](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-0.12.0.md) released Aug/15/2015
- [v0.11.2](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-0.11.2.md) released Mar/04/2015
- [v0.11.1](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-0.11.1.md) released Feb/10/2015
- [v0.11.0](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-0.11.0.md) released Jan/15/2015
- [v0.10.x](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-0.10.0.md) released Sep/25/2014
- [v0.9.x](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-0.9.0.md) released Mar/13/2014

[set-of-changes]: https://github.com/dashpay/dash/compare/v24.0.5...dashpay:v24.0.6
