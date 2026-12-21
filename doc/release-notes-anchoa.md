# ANCHOA release note

# Release notes (doc/release-notes-*.md)

- ANCHOA anchors: bare beacon-tagged scripts (~3.7 KB, 199/201 opcodes, 0 sigops,
  signature-free spend) are now classified `anchoa_anchor` by `Solver()` and relayed
  under `MAX_ANCHOA_ANCHOR_SIZE` (4096 bytes) and `MAX_ANCHOA_ANCHORS_PER_TX` (8);
  anchor prevouts are accepted as standard inputs. No consensus change.
