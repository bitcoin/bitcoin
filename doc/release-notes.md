v32.2 Release Notes
===================

Bitcoin Core version 32.2 is now available from:

  <https://bitcoincore.org/bin/bitcoin-core-32.2/>

This release includes various bug fixes and performance
improvements, as well as updated translations.

Please report bugs using the issue tracker at GitHub:

  <https://github.com/bitcoin/bitcoin/issues>

To receive security and update notifications, please subscribe to:

  <https://bitcoincore.org/en/list/announcements/join/>


How to Upgrade
==============

If you are running an older version, shut it down. Wait until it has completely
shut down (which might take a few minutes in some cases), then run the
installer (on Windows) or just copy over `/Applications/Bitcoin-Qt` (on macOS)
or `bin/` and `libexec/` (on Linux).

Upgrading directly from a version of Bitcoin Core that has reached its EOL is
possible, but it might take some time if the data directory needs to be migrated. Old
wallet versions of Bitcoin Core are generally supported.

Compatibility
==============

Bitcoin Core is supported and tested on the following operating systems or newer:
Linux Kernel 3.17, macOS 14, and Windows 10 (version 1903). Bitcoin
Core should also work on most other Unix-like systems but is not as
frequently tested on them. It is not recommended to use Bitcoin Core on
unsupported systems.

Notable changes
===============

### Wallet

- As of the introduction of PSBTv2 support in 32.1, Bitcoin Core is no longer
  compatible with external signer software that does not support PSBTv2. This does
  not mean users need to have hardware wallets that support PSBTv2, only that
  users that start bitcoind with an external signer set via `-signer=<cmd>`, will
  need to be using an external signing tool, like HWI, which supports PSBTv2. For
  users of HWI, this means a minimum version of 2.1.0 (released in 2022) is
  required. (https://github.com/bitcoin-core/HWI/releases/tag/2.1.0) (#36539)

### Net

- #36716 net: only use the select error set while connecting
- #36800 net: parse NAT-PMP result code as 16-bit BE in PCP fallback
- #36818 seeds: drop 21.ninja as a makeseeds source
- #36894 net_processing: set fDisconnect instead of calling DisconnectNode
- #36997 seeds: add fish.foo as a makeseeds source
- #37098 chainparams: Replace achownodes.xyz with achownodes.org

### Indexes

- #36948 indexes: Save progress on early flushes

### Mempool

- #36895 Keep witness stacks in serialized form in CScriptWitness

### RPC

- #37020 rpc: fix getmempoolfeeratediagram result description

### Gui

- #36539 gui: Use PSBT v0

### Guix

- #36615 guix: add --no-same-owner to codesign.sh TAR_OPTIONS
- #36709 guix: compute --build triplet when lowering, not at load time

### Build

- #35765 depends: keep local source archives in WORK_PATH
- #36889 cmake: Switch include_directories -> target_include_directories
- #36927 build: remove *dev* errors from dev-mode
- #37008 cmake: Always disable install_name_tool search in macOS cross-builds
- #37103 depends, qt: Add missing <stdlib.h> for getenv
- #37256 build: Drop LSArchitecturePriority from Apple plist

### Test

- #36405 test: look for the wtxid in p2p_blocksonly
- #36406 test: make p2p_orphan_handling's never-requested checks able to fail
- #36447 test: Misc fixes for pending validation events races
- #36467 test: Set socket timeout in interface_http.py
- #36617 test: Fix intermittent issue in p2p_orphan_handling.py
- #36982 test: handle mainnet logs in combine_logs.py
- #37010 test: fix no-immediate-response check in p2p_orphan_handling.py
- #37011 test: fix input check of bumped tx in wallet_spend_unconfirmed.py
- #37051 test: fix block file integrity check in feature_blocksxor.py
- #37047 fuzz: unpoison argc/argv in LLVMFuzzerInitialize under MSan
- #37110 test: fix ineffective checks in rpc_psbt.py
- #37172 test: fix unloaded wallet check in -getinfo test
- #37228 test: Bump UV_HTTP_RETRIES 3 -> 5

### Doc

- #36957 doc: add 389 (multipath) and 394 (rawtr) to bips.md
- #37000 docs: update asmap-data URL with new github org

### CI

- #35774 ci: test cross-built macos arm64 binaries
- #36701 ci: Disable tests on ARM32 in GHA yaml
- #37178 ci: macOS and Windows cross-test follow-ups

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
- David Gumberg
- Eugene Siegel
- Fabian Jahr
- fametrano
- fanquake
- Hennadii Stepanov
- jeanpablo
- Jorge Espada
- jurraca
- LakshyaBagani
- Lőrinc
- maflcko
- marcofleon
- naturalflavo
- nervana21
- Pieter Wuille
- Rahad Bhuiya
- Ryan Ofsky
- Sebastian Falbesoner
- Sjors Provoost
- Vasil Dimov
- Will Clark

As well as to everyone that helped with translations on
[Transifex](https://explore.transifex.com/bitcoin/bitcoin/).
