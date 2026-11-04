Database errors
---------------

- Once the chainstates pass verification, a LevelDB read error or an undecodable
  value during a point lookup now aborts the node. For optional indexes this
  applies after each index finishes initializing. The error message identifies
  the database. Previously, some failures could be mistaken for a missing entry
  or returned as an RPC or REST error while the node kept running. For
  `libbitcoinkernel` users, a point-read failure can abort the host process
  during block activation, even before chainstate manager creation returns. (#34132)

- During chainstate loading and verification, an undecodable value now fails
  initialization. A failure reading the chainstate or block index still allows
  `bitcoind` to suggest reindexing and the GUI to offer a rebuild. A rebuild can
  now reopen the database in the same process after a failed obfuscation key
  read. (#34132)
