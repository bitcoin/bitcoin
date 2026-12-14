P2P and network changes
-----------------------

- `-asmap` now treats values such as `2026-09-asmap.dat` and `2` as filenames.
  Use `-asmap` or `-asmap=1` for the embedded map and `-asmap=./1` for a file
  named `1`. (#37004)

- Nodes using ASMap now group mapped autonomous systems separately from
  unmapped IPv6 prefixes. They recalculate peer buckets once when upgrading
  or downgrading across this change. Bucket collisions can cause some cached
  peer addresses to be dropped. (#37004)

Updated RPCs
------------

- `exportasmap` now fails if the destination already exists. To reuse a path,
  move or remove the previous file before calling the RPC. A failed write
  can leave a partial file at the destination. (#37004)
