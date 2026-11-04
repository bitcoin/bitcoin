Database errors
---------------

- LevelDB read errors and value deserialization errors during point reads in
  the chainstate, block index, or optional index databases now abort the node
  after logging the database path and the error. Previously, such errors could
  surface as an initialization error during startup, as an RPC or REST error
  while the node kept running, or be mistaken for a missing entry. The GUI no
  longer offers to rebuild the databases when a point read fails during
  startup, including when loading the database's obfuscation key. For
  `libbitcoinkernel` callers, point-read failures during chainstate initialization
  can abort the host process. Missing entries are still reported as not found,
  and errors from LevelDB's open operation are handled as before. (#34132)
