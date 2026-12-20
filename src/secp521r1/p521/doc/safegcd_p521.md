# SafeGCD Iteration Bounds for NIST P-521 (`b = 521`)

This document proves that the fixed constant-time SafeGCD iteration counts in
[`p521/src/curves/secp521r1.h`](../src/curves/secp521r1.h) — and the variable-time
`VERIFY` iteration ceilings — are mathematically sufficient for **every** input
modulo the NIST P-521 field prime $p = 2^{521} - 1$ and group order $n < p$.

All finite computational obligations of the proof (exact rational polygon
inclusions, scalar preconditions $2\alpha > 1$ and $2\alpha^2 \ge 1$, input-domain
enclosure constants $C_{\mathrm{tri}}, C_{\mathrm{sq}}$, exact exponential
inequalities $C \cdot (2^{521} - 1) \cdot \alpha^{1203} < 1$, and header macro
margins) are machine-checked in exact rational arithmetic (zero floating point)
on every CI run by
[`p521/tools/verify_safegcd_bound.py`](../tools/verify_safegcd_bound.py). The
general-$\delta$ algebraic identities and the positive/negative induction in
Theorems 3–5 are proved analytically below.

## 1. Recurrence Implemented in `modinv64` and `modinv32`

Both constant-time inversion paths — `p521_modinv64`
([`p521/src/modinv64_impl.h`](../src/modinv64_impl.h)) and `p521_modinv32`
([`p521/src/modinv32_impl.h`](../src/modinv32_impl.h)) — run Bernstein–Yang
**half-delta `divsteps`** with $\delta_0 = \tfrac{1}{2}$, encoded in C as
$\zeta = -(\delta + \tfrac{1}{2})$ starting at `zeta = -1`:

| Condition | C state update (`zeta`, `f`, `g`) | Equivalent `hddivstep` ($\delta$, `f`, `g`) |
|---|---|---|
| `zeta < 0` and `g` odd ($\delta > 0$, odd $g$) | `(-zeta - 2, g, (g - f) >> 1)` | `(1 - delta, g, (g - f) / 2)` — branch **(d)** |
| `zeta >= 0` and `g` odd ($\delta < 0$, odd $g$) | `(zeta - 1, f, (g + f) >> 1)` | `(1 + delta, f, (g + f) / 2)` — branch **(b)** |
| `g` even | `(zeta - 1, f, g >> 1)` | `(1 + delta, f, g / 2)` — branches **(a)** / **(c)** |

In every call to `p521_modinv64` / `p521_modinv32`, $f_0 \in \{p, n\}$ is odd
with $f_0 \le M = 2^{521} - 1$, and inputs are normalized so $0 \le g_0 \le f_0 \le M$.

Once $g_j = 0$ is reached at any step $j$, every subsequent step takes the
even-$g$ branch $(f, 0) \mapsto (f, 0)$, so $f$ remains invariant and $g_K = 0$
for all $K \ge j$.

`verify_safegcd_bound.py` cross-checks a Python model of the `zeta = -(delta + 1/2)`
recurrence against `hddivstep` on boundary and Fibonacci-like P-521 inputs; the
compiled C `divsteps_59` / `divsteps_30` implementations (including modular limb
shifts and per-step `VERIFY_CHECK` invariants) are exercised directly by
`test_core_verify` (`-DVERIFY`, including high-divstep adversarial vectors:
`1054`/`1057` half-delta, `1138`/`1129` full-delta).

## 2. Invariant Convex-Hull Contraction Proof

