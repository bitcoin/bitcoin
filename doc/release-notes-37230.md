IPC
---

- Added `BlockTemplate.checkSolution()` (`@11` in `mining.capnp`) to
  consensus-validate a candidate coinbase and block header fields against an
  existing `BlockTemplate` using `BlockCheckOptions` without mutating the
  template or submitting the block. Clients connected to older nodes that do
  not implement `checkSolution()` should fall back to `getBlock()` and
  `Mining.checkBlock()` rather than `submitSolution()`. (#37230)
