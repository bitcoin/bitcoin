v31.4 Release Notes
===================

Bitcoin Core version 31.4 is now available from:

  <https://bitcoincore.org/bin/bitcoin-core-31.4/>

This release includes various bug fixes and performance
improvements, as well as updated translations.

Please report bugs using the issue tracker at GitHub:

  <https://github.com/bitcoin/bitcoin/issues>

To receive security and update notifications, please subscribe to:

  <https://bitcoincore.org/en/list/announcements/join/>

How to Upgrade
==============

If you are running an older version, shut it down. Wait until it has completely
shut down (which might take a few minutes in some cases), then run the installer
(on Windows) or just copy over `/Applications/Bitcoin-Qt` (on macOS) or
`bin/` and `libexec/` (on Linux).

Upgrading directly from a version of Bitcoin Core that has reached its EOL is
possible, but it might take some time if the data directory needs to be
migrated. Old wallet versions of Bitcoin Core are generally supported.

Compatibility
==============

Bitcoin Core is supported and tested on the following operating systems or
newer: Linux Kernel 3.17, macOS 14, and Windows 10 (version 1903). Bitcoin Core
should also work on most other Unix-like systems but is not as frequently tested
on them. It is not recommended to use Bitcoin Core on unsupported systems.

Notable changes
===============

### Net

- #36716 net: only monitor select exceptions while connecting
- #36818 seeds: drop 21.ninja as a makeseeds source
- #36894 net_processing: set fDisconnect instead of calling DisconnectNode
- #36997 seeds: add fish.foo as a makeseeds source
- #37098 chainparams: Replace achownodes.xyz with achownodes.org

### Build

- #35765 depends: keep local source archives in WORK_PATH
- #36889 cmake: Switch include_directories -> target_include_directories
- #36927 build: remove dev errors from dev-mode
- #37256 build: Drop LSArchitecturePriority from Apple plist

### Test

- #37010 test: fix no-immediate-response check in p2p_orphan_handling.py
- #37011 test: fix input check of bumped tx in wallet_spend_unconfirmed.py
- #37172 test: fix unloaded wallet check in -getinfo test

### CI

- #36701 ci: Disable tests on ARM32 in GHA yaml

### Doc

- #36957 doc: add 389 (multipath) and 394 (rawtr) to bips.md
- #37000 docs: update asmap-data URL with new github org

### Misc

- #36869 refactor, memusage: Make fields of STL helper structs public
- #37007 refactor: Add missing explicit instantiations of function templates
- #37277 tracing: report ConnectBlock benchmark time in milliseconds

Credits
=======

Thanks to everyone who directly contributed to this release:

- 0xB10C
- Antoine Poinsot
- Ava Chow
- Cory Fields
- Eugene Siegel
- fanquake
- Hennadii Stepanov
- jeanpablo
- jurraca
- Lőrinc
- MarcoFalke
- naturalflavo
- Ryan Ofsky
- Sebastian Falbesoner
- Sjors Provoost
- Vasil Dimov
- Will Clark

As well as to everyone that helped with translations on
[Transifex](https://explore.transifex.com/bitcoin/bitcoin/).
