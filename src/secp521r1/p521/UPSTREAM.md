# Upstream Boundary (`bitcoin-core/secp256k1`)

- **Upstream repository:** `https://github.com/bitcoin-core/secp256k1`
- **Base commit:** `813a75ea98aa5fde3956951114bdab0000e7d66d` (`v0.8.0-144-g813a75e`)
- **Upstream files modified:** none under `src/` or `include/` (outside `p521/`, only `.github/workflows/ci.yml`, `.github/workflows/p521-bench.yml`, `.github/actions/run-in-docker-action/action.yml`, `.github/scripts/gcp-runner-startup.sh`, `README.md`, and `SECURITY.md` are modified or added for libsecp521r1 CI and governance notices).

Run `python3 p521/tools/check_upstream_sync.py` after any upstream rebase or cherry-pick to detect which upstream blobs changed relative to the ledger below.

## Reused Directly from `../src` (Unmodified)

`p521/src` includes these 13 upstream headers directly or transitively via `-I../src`
(plus `src/scratch.h` transitively from `src/scratch_impl.h`, shadowed via the shared
`SECP256K1_SCRATCH_H` include guard by `p521/src/scratch.h` below — 14 total in the
include graph verified by `check_upstream_sync.py`):

| Upstream path | `813a75e` git blob SHA-1 |
|---|---|
| `src/assumptions.h` | `c87c74c9cf29e0708b29fd649cf1f818e436b625` |
| `src/checkmem.h` | `88c65c8ebf7d3cdf8dd62a9bee5802de47829a49` |
| `src/hsort.h` | `d54995caadf0c46db79922313f999b316817b4b0` |
| `src/hsort_impl.h` | `1c674ff1c432735d1f80adcdbad4b692e72b795b` |
| `src/int128.h` | `5355fbfae0fcca1634f184a7cbf3fcdcb0798ab3` |
| `src/int128_impl.h` | `cfc573408a08d60395a28305282c681cd5fb9c15` |
| `src/int128_native.h` | `7c97aafc7491b92b889bbd24eb7a1783a9def296` |
| `src/int128_native_impl.h` | `7f02e1590bbea0c446c57ad11162ebaf7c55ce72` |
| `src/int128_struct.h` | `6156f82cc2d17099f00a367e82c57eaf7b16b960` |
| `src/int128_struct_impl.h` | `962a71d13bc3a15016ce83cf7f1e800ec8d00803` |
| `src/scratch_impl.h` | `053de648d55636e9dd431f92b43846b2ca31032c` |
| `src/util.h` | `3a8797debe09271ebc3a9519e16d6a8fba2d48c3` |
| `src/util_local_visibility.h` | `8912a64d1da75c04c831c27170de3161cf5d373b` |

## Curve-Parameterized / Adapted Files in `p521/src`

These files are adapted from upstream `813a75e` for NIST P-521 (`secp521r1`, $p = 2^{521} - 1$, $a = -3$, Roasbeef `libp521/v4` 66-byte packed `(x, y-parity)` encoding):