Following Bernstein & Yang (2019, *"Fast constant-time gcd computation and
modular inversion"*) and Pieter Wuille's invariant-hull framework
([`sipa/safegcd-bounds`](https://github.com/sipa/safegcd-bounds),
`genproofhd.md`), we lift `hddivstep` to real pairs $(f, g) \in \mathbb{R}^2$ by
allowing **both** the odd and even linear transitions at every step (a strict
over-approximation of integer execution).

Choose the exact rational contraction factor
$$\alpha = \frac{1481}{2000} = 0.7405,$$
which satisfies $2\alpha = \frac{1481}{1000} > 1$ and
$2\alpha^2 = \frac{2193361}{2000000} > 1$ (machine-checked).

Define two exact rational convex polygons $H_{+1/2} = \operatorname{hull}(P_{+1/2})$
(34 vertices) and $H_{-1/2} = \operatorname{hull}(P_{-1/2})$ (32 vertices),
normalized so that $\max_{(f, g) \in P_{+1/2}} |g| = 1$, and extend to all
$\delta \in \mathbb{Z} + \tfrac{1}{2}$ by:
- For $\delta \ge \tfrac{1}{2}$:
  $$H_\delta = \alpha^{1/2 - \delta} \begin{pmatrix} 1 & 0 \\ 0 & 2^{1/2 - \delta} \end{pmatrix} H_{+1/2}$$
- For $\delta \le -\tfrac{3}{2}$:
  $$H_\delta = \alpha^{\delta - 3/2} \begin{pmatrix} 0 & 2^{\delta - 1/2} \\ -1/2 & 2^{\delta - 3/2} \end{pmatrix} H_{+1/2}$$

### Theorems 1–7

1. **Theorem 1 (One-step contraction).** For every $\delta \in \mathbb{Z} + \tfrac{1}{2}$
   and every $(f, g) \in H_\delta$, both admissible transitions map into
   $\alpha H_{\delta'}$:
   - *Algebraic identities:* For $\delta \ge \tfrac{1}{2}$ even **(c)** and
     $\delta \ge \tfrac{5}{2}$ odd **(d)**, direct matrix multiplication gives
     $T_c H_\delta = \alpha H_{\delta + 1}$ and $T_d H_\delta = \alpha H_{1 - \delta}$
     identically by definition of $H_\delta$.
   - *Machine-checked finite boundary cases:* For the six transitions into
     $H_{\pm 1/2}$ ($\delta = \tfrac{1}{2}$ **(d)**, $\delta = -\tfrac{1}{2}$ **(a)/(b)**,
     $\delta = \tfrac{3}{2}$ **(d)**, $\delta = -\tfrac{3}{2}$ **(a)/(b)**),
     `verify_safegcd_bound.py` checks every transformed vertex of $P_{\pm 1/2}$
     for exact membership in the target CCW hull via exact `Fraction` cross products.
   - *Convexity reduction for all $\delta \le -\tfrac{5}{2}$:* Left-multiplying
     $T_a H_\delta$ and $T_b H_\delta$ by $(\alpha H_{\delta+1})^{-1}$ yields
     $$\alpha^{-2} \begin{pmatrix} 1/2 & +2^{\delta - 3/2} \\ 0 & 1/2 \end{pmatrix} H_{+1/2} \subseteq H_{+1/2}
     \quad\text{and}\quad
     \alpha^{-2} \begin{pmatrix} 1/2 & -2^{\delta - 3/2} \\ 0 & 1/2 \end{pmatrix} H_{+1/2} \subseteq H_{+1/2}$$
     (spot-checked in exact matrix arithmetic for $\delta = -\tfrac{5}{2}, -\tfrac{7}{2}, -\tfrac{9}{2}$).
     Since $|\pm 2^{\delta - 3/2}| \le \tfrac{1}{16}$ for all $\delta \le -\tfrac{5}{2}$,
     every image point lies on the line segment between the two $\delta = -\tfrac{5}{2}$
     images ($\pm \tfrac{1}{16}$). Because $H_{+1/2}$ is convex and
     `verify_safegcd_bound.py` checks both $\delta = -\tfrac{5}{2}$ inclusions on
     every vertex of $P_{+1/2}$, all $\delta \le -\tfrac{5}{2}$ follow immediately.

2. **Theorem 2 ($|g|$ bound for $\delta > 0$ only).** Because $|g| \le 1$ on
   $P_{+1/2}$ (machine-checked) and $H_{+1/2}$ is convex, every $(f, g) \in H_\delta$
   with $\delta \ge \tfrac{1}{2}$ satisfies
   $$|g| \le \alpha^{1/2 - \delta} \cdot 2^{1/2 - \delta} = (2\alpha)^{1/2 - \delta}.$$
   *(Note: Theorem 2 does **not** hold for $\delta < 0$, where $\max_{(f,g) \in H_\delta} |g|$
   exceeds $1$ and grows as $\delta \to -\infty$; the negative-$\delta$ case is
   handled by the step-back induction in Theorem 4 below.)*

3. **Theorem 3 (Scaled trajectory invariant).** If $(f_0, g_0) \in q H_{+1/2}$
   with $\delta_0 = \tfrac{1}{2}$, induction on $k \ge 0$ using Theorem 1 gives
   $(f_k, g_k) \in q \alpha^k H_{\delta_k}$.

4. **Theorem 4 (Non-termination invariant — positive/negative case split).**
   Suppose $|g_j| \ge 1$ for all $0 \le j \le k$. Then
   $$E_k := q \alpha^k (2\alpha)^{1/2 - |\delta_k|} \ge 1.$$
   *Proof by induction on $k$:*
   - **Base case ($k = 0$):** $\delta_0 = \tfrac{1}{2} > 0$, so Theorem 2 gives
     $1 \le |g_0| \le q (2\alpha)^0 = q = E_0$.
   - **Inductive step ($k - 1 \to k$):**
     - **Case 1 ($\delta_k > 0$):** By Theorems 2 and 3,
       $1 \le |g_k| \le q \alpha^k (2\alpha)^{1/2 - \delta_k} = q \alpha^k (2\alpha)^{1/2 - |\delta_k|} = E_k$.
     - **Case 2 ($\delta_k < 0$):** Every transition producing $\delta_k < 0$ has
       $|\delta_{k-1}| = |\delta_k| + 1$:
       - *Subcase 2a ($\delta_{k-1} > 0$, branch **(d)**):* $\delta_k = 1 - \delta_{k-1} < 0$
         forces $\delta_{k-1} \ge \tfrac{3}{2}$, so $|\delta_k| = \delta_{k-1} - 1 = |\delta_{k-1}| - 1$.
       - *Subcase 2b ($\delta_{k-1} < 0$, branch **(a)** or **(b)**):*
         $\delta_k = 1 + \delta_{k-1} < 0$ gives $|\delta_k| = -\delta_k = -\delta_{k-1} - 1 = |\delta_{k-1}| - 1$.
       In both subcases, $\tfrac{1}{2} - |\delta_k| = \left(\tfrac{1}{2} - |\delta_{k-1}|\right) + 1$, so:
       $$E_k = q \alpha^k (2\alpha)^{1/2 - |\delta_k|} = (2\alpha^2) \cdot q \alpha^{k-1} (2\alpha)^{1/2 - |\delta_{k-1}|} = (2\alpha^2) E_{k-1} \ge 2\alpha^2 \ge 1,$$
       using the induction hypothesis $E_{k-1} \ge 1$ and the machine-checked
       inequality $2\alpha^2 \ge 1$. $\square$

5. **Theorem 5 (Termination criterion).** Because $2\alpha > 1$ (machine-checked)
   and $\tfrac{1}{2} - |\delta_k| \le 0$ for every $\delta_k \in \mathbb{Z} + \tfrac{1}{2}$,
   we have $(2\alpha)^{1/2 - |\delta_k|} \le 1$, hence $E_k \le q \alpha^k$.
   Therefore, whenever $q \alpha^k < 1$, we have $E_k < 1$, contradicting
   Theorem 4. Thus there exists $j \in \{0, \dots, k\}$ with $|g_j| < 1$. For
   integer inputs $(f_0, g_0)$ with odd $f_0$, $g_j$ is an integer at every step,
   so $|g_j| < 1 \implies g_j = 0 \implies g_k = 0$.

6. **Theorems 6–7 (Input domain for $b = 521$).** `verify_safegcd_bound.py`
   computes exact rational scaling factors $C_{\mathrm{tri}} \in (1.107, 1.108)$
   and $C_{\mathrm{sq}}$ such that $(0, 0), (1, 0), (1, 1) \in C_{\mathrm{tri}} H_{+1/2}$
   and $(0, 1) \in C_{\mathrm{sq}} H_{+1/2}$, then verifies in exact rational
   arithmetic:
   $$C_{\mathrm{tri}} \cdot (2^{521} - 1) \cdot \left(\frac{1481}{2000}\right)^{1203} < 1
   \quad\text{and}\quad
   C_{\mathrm{sq}} \cdot (2^{521} - 1) \cdot \left(\frac{1481}{2000}\right)^{1203} < 1.$$
   Combined with Theorems 1–5, **1,203 half-delta divsteps** suffice for every
   odd $f_0$ and integer $g_0$ with $0 \le g_0 \le f_0 \le 2^{521} - 1$ (and
   even $0 \le f_0, g_0 \le 2^{521} - 1$).

## 3. External Published Bounds (Cross-Checks)

- **Universal half-delta formula (`sipa/safegcd-bounds/genproofhd.md`):** Using
  the tighter algebraic contraction factor $\alpha \approx 0.740147$, Pieter
  Wuille's analytic invariant-hull proof establishes
  $$\left\lfloor \frac{45907 \cdot 521 + 26313}{19929} \right\rfloor = 1201 \text{ divsteps}$$
  for $0 \le g \le f \le 2^{521} - 1$ (and $\lfloor (45907 \cdot 521 + 30179) / 19929 \rfloor = 1201$
  even without $g \le f$; exact hull propagation in `sipa/safegcd-bounds` was
  also computationally verified for $M \le 2^{4096}$). *(Note: the Coq
  formalization in `sipa/safegcd-bounds/coq/` covers the 256-bit 590-step case
  only, not general $b = 521$.)*
- **Variable-time full-delta bound (Bernstein & Yang 2019, Theorem 11.2):** For
  standard `divsteps` starting at $\delta_0 = 1$ (`eta = -1` in `p521_modinv64_var`
  and `p521_modinv32_var`), Theorem 11.2 proves that for $d \ge 46$ and any odd
  $f$ and integer $g$ satisfying $f^2 + 4g^2 \le 5 \cdot 2^{2d}$, at most
  $$\left\lfloor \frac{49 d + 57}{17} \right\rfloor = \left\lfloor \frac{49 \cdot 521 + 57}{17} \right\rfloor = 1505 \text{ divsteps}$$
  suffice. For all $0 \le g \le f \le 2^{521} - 1$,
  $f^2 + 4g^2 \le 5(2^{521} - 1)^2 < 5 \cdot 2^{2 \cdot 521}$, so the precondition
  holds strictly (verified in `verify_safegcd_bound.py`).

## 4. Configured Constants & Safety Margins

| Constant (`p521/src/curves/secp521r1.h`) | Value | Divsteps | Proven Bound | Margin |
|---|---:|---:|---:|---:|
| `P521_MODINV64_CT_ITERS` ($\times 59$) | `22` | `1298` | `<= 1203` (`1201` `genproofhd.md`) | `+95` (`+97`) |
| `P521_MODINV32_CT_ITERS` ($\times 30$) | `43` | `1290` | `<= 1203` (`1201` `genproofhd.md`) | `+87` (`+89`) |
| `P521_MODINV64_MAX_ITERS` ($\times 62$, var-time `VERIFY`) | `28` | `1736` (`1674` pre-check*) | `<= 1505` (Thm. 11.2) | `+231` (`+169`*) |
| `P521_MODINV32_MAX_ITERS` ($\times 30$, var-time `VERIFY`) | `55` | `1650` (`1620` pre-check*) | `<= 1505` (Thm. 11.2) | `+145` (`+115`*) |

<sub>*In `p521_modinv64_var` / `p521_modinv32_var`, `VERIFY_CHECK(++i < MAX_ITERS)` runs only after a non-final iteration (`g != 0`), so up to `MAX_ITERS` full chunks (`1736` / `1650` divsteps) can execute before termination. Even the stricter `(MAX_ITERS - 1)` pre-check count (`1674` / `1620` divsteps) exceeds Theorem 11.2's `1505` bound.</sub>

## 5. References

- D. J. Bernstein, B.-Y. Yang (2019), *"Fast constant-time gcd computation and
  modular inversion"*, IACR TCHES 2019(3), 340–398 (`ePrint 2019/266`, Theorem 11.2).
- P. Wuille, [`sipa/safegcd-bounds`](https://github.com/sipa/safegcd-bounds)
  (`genproofhd.md` analytic invariant-hull proof and hull-bound tables).
- Upstream `bitcoin-core/secp256k1` [`doc/safegcd_implementation.md`](../../doc/safegcd_implementation.md).
