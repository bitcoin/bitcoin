P2P and network changes
-----------------------

- Bitcoin Core now occasionally sends BIP324 decoy packets on v2 connections,
  both during the handshake and between messages. Decoys are small and rare, and
  must be ignored by the receiver, as specified in BIP324. Software that does not
  support receiving them may fail to stay connected. (#36376)
