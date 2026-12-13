# Americoin

A standalone chain selected with `-chain=americoin`.

**Experimental only:** This prototype has not been audited and its easy
proof-of-work makes it vulnerable to chain reorganizations and double-spends.
Do not use it to hold value. There are no known merchants or exchanges accepting
these coins.

| Setting | Value |
|---|---|
| P2P port | 17776 |
| RPC port | 17775 |
| Onion port | 17777 |
| Magic bytes | `a76dc176` |
| Address HRP | `amc` |
| Block time / retarget | 60s / daily |
| Initial difficulty | ~16 bits (CPU-mineable) |

## Mining

```
build/bin/bitcoind -chain=americoin -daemon
build/bin/bitcoin-cli -chain=americoin createwallet miner
ADDR=$(build/bin/bitcoin-cli -chain=americoin getnewaddress)
build/bin/bitcoin-cli -chain=americoin generatetoaddress 101 "$ADDR" 100000000
build/bin/bitcoin-cli -chain=americoin getbalances
```

The last argument (`maxtries`) must be raised: the default of 1,000,000 hashes
is shared across all requested blocks. If the returned list contains fewer
blocks than requested, repeat the command for the remainder. Newly mined
rewards require 100 confirmations before they can be spent.

An address alone cannot recover a wallet: retain and back up the wallet and
never share its private keys. Deleting the node's data directory deletes its
local blockchain and wallet. Independently mined nodes are not automatically
the same chain: connect them with `-addnode=<ip>:17776` before mining. There
are no seeds. Keep RPC access private.
