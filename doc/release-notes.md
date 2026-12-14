# Dash Core version v24.0.7

This is a new patch version release. It fixes a way for the operator of a
single masternode to make nodes disagree on whether a superblock is paid,
which could split the network at a superblock height, and a way for any
peer to stop a masternode's CoinJoin mixing transactions from being relayed.
It also stops a misbehaving peer from getting other peers on the same IP address
disconnected, speeds up block sync for descriptor wallets, and fixes button
colors in the GUI.

Like v24.0.0 to v24.0.6, this release carries the `v24` network upgrade (hard
fork), which is **mandatory** for all nodes. Upgrading to v24.0.7 is strongly
recommended for all nodes. Masternodes, miners and nodes that follow
governance should upgrade before the next superblock (see "Governance"
below). The upgrade itself and everything else introduced in v24 are
described in the
[v24.0.0 release notes](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-24.0.0.md),
the fixes for `v24` activation in the
[v24.0.1 release notes](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-24.0.1.md),
the memory leak fix in the
[v24.0.2 release notes](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-24.0.2.md),
further fixes in the
[v24.0.3 release notes](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-24.0.3.md),
the changes to InstantSend locks in a full mempool in the
[v24.0.5 release notes](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-24.0.5.md),
and the governance, ChainLock and denial-of-service fixes in the
[v24.0.6 release notes](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-24.0.6.md).

Please report bugs using the issue tracker at GitHub:

  <https://github.com/dashpay/dash/issues>

# Upgrading and downgrading

## How to Upgrade

If you are running an older version, shut it down. Wait until it has completely
shut down (which might take a few minutes for older versions), then run the
installer (on Windows) or just copy over /Applications/Dash-Qt (on Mac) or
dashd/dash-qt (on Linux).

Upgrading from v24.0.5 or v24.0.6 needs no further steps. Upgrading from
v24.0.0, v24.0.1, v24.0.2 or v24.0.3 needs none either, with one exception: a
masternode that sets `-maxmempool` below 500 refuses to start since v24.0.5.
Remove the setting or raise it to at least 500 before upgrading. If you are
upgrading from v23.1.x or older, read "How to Upgrade" in the
[v24.0.0 release notes](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-24.0.0.md)
first: the first start migrates the address, spent and timestamp indexes, and
some settings changed.

## Downgrade warning

### Downgrade to v24.0.0, v24.0.1, v24.0.2, v24.0.3, v24.0.5 or v24.0.6

Downgrading to v24.0.0, v24.0.1, v24.0.2, v24.0.3, v24.0.5 or v24.0.6 is
possible and needs no special steps.

### Downgrade to a version < v24.0.0

There is no supported downgrade after `v24` activation, and downgrading before
activation has caveats. See "Downgrade warning" in the
[v24.0.0 release notes](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-24.0.0.md).

# Release Notes

## Governance

A node accepts only a few superblock triggers from each masternode per
superblock cycle. Which triggers it accepted depended on the order in which
they reached it, and a masternode operator can choose that order for each
peer. Nodes could therefore disagree on which trigger is funded, and at the
superblock height each group rejected the blocks of the other.

- A node accepts a superblock trigger regardless of that limit once
  masternodes with enough voting weight to fund a proposal have voted to fund
  the trigger. The limit on how far the trigger's creation time may lie in the
  past or the future still applies.
- A node now keeps every vote that arrives before the object it belongs to.
  It used to keep only the first such vote per object.
- A masternode now votes to fund every trigger with exactly the same data as
  the trigger it supports, not only the first such trigger it saw. Such
  triggers pay the same outputs, so funding any of them gives the same block.
- Triggers that a node does not keep no longer count against the masternode's
  limit, and a node no longer checks their signature or stores them. A peer
  that sends a trigger whose data cannot be read is penalized. A trigger for a
  superblock that is not current yet or no longer, or for a height that cannot
  hold a superblock, is ignored without a penalty, because older versions
  relay such triggers.

Each node that upgrades accepts the funded trigger once it has received
votes for it from enough masternodes. The voting change takes effect as
masternodes upgrade.

## CoinJoin

- A node counts each mixing transaction a masternode signs against that
  masternode's allowance. Resending already-mined mixing transactions could
  use up the allowance, so the node refused the masternode's next real mixing
  transaction. A node now remembers a mined mixing transaction until its
  signature is more than an hour old, ignores mixing transactions signed more
  than an hour away from its own time, and penalizes a peer that resends one
  mined before its tip.

## P2P

- When a peer misbehaves, only that peer is disconnected. Other peers with the
  same IP address, for example inbound peers that connect through the same Tor
  exit node, stay connected. The address is still discouraged as before.
  (#8447)

## Wallet

- A descriptor wallet no longer writes its descriptor to disk for every
  received output when nothing new had to be derived. Block sync of a SQLite
  wallet that receives many payments is faster. (#8367)

## GUI

- Fixed unreadable button labels on the Send screen when the stylesheet files
  have Windows (CRLF) line endings. (#8309)

## Build

- `contrib/guix/guix-attest` no longer forces SHA-256 signatures, so signers
  can use ECDSA keys larger than 256 bits. (#8379)

# v24.0.7 Change log

See detailed [set of changes][set-of-changes].

# Credits

Thanks to everyone who directly contributed to this release:

- Dmitriy Korniychuk
- Konstantin Akimov
- PastaPastaPasta

As well as everyone that submitted issues and reviewed pull requests.

# Older releases

These releases are considered obsolete. Old release notes can be found here:

- [v24.0.6](https://github.com/dashpay/dash/blob/master/doc/release-notes/dash/release-notes-24.0.6.md) released Dec/9/2026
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

[set-of-changes]: https://github.com/dashpay/dash/compare/v24.0.6...dashpay:v24.0.7
