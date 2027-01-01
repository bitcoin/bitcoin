# PQSB locks in the wallet

The wallet can receive to and spend from PQSB-segwit locks, as described in
[Practical Quantum Safe Bitcoin](https://github.com/EspressoSystems/PQSB/blob/main/Paper/introspection-pqsb.pdf).
A lock is a P2WSH output that is spent with a hash-based one-time signature,
built from opcodes that exist today. Nothing about its secrets is on the chain
until it is spent. Once the spend is broadcast, a forger who can break ECDSA
has to find another transaction that fits the revealed secrets before the
spend confirms.

This feature and the underlying scheme are considered experimental.

## Usage

```sh
bitcoin-cli createpqsbaddress
bitcoin-cli listunspent 1 9999999 '["<lock address>"]'
bitcoin-cli spendpqsb '[{"txid": "<txid>", "vout": <n>}]' '["<address>"]'
```

`createpqsbaddress` returns the address of a new lock. `listunspent` shows a
confirmed payment to it. `spendpqsb` spends payments to locks, each with a
transaction of its own, because a transaction can spend one lock only. One
recipient is given without an amount and receives what is left after the fee.

Locks need a wallet with private keys and are only available through RPCs.

## Levels

The level of a lock is set with its address, for example
`createpqsbaddress "" 88`. The default is 80.

| Level | Expected nonces | Work to forge, in mined blocks |
|-------|-----------------|--------------------------------|
| 80    | 2^27.5          | 4                              |
| 88    | 2^35.5          | 1,000                          |
| 96    | 2^43.5          | 255,000                        |

Signing searches for a nonce that fits the lock. On a current multi-core CPU
that takes seconds at level 80, minutes at level 88 and hours to days at level
96. The work to forge is the estimate of the paper. Test chains also allow the
levels 56, 64 and 72.

## One signature per lock

The key of a lock should sign one transaction. A second signature makes a
forgery of either much easier.

- Use an address for one payment only. An output of a lock whose key has signed
  has `"reused": true` in `listunspent`.
- Only `spendpqsb` with the option `allow_key_reuse` spends such an output, and
  only once every transaction that the key has signed has 6 confirmations or
  cannot confirm. That is a way out for a payment that would be lost otherwise,
  with less protection than the level of the lock.
- The balance counts the output of a lock, but coin selection never takes it.
  Besides `spendpqsb`, the RPCs `send`, `sendall` and `walletprocesspsbt` sign
  for one that is named as an input.
- A spend cannot be replaced, and `bumpfee` refuses it. Its fee can only be
  raised by spending one of its outputs, so set `fee_rate` with care. A spend
  with one output has about 1,180 vB.
- All inputs of a spend have to be confirmed.

## Signing

A search runs in the call that started it, which returns when the search ends.
`getpqsbinfo` lists the running searches with their level and the nonces tried
so far. `abortpqsb` stops them, as does locking the wallet. A client that stops
waiting does not stop a search, so run `bitcoin-cli` with `-rpcclienttimeout=0`
at higher levels.

A signed transaction that the wallet does not have yet, for example one from a
PSBT, is listed as `signed` in `getpqsbinfo`. Until the wallet has it, its
inputs stay locked and the key signs nothing else. It cannot confirm once a
confirmed transaction spends one of its inputs. `spendpqsb` with the option
`allow_key_reuse` then spends the output of the lock.

The nonce is the locktime and the sequence number of the input. The security
proof of the paper only covers a nonce in an output, which the option
`nonce_output` of `spendpqsb` adds.

In a PSBT the lock signs first, because the search sets the locktime, and only
if the wallet can sign all other inputs.

## Backups

The secrets of a lock derive from the HD key of the wallet and from a random
secret that only the wallet file has.

- A copy of the wallet file from after the first lock can spend all locks. The
  descriptors of the wallet cannot.
- A restored copy finds the payments to the 20 locks of a level that follow
  those it handed out or found paid. `createpqsbaddress` rescans for them, and
  hands out again the locks that were handed out after the copy and not paid.
- A copy from before a signature can sign for that lock again if the signed
  transaction was not broadcast.
- Encrypting a wallet keeps the secret. Copies from before have it unencrypted.
