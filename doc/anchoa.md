# ANCHOA anchors

An **ANCHOA anchor** is a bare legacy output whose script publishes 256 public items
in three forms (`a_j`, `j·a_j mod m`, `a_j² mod m`), adds 20 of them three times over
through `OP_IF` ladders, and verifies

```
ACC_r = r     ACC_s = s     ACC_z = z     r + s + z = DELTA + 30·m
```

against four `CScriptNum` pushes in the scriptSig `(wid, r, s, z)`. Spending needs
**no signature**: no `OP_CHECKSIG*`, no `OP_HASH160/256`, no `OP_SHA*`/`OP_RIPEMD160`,
no `OP_MUL/DIV/MOD/AND/OR/XOR/SHIFT/CAT`.

## Numbers (measured, reference seed)

| | |
|---|---|
| script size | 3666–3673 bytes of `MAX_SCRIPT_SIZE` 10 000 |
| opcodes | 199 of 201 (`MAX_OPS_PER_SCRIPT`) |
| sigops | 0 |
| peak stack | 17 of 1000 |
| pushes | 71 (1 meta + 6 table chunks + 60 ladder/index + 4 scalars) |
| scriptSig | 16 bytes, push-only |
| spending tx | 290 bytes, 0 sigops, no signature |
| funding tx | 14 796 bytes / 59 184 weight units, 4 anchors + annex |
| VM | `EVAL_TRUE`, exactly one stack item (`CLEANSTACK`) |
| Core 27.1 | funding block 587, spending block 621, `testmempoolaccept` allowed |

## Parameters

```
m = 35 791 291 = 1 + 2·3²·5·17·149·157      DELTA = n_secp256k1 mod m = 11 958 875
TARGET = DELTA + 30·m = 1 085 697 605      n = 256 items (32 levels × 8 cores 9^k)
k = 20 per wallet                          beacon = "ANCHOA1"
G = 3, ZETA = 22 864 176 (order 3), LAM_M = 14 152 765
```

`m ≤ 2³¹/(3k)` keeps every ladder partial sum inside a 4-byte `CScriptNum`, and
`m − 1` being 157-smooth means no discrete-log or hash assumption carries security.

## Recognition and relay

* `TxoutType::ANCHOA_ANCHOR` (`"anchoa_anchor"`), matched by `MatchAnchoaAnchor()`:
  beacon push, 12-byte constant push (`m ‖ DELTA ‖ TARGET`, 4-byte LE), and the
  `OP_CHECKSEQUENCEVERIFY OP_1` tail.
* `MAX_ANCHOA_ANCHOR_SIZE = 4096`, `MAX_ANCHOA_ANCHORS_PER_TX = 8`; anchor prevouts
  are accepted as standard inputs so funded anchors stay spendable.
* No consensus change; `VerifyScript`'s "exactly one item on the stack" rule is what
  the emitter's `OP_2DROP ×6 + OP_1` tail satisfies.

## BIP68

Anchor spends use `sequence = 32` with the type bit clear (height lock) and tx
version 2, so a spend is final 32 blocks after its funding tx — the same binding the
script's `OP_CHECKSEQUENCEVERIFY 8` requires.

## Pointers

* Full spec: `spec/ANCHOA_ANCHOR.md`; recognition rule: `spec/SOLVER_RECOGNITION.md`.
* Vectors: `pull/vectors/` (scripts, scriptSigs, raw txs, Core-mined block record).
* Reference implementation, desktop (Python/bitcoinlib) and Android (Kotlin) wallets,
  and the CI: the standalone ANCHOA repository (`pull/repo/`).

## Recognition rule (as implemented)

`MatchAnchoaAnchor()` in `src/script/solver.cpp`:

1. last byte is `OP_1` (0x51) — the emitter's "leave true on top";
2. first element is a direct 19-byte push: `ANCHOA1` + `m`, `DELTA`, `TARGET` as
   little-endian 32-bit words, compared against the current protocol constants;
3. walking the remaining opcodes: `OP_CHECKSEQUENCEVERIFY` occurs, and the opcode
   count stays within `MAX_OPS_PER_SCRIPT` (the emitter uses 199 of 201).

`vSolutions` stays empty: an anchor has no pubkey, hash or redeem script.
