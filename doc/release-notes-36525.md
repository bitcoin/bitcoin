Mining IPC
----------

- The Mining IPC interface has a new `Block` interface: a handle to a block
  held by the node. `BlockTemplate.block()`, `BlockTemplate.submitSolution()`
  and `Mining.submitBlock()` return one, the latter two also when the block is
  rejected. `submitSolution()` no longer modifies its template.

  This is a breaking change for IPC clients. The old methods return an error:

  - `BlockTemplate.getBlockHeader()` is replaced by `BlockTemplate.block().header()`
  - `BlockTemplate.getBlock()` is replaced by `BlockTemplate.block().data()`
  - `BlockTemplate.getCoinbaseMerklePath()` is replaced by
    `BlockTemplate.block().coinbaseMerklePath()`
  - `BlockTemplate.submitSolution()` returns a `Block` as `result` and reports
    acceptance in a new `accepted` field
  - `Mining.submitBlock()` returns a `Block` as `result` and reports acceptance
    in a new `accepted` field

  A `Block` handle keeps its block in memory on the node until the client
  destroys it or disconnects. A handle returned by `submitBlock()` holds its
  own copy of the block's transactions, so clients should destroy handles they
  no longer need. (#36525)