| `p521/src` path | Upstream counterpart | `813a75e` git blob SHA-1 |
|---|---|---|
| `p521_impl.h`, `secp521r1.c` | `src/secp256k1.c` | `bdad19ec8a70af3e18284e48baf0bcf21984b6c4` |
| `p521_impl.h` (selftest) | `src/selftest.h` | `bcbbba4f71564c4393be9393e2863a825b6166da` |
| `sha512.h`, `shake256.h` | `src/hash.h` | `348e05efaabf3955b595b9b5dea54fb5c0faf8c8` |
| `sha512_impl.h`, `shake256_impl.h` | `src/hash_impl.h` | `0ec843bba566cd1a0e64da2da0c5a71c7f935dab` |
| `field.h` | `src/field.h` | `46069e0bf616c62cb57f191d9b7c0e5c6d5c489e` |
| `field_impl.h`, `field_9x58*.h`, `field_21x25*.h` | `src/field_impl.h` | `bb957d39a1665960f95212447bebf57631a59e3a` |
| `scalar.h` | `src/scalar.h` | `2a5842b4e0734b6102f43b3cf8716da6c9a3d6ee` |
| `scalar_impl.h` | `src/scalar_impl.h` | `39a491c5b58532609f7dc4867ce96b7aec577f10` |
| `scalar_low.h` | `src/scalar_low.h` | `2711eb932dc6d51bd518bf4a55690f439b823de5` |
| `scalar_low_impl.h` | `src/scalar_low_impl.h` | `164cda447be13659b99c801e99cb622e249af0a4` |
| `modinv64.h` | `src/modinv64.h` | `f4208e6c239dfda2303ebd7ddea549689909f8c8` |
| `modinv64_impl.h` | `src/modinv64_impl.h` | `d3251770f0e9c946e91bba777992ebefad208e47` |
| `modinv32.h` | `src/modinv32.h` | `846c642f8c9c34db22c0919e1157e7a9d368b300` |
| `modinv32_impl.h` | `src/modinv32_impl.h` | `33216f8ec7ff528c9af2ba808b7fe7f013d0b7a0` |
| `group.h` | `src/group.h` | `3c84f0848b690d1f88368f556cbea7edc59f073b` |
| `group_impl.h` | `src/group_impl.h` | `00a475bae1f70ced619b82c3633bada6843c2102` |
| `ecmult.h` | `src/ecmult.h` | `7c369b4655ac0866d9c19fc19b8d194bd66f0715` |
| `ecmult_impl.h` | `src/ecmult_impl.h` | `70e32f16cf97c24428bdaac9fea01fb9453a3636` |
| `ecmult_const.h` | `src/ecmult_const.h` | `c53a8c412d5f017dfbebaf7d39ffd82ac045643c` |
| `ecmult_const_impl.h` | `src/ecmult_const_impl.h` | `f0ca406e8a80c96b6cd60cf7ef3d646d1120fd97` |
| `ecmult_gen.h` | `src/ecmult_gen.h` | `be4817cc86d1ffb43fc7ed254aafbf2f1007e622` |
| `ecmult_gen_impl.h` | `src/ecmult_gen_impl.h` | `1f66ac3b344c0983cffb9cef6f587117bb5c5469` |
| `ecmult_compute_table.h` | `src/ecmult_compute_table.h` | `665f87ff3d5b5ddbd54c2c58ab066b59f125f674` |
| `ecmult_compute_table_impl.h` | `src/ecmult_compute_table_impl.h` | `09b899b40d656dd38b7644e9d64992e16c80448c` |
| `ecmult_gen_compute_table.h` | `src/ecmult_gen_compute_table.h` | `bd41803a87c15d17abc78948b3b4c60f58998b61` |
| `ecmult_gen_compute_table_impl.h` | `src/ecmult_gen_compute_table_impl.h` | `6aa8d840828c287f0130783c5db53564f04e5f82` |
| `precompute_ecmult.c` | `src/precompute_ecmult.c` | `8579c85f22ca94742393f94487a92da411789151` |
| `precompute_ecmult_gen.c` | `src/precompute_ecmult_gen.c` | `a03abdb5480b65942a64e37eb30f313f79b45ccf` |
| `precomputed_ecmult.h` | `src/precomputed_ecmult.h` | `e5a85f684f01b98ee83881a1b920100ac325b698` |
| `precomputed_ecmult_gen.h` | `src/precomputed_ecmult_gen.h` | `00ddce108b66a3edfa875ef0df7f7274b47e2340` |
| `eckey.h` | `src/eckey.h` | `4a723e8e39435b3991e0158d60cfea9cd5bceff8` |
| `eckey_impl.h` | `src/eckey_impl.h` | `cc003529db901bc4c17d21e389f269e48d4ac78d` |
| `ecdsa.h` | `src/ecdsa.h` | `382a9b664d4810d6f794327a1c45772c153c31eb` |
| `ecdsa_impl.h` | `src/ecdsa_impl.h` | `433427c4fa27ba544aa59a121ffb1eb475b453c9` |
| `scratch.h` | `src/scratch.h` | `6164330b39429e45a7a7e766dbdc5cd2990820cc` |
| `modules/ecdh/main_impl.h` | `src/modules/ecdh/main_impl.h` | `f0c5b699c6653a46823117775526544824d18294` |
| `modules/recovery/main_impl.h` | `src/modules/recovery/main_impl.h` | `76a005e01773032bf8db1b30ad4c9773fa75c86c` |
| `modules/extrakeys/main_impl.h` | `src/modules/extrakeys/main_impl.h` | `d624e22d9f3003033a052ca3fde8d5febe11a33c` |
| `modules/schnorrsig/main_impl.h` | `src/modules/schnorrsig/main_impl.h` | `f21728b2bc50e9bd5061b70b3cfad443cb0b1c6c` |
| `modules/musig/main_impl.h` | `src/modules/musig/main_impl.h` | `a1311e419126dce00bfab366d04f07299e55ebc3` |
| `modules/musig/keyagg.h` | `src/modules/musig/keyagg.h` | `30e77aa951d71df475922a2a80e90539730f0d06` |
| `modules/musig/keyagg_impl.h` | `src/modules/musig/keyagg_impl.h` | `8b5c458cbe6daca3591a0dde557eb3a202fd3fec` |
| `modules/musig/session.h` | `src/modules/musig/session.h` | `d6d76bc6c11d4041e5b285990a841e9e03459acd` |
| `modules/musig/session_impl.h` | `src/modules/musig/session_impl.h` | `dffaeef4c272a1f317d657b9888bc0baf65f429d` |
| `modules/ellsq/main_impl.h` | `src/modules/ellswift/main_impl.h` | `8297f11f5593b9f12eb1a67335bf71d684ef0beb` |
| `modules/silentpayments/main_impl.h` | `src/modules/silentpayments/main_impl.h` | `88aaaf6ea83e85ae8fd6b999fca48de741c0dcd7` |
| `tests.c`, `test_verify.c` | `src/tests.c` | `de040637d2364307f0fc9e0e979576d0d397f648` |
| `p521_testrand.h` | `src/testrand_impl.h` | `5d7976f16312ac1ca16d35260d5772d3cd166d50` |
| `tests_exhaustive.c` | `src/tests_exhaustive.c` | `5c0bce184fa674f84c8480fcdfd1954e23d9a756` |
| `ctime_tests.c` | `src/ctime_tests.c` | `c8ead130cbc9e4ee02cc807321653f8ee94f8944` |
