AssumeUTXO
---------

Only the newest AssumeUTXO commitment is retained on each production
network. Older snapshots can no longer be loaded, and existing snapshot
chainstates based on retired commitments cannot be restarted with this release.

When a node connects the committed block during ordinary validation, it
flushes pending changes and hashes the UTXO set. This can take several
minutes. If the hash differs or cannot be computed, the node continues
syncing and displays a GUI/RPC warning until shutdown. Snapshot import
and background verification remain mandatory. (#36543)
