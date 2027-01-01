Pruning
-------

- Pruned nodes now retain the blocks an index needs to resume from its last
  saved position after the node process exits unexpectedly. Previously,
  pruning could delete those blocks and prevent the node from restarting
  with the index enabled.
  Positive `pruneblockchain` requests now flush chainstate before selecting
  files when indexes are enabled. (#37196)
