/*
 * Hand-written x86-64 AVX2 8-way SHA-256 assembly kernels for SHRINCS
 * (used when CPUID has AVX2 without SHA-NI / AVX-512).
 *
 * Register allocation:
 *   ymm0..ymm7  : SHA-256 state a, b, c, d, e, f, g, h
 *   ymm8..ymm15 : Temporaries
 *   [rsp]       : 512-byte (16 * 32B) 32-byte-aligned W[0..15] ring buffer in L1d
 */

.section .rodata
.p2align 5
.Lk256:
    .long 0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5
    .long 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5
    .long 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3
    .long 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174
    .long 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc
    .long 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da
    .long 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7
    .long 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967
    .long 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13
    .long 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85
    .long 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3
    .long 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070
    .long 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5
    .long 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3
    .long 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208
    .long 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2

.p2align 4
.Lconst2_8000:
    .long 0x00008000
.Lconst2_816:
    .long 816
.Lconst2_944:
    .long 944
.Lconst2_step_inc:
    .long 0x00010000

.text

/* Rotate right 32-bit lanes in AVX2: dst = rotr(src, n), clobbers tmp */
.macro ROR32_256 src, n, dst, tmp
    vpsrld      $\n, \src, \dst
    vpslld      $(32-\n), \src, \tmp
    vpor        \tmp, \dst, \dst
.endm

/* AVX2 SHA-256 round: w_mem is 32-byte aligned [rsp + off] */
.macro RND256 a, b, c, d, e, f, g, h, w_off, k_off
    /* h += K[i] + W[i] */
    vpbroadcastd \k_off(%r8), %ymm8
    vpaddd      \w_off(%rsp), %ymm8, %ymm8
    vpaddd      %ymm8, \h, \h

    /* Ch(e,f,g) = (e & f) ^ (~e & g) -> ymm9 */
    vpand       \f, \e, %ymm9
    vpandn      \g, \e, %ymm10
    vpxor       %ymm10, %ymm9, %ymm9
    vpaddd      %ymm9, \h, \h

    /* S1(e) = rotr(e,6)^rotr(e,11)^rotr(e,25) -> ymm8 */
    ROR32_256   \e, 6,  %ymm8,  %ymm10
    ROR32_256   \e, 11, %ymm9,  %ymm10
    vpxor       %ymm9, %ymm8, %ymm8
    ROR32_256   \e, 25, %ymm9,  %ymm10
    vpxor       %ymm9, %ymm8, %ymm8
    vpaddd      %ymm8, \h, \h       /* h = T1 */
    vpaddd      \h, \d, \d          /* d += T1 */

    /* Maj(a,b,c) = (a & b) | (c & (a ^ b)) -> ymm9 */
    vpxor       \b, \a, %ymm9
    vpand       \c, %ymm9, %ymm9
    vpand       \b, \a, %ymm10
    vpor        %ymm10, %ymm9, %ymm9

    /* S0(a) = rotr(a,2)^rotr(a,13)^rotr(a,22) -> ymm8 */
    ROR32_256   \a, 2,  %ymm8,  %ymm10
    ROR32_256   \a, 13, %ymm11, %ymm10
    vpxor       %ymm11, %ymm8, %ymm8
    ROR32_256   \a, 22, %ymm11, %ymm10
    vpxor       %ymm11, %ymm8, %ymm8

    vpaddd      %ymm9, %ymm8, %ymm8 /* T2 = S0 + Maj */
    vpaddd      %ymm8, \h, \h       /* h = T1 + T2 */
.endm

/* AVX2 message schedule update: W[w0] += s0(W[w1]) + W[w9] + s1(W[w14]) */
.macro SCHED256 w0, w1, w9, w14
    vmovdqa     \w1(%rsp), %ymm12
    ROR32_256   %ymm12, 7,  %ymm8,  %ymm10
    ROR32_256   %ymm12, 18, %ymm9,  %ymm10
    vpsrld      $3, %ymm12, %ymm11
    vpxor       %ymm9, %ymm8, %ymm8
    vpxor       %ymm11, %ymm8, %ymm8        /* s0 */

    vmovdqa     \w14(%rsp), %ymm12
    ROR32_256   %ymm12, 17, %ymm9,  %ymm10
    ROR32_256   %ymm12, 19, %ymm11, %ymm10
    vpsrld      $10, %ymm12, %ymm13
    vpxor       %ymm11, %ymm9, %ymm9
    vpxor       %ymm13, %ymm9, %ymm9        /* s1 */

    vmovdqa     \w0(%rsp), %ymm10
    vpaddd      \w9(%rsp), %ymm10, %ymm10
    vpaddd      %ymm8, %ymm10, %ymm10
    vpaddd      %ymm9, %ymm10, %ymm10
    vmovdqa     %ymm10, \w0(%rsp)
.endm

/* Execute rounds 4..63 assuming W[0..15] are in 0(%rsp)..480(%rsp) and
 * precomputed round-4 state is in ymm0..ymm7. */
.macro AVX2_ROUNDS_4_TO_63
    RND256 %ymm0,%ymm1,%ymm2,%ymm3,%ymm4,%ymm5,%ymm6,%ymm7, 128, 16
    RND256 %ymm7,%ymm0,%ymm1,%ymm2,%ymm3,%ymm4,%ymm5,%ymm6, 160, 20
    RND256 %ymm6,%ymm7,%ymm0,%ymm1,%ymm2,%ymm3,%ymm4,%ymm5, 192, 24
    RND256 %ymm5,%ymm6,%ymm7,%ymm0,%ymm1,%ymm2,%ymm3,%ymm4, 224, 28
    RND256 %ymm4,%ymm5,%ymm6,%ymm7,%ymm0,%ymm1,%ymm2,%ymm3, 256, 32
    RND256 %ymm3,%ymm4,%ymm5,%ymm6,%ymm7,%ymm0,%ymm1,%ymm2, 288, 36
    RND256 %ymm2,%ymm3,%ymm4,%ymm5,%ymm6,%ymm7,%ymm0,%ymm1, 320, 40
    RND256 %ymm1,%ymm2,%ymm3,%ymm4,%ymm5,%ymm6,%ymm7,%ymm0, 352, 44
    RND256 %ymm0,%ymm1,%ymm2,%ymm3,%ymm4,%ymm5,%ymm6,%ymm7, 384, 48
    RND256 %ymm7,%ymm0,%ymm1,%ymm2,%ymm3,%ymm4,%ymm5,%ymm6, 416, 52
    RND256 %ymm6,%ymm7,%ymm0,%ymm1,%ymm2,%ymm3,%ymm4,%ymm5, 448, 56
    RND256 %ymm5,%ymm6,%ymm7,%ymm0,%ymm1,%ymm2,%ymm3,%ymm4, 480, 60

    /* Loop 3 times over 16 rounds (16..31, 32..47, 48..63) */
    leaq        64(%r8), %r9
    movl        $3, %r10d
.p2align 4
1:
    SCHED256   0,  32, 288, 448
    RND256 %ymm4,%ymm5,%ymm6,%ymm7,%ymm0,%ymm1,%ymm2,%ymm3,   0,  0
    SCHED256  32,  64, 320, 480
    RND256 %ymm3,%ymm4,%ymm5,%ymm6,%ymm7,%ymm0,%ymm1,%ymm2,  32,  4
    SCHED256  64,  96, 352,   0
    RND256 %ymm2,%ymm3,%ymm4,%ymm5,%ymm6,%ymm7,%ymm0,%ymm1,  64,  8
    SCHED256  96, 128, 384,  32
    RND256 %ymm1,%ymm2,%ymm3,%ymm4,%ymm5,%ymm6,%ymm7,%ymm0,  96, 12
    SCHED256 128, 160, 416,  64
    RND256 %ymm0,%ymm1,%ymm2,%ymm3,%ymm4,%ymm5,%ymm6,%ymm7, 128, 16
    SCHED256 160, 192, 448,  96
    RND256 %ymm7,%ymm0,%ymm1,%ymm2,%ymm3,%ymm4,%ymm5,%ymm6, 160, 20
    SCHED256 192, 224, 480, 128
    RND256 %ymm6,%ymm7,%ymm0,%ymm1,%ymm2,%ymm3,%ymm4,%ymm5, 192, 24
    SCHED256 224, 256,   0, 160
    RND256 %ymm5,%ymm6,%ymm7,%ymm0,%ymm1,%ymm2,%ymm3,%ymm4, 224, 28

    SCHED256 256, 288,  32, 192
    RND256 %ymm4,%ymm5,%ymm6,%ymm7,%ymm0,%ymm1,%ymm2,%ymm3, 256, 32
    SCHED256 288, 320,  64, 224
    RND256 %ymm3,%ymm4,%ymm5,%ymm6,%ymm7,%ymm0,%ymm1,%ymm2, 288, 36
    SCHED256 320, 352,  96, 256
    RND256 %ymm2,%ymm3,%ymm4,%ymm5,%ymm6,%ymm7,%ymm0,%ymm1, 320, 40
    SCHED256 352, 384, 128, 288
    RND256 %ymm1,%ymm2,%ymm3,%ymm4,%ymm5,%ymm6,%ymm7,%ymm0, 352, 44
    SCHED256 384, 416, 160, 320
    RND256 %ymm0,%ymm1,%ymm2,%ymm3,%ymm4,%ymm5,%ymm6,%ymm7, 384, 48
    SCHED256 416, 448, 192, 352
    RND256 %ymm7,%ymm0,%ymm1,%ymm2,%ymm3,%ymm4,%ymm5,%ymm6, 416, 52
    SCHED256 448, 480, 224, 384
    RND256 %ymm6,%ymm7,%ymm0,%ymm1,%ymm2,%ymm3,%ymm4,%ymm5, 448, 56
    SCHED256 480,   0, 256, 416
    RND256 %ymm5,%ymm6,%ymm7,%ymm0,%ymm1,%ymm2,%ymm3,%ymm4, 480, 60

    addq        $64, %r8
    decl        %r10d
    jnz         1b
.endm

/*Wait: inside the loop above, RND256 uses %r8 as K base, so let's advance %r8 directly!
 * Let's adjust: set %r8 += 64 before the loop and restore %r8 after (or reload .Lk256). */

/* ============================================================================
 * 1. void sha256_f_8x_r4_avx2(const avx2_r4_ctx_t *ctx,
 *                             uint32_t lanes[6][8],
 *                             uint32_t steps)
 *   avx2_r4_ctx_t: mid[8] (0..31), r4[8] (32..63), w0_3[4] (64..79)
 *   lanes[6][8]: 32-byte aligned (192 bytes)
 * ============================================================================ */
.globl sha256_f_8x_r4_avx2
.type sha256_f_8x_r4_avx2, @function
.p2align 5
sha256_f_8x_r4_avx2:
    testl       %edx, %edx
    jz          .Lf8_ret

    pushq       %rbp
    movq        %rsp, %rbp
    andq        $-32, %rsp
    subq        $512, %rsp

    /* Load cur_a..cur_d into ymm0..ymm3 */
    vmovdqa     0(%rsi),  %ymm0
    vmovdqa     32(%rsi), %ymm1
    vmovdqa     64(%rsi), %ymm2
    vmovdqa     96(%rsi), %ymm3

.p2align 4
.Lf8_loop:
    /* Store W0..W3 (broadcast constants) */
    vpbroadcastd 64(%rdi), %ymm8
    vmovdqa     %ymm8, 0(%rsp)
    vpbroadcastd 68(%rdi), %ymm8
    vmovdqa     %ymm8, 32(%rsp)
    vpbroadcastd 72(%rdi), %ymm8
    vmovdqa     %ymm8, 64(%rsp)
    vpbroadcastd 76(%rdi), %ymm8
    vmovdqa     %ymm8, 96(%rsp)

    /* Build W4..W9 from cur_a..cur_d (ymm0..ymm3) */
    vmovdqa     128(%rsi), %ymm8
    vmovdqa     %ymm8, 128(%rsp)                /* W4 */
    vpsrld      $16, %ymm0, %ymm8
    vpor        160(%rsi), %ymm8, %ymm8
    vmovdqa     %ymm8, 160(%rsp)                /* W5 */
    vpslld      $16, %ymm0, %ymm8
    vpsrld      $16, %ymm1, %ymm9
    vpor        %ymm9, %ymm8, %ymm8
    vmovdqa     %ymm8, 192(%rsp)                /* W6 */
    vpslld      $16, %ymm1, %ymm8
    vpsrld      $16, %ymm2, %ymm9
    vpor        %ymm9, %ymm8, %ymm8
    vmovdqa     %ymm8, 224(%rsp)                /* W7 */
    vpslld      $16, %ymm2, %ymm8
    vpsrld      $16, %ymm3, %ymm9
    vpor        %ymm9, %ymm8, %ymm8
    vmovdqa     %ymm8, 256(%rsp)                /* W8 */
    vpslld      $16, %ymm3, %ymm8
    vpbroadcastd .Lconst2_8000(%rip), %ymm9
    vpor        %ymm9, %ymm8, %ymm8
    vmovdqa     %ymm8, 288(%rsp)                /* W9 */

    vpxor       %ymm8, %ymm8, %ymm8
    vmovdqa     %ymm8, 320(%rsp)                /* W10..W14 = 0 */
    vmovdqa     %ymm8, 352(%rsp)
    vmovdqa     %ymm8, 384(%rsp)
    vmovdqa     %ymm8, 416(%rsp)
    vmovdqa     %ymm8, 448(%rsp)
    vpbroadcastd .Lconst2_816(%rip), %ymm8
    vmovdqa     %ymm8, 480(%rsp)                /* W15 = 816 */

    /* Load round-4 state into ymm0..ymm7 */
    vpbroadcastd 32(%rdi), %ymm0
    vpbroadcastd 36(%rdi), %ymm1
    vpbroadcastd 40(%rdi), %ymm2
    vpbroadcastd 44(%rdi), %ymm3
    vpbroadcastd 48(%rdi), %ymm4
    vpbroadcastd 52(%rdi), %ymm5
    vpbroadcastd 56(%rdi), %ymm6
    vpbroadcastd 60(%rdi), %ymm7

    leaq        .Lk256(%rip), %r8

    /* Rounds 4..15 */
    RND256 %ymm0,%ymm1,%ymm2,%ymm3,%ymm4,%ymm5,%ymm6,%ymm7, 128, 16
    RND256 %ymm7,%ymm0,%ymm1,%ymm2,%ymm3,%ymm4,%ymm5,%ymm6, 160, 20
    RND256 %ymm6,%ymm7,%ymm0,%ymm1,%ymm2,%ymm3,%ymm4,%ymm5, 192, 24
    RND256 %ymm5,%ymm6,%ymm7,%ymm0,%ymm1,%ymm2,%ymm3,%ymm4, 224, 28
    RND256 %ymm4,%ymm5,%ymm6,%ymm7,%ymm0,%ymm1,%ymm2,%ymm3, 256, 32
    RND256 %ymm3,%ymm4,%ymm5,%ymm6,%ymm7,%ymm0,%ymm1,%ymm2, 288, 36
    RND256 %ymm2,%ymm3,%ymm4,%ymm5,%ymm6,%ymm7,%ymm0,%ymm1, 320, 40
    RND256 %ymm1,%ymm2,%ymm3,%ymm4,%ymm5,%ymm6,%ymm7,%ymm0, 352, 44
    RND256 %ymm0,%ymm1,%ymm2,%ymm3,%ymm4,%ymm5,%ymm6,%ymm7, 384, 48
    RND256 %ymm7,%ymm0,%ymm1,%ymm2,%ymm3,%ymm4,%ymm5,%ymm6, 416, 52
    RND256 %ymm6,%ymm7,%ymm0,%ymm1,%ymm2,%ymm3,%ymm4,%ymm5, 448, 56
    RND256 %ymm5,%ymm6,%ymm7,%ymm0,%ymm1,%ymm2,%ymm3,%ymm4, 480, 60

    /* Rounds 16..63 */
    addq        $64, %r8
    movl        $3, %r10d
.p2align 4
.Lf8_r16:
    SCHED256   0,  32, 288, 448
    RND256 %ymm4,%ymm5,%ymm6,%ymm7,%ymm0,%ymm1,%ymm2,%ymm3,   0,  0
    SCHED256  32,  64, 320, 480
    RND256 %ymm3,%ymm4,%ymm5,%ymm6,%ymm7,%ymm0,%ymm1,%ymm2,  32,  4
    SCHED256  64,  96, 352,   0
    RND256 %ymm2,%ymm3,%ymm4,%ymm5,%ymm6,%ymm7,%ymm0,%ymm1,  64,  8
    SCHED256  96, 128, 384,  32
    RND256 %ymm1,%ymm2,%ymm3,%ymm4,%ymm5,%ymm6,%ymm7,%ymm0,  96, 12
    SCHED256 128, 160, 416,  64
    RND256 %ymm0,%ymm1,%ymm2,%ymm3,%ymm4,%ymm5,%ymm6,%ymm7, 128, 16
    SCHED256 160, 192, 448,  96
    RND256 %ymm7,%ymm0,%ymm1,%ymm2,%ymm3,%ymm4,%ymm5,%ymm6, 160, 20
    SCHED256 192, 224, 480, 128
    RND256 %ymm6,%ymm7,%ymm0,%ymm1,%ymm2,%ymm3,%ymm4,%ymm5, 192, 24
    SCHED256 224, 256,   0, 160
    RND256 %ymm5,%ymm6,%ymm7,%ymm0,%ymm1,%ymm2,%ymm3,%ymm4, 224, 28

    SCHED256 256, 288,  32, 192
    RND256 %ymm4,%ymm5,%ymm6,%ymm7,%ymm0,%ymm1,%ymm2,%ymm3, 256, 32
    SCHED256 288, 320,  64, 224
    RND256 %ymm3,%ymm4,%ymm5,%ymm6,%ymm7,%ymm0,%ymm1,%ymm2, 288, 36
    SCHED256 320, 352,  96, 256
    RND256 %ymm2,%ymm3,%ymm4,%ymm5,%ymm6,%ymm7,%ymm0,%ymm1, 320, 40
    SCHED256 352, 384, 128, 288
    RND256 %ymm1,%ymm2,%ymm3,%ymm4,%ymm5,%ymm6,%ymm7,%ymm0, 352, 44
    SCHED256 384, 416, 160, 320
    RND256 %ymm0,%ymm1,%ymm2,%ymm3,%ymm4,%ymm5,%ymm6,%ymm7, 384, 48
    SCHED256 416, 448, 192, 352
    RND256 %ymm7,%ymm0,%ymm1,%ymm2,%ymm3,%ymm4,%ymm5,%ymm6, 416, 52
    SCHED256 448, 480, 224, 384
    RND256 %ymm6,%ymm7,%ymm0,%ymm1,%ymm2,%ymm3,%ymm4,%ymm5, 448, 56
    SCHED256 480,   0, 256, 416
    RND256 %ymm5,%ymm6,%ymm7,%ymm0,%ymm1,%ymm2,%ymm3,%ymm4, 480, 60

    addq        $64, %r8
    decl        %r10d
    jnz         .Lf8_r16

    /* Add mid[0..3] into ymm0..ymm3 */
    vpbroadcastd 0(%rdi),  %ymm8
    vpaddd      %ymm8, %ymm4, %ymm0
    vpbroadcastd 4(%rdi),  %ymm8
    vpaddd      %ymm8, %ymm5, %ymm1
    vpbroadcastd 8(%rdi),  %ymm8
    vpaddd      %ymm8, %ymm6, %ymm2
    vpbroadcastd 12(%rdi), %ymm8
    vpaddd      %ymm8, %ymm7, %ymm3

    vpbroadcastd .Lconst2_step_inc(%rip), %ymm8
    vpaddd      160(%rsi), %ymm8, %ymm8
    vmovdqa     %ymm8, 160(%rsi)

    decl        %edx
    jnz         .Lf8_loop

    vmovdqa     %ymm0, 0(%rsi)
    vmovdqa     %ymm1, 32(%rsi)
    vmovdqa     %ymm2, 64(%rsi)
    vmovdqa     %ymm3, 96(%rsi)

    movq        %rbp, %rsp
    popq        %rbp
.Lf8_ret:
    vzeroupper
    ret
.size sha256_f_8x_r4_avx2, .-sha256_f_8x_r4_avx2

/* ============================================================================
 * 2. void sha256_h_8x_r4_avx2(const avx2_r4_ctx_t *ctx,
 *                             const uint32_t w4[8],
 *                             const uint32_t w5hi[8],
 *                             const uint32_t left[4][8],
 *                             const uint32_t right[4][8],
 *                             uint32_t out[4][8])
 * ============================================================================ */
.globl sha256_h_8x_r4_avx2
.type sha256_h_8x_r4_avx2, @function
.p2align 5
sha256_h_8x_r4_avx2:
    pushq       %rbp
    movq        %rsp, %rbp
    andq        $-32, %rsp
    subq        $512, %rsp

    movq        %r8, %r11           /* right */

    vpbroadcastd 64(%rdi), %ymm8
    vmovdqa     %ymm8, 0(%rsp)
    vpbroadcastd 68(%rdi), %ymm8
    vmovdqa     %ymm8, 32(%rsp)
    vpbroadcastd 72(%rdi), %ymm8
    vmovdqa     %ymm8, 64(%rsp)
    vpbroadcastd 76(%rdi), %ymm8
    vmovdqa     %ymm8, 96(%rsp)

    vmovdqa     0(%rcx),  %ymm0     /* L0 */
    vmovdqa     32(%rcx), %ymm1     /* L1 */
    vmovdqa     64(%rcx), %ymm2     /* L2 */
    vmovdqa     96(%rcx), %ymm3     /* L3 */
    vmovdqa     0(%r11),  %ymm4     /* R0 */
    vmovdqa     32(%r11), %ymm5     /* R1 */
    vmovdqa     64(%r11), %ymm6     /* R2 */
    vmovdqa     96(%r11), %ymm7     /* R3 */

    vmovdqa     0(%rsi), %ymm8
    vmovdqa     %ymm8, 128(%rsp)                /* W4 */
    vpsrld      $16, %ymm0, %ymm8
    vpor        0(%rdx), %ymm8, %ymm8
    vmovdqa     %ymm8, 160(%rsp)                /* W5 */
    vpslld      $16, %ymm0, %ymm8
    vpsrld      $16, %ymm1, %ymm10
    vpor        %ymm10, %ymm8, %ymm8
    vmovdqa     %ymm8, 192(%rsp)                /* W6 */
    vpslld      $16, %ymm1, %ymm8
    vpsrld      $16, %ymm2, %ymm10
    vpor        %ymm10, %ymm8, %ymm8
    vmovdqa     %ymm8, 224(%rsp)                /* W7 */
    vpslld      $16, %ymm2, %ymm8
    vpsrld      $16, %ymm3, %ymm10
    vpor        %ymm10, %ymm8, %ymm8
    vmovdqa     %ymm8, 256(%rsp)                /* W8 */
    vpslld      $16, %ymm3, %ymm8
    vpsrld      $16, %ymm4, %ymm10
    vpor        %ymm10, %ymm8, %ymm8
    vmovdqa     %ymm8, 288(%rsp)                /* W9 */
    vpslld      $16, %ymm4, %ymm8
    vpsrld      $16, %ymm5, %ymm10
    vpor        %ymm10, %ymm8, %ymm8
    vmovdqa     %ymm8, 320(%rsp)                /* W10 */
    vpslld      $16, %ymm5, %ymm8
    vpsrld      $16, %ymm6, %ymm10
    vpor        %ymm10, %ymm8, %ymm8
    vmovdqa     %ymm8, 352(%rsp)                /* W11 */
    vpslld      $16, %ymm6, %ymm8
    vpsrld      $16, %ymm7, %ymm10
    vpor        %ymm10, %ymm8, %ymm8
    vmovdqa     %ymm8, 384(%rsp)                /* W12 */
    vpslld      $16, %ymm7, %ymm8
    vpbroadcastd .Lconst2_8000(%rip), %ymm10
    vpor        %ymm10, %ymm8, %ymm8
    vmovdqa     %ymm8, 416(%rsp)                /* W13 */
    vpxor       %ymm8, %ymm8, %ymm8
    vmovdqa     %ymm8, 448(%rsp)                /* W14 = 0 */
    vpbroadcastd .Lconst2_944(%rip), %ymm8
    vmovdqa     %ymm8, 480(%rsp)                /* W15 = 944 */

    vpbroadcastd 32(%rdi), %ymm0
    vpbroadcastd 36(%rdi), %ymm1
    vpbroadcastd 40(%rdi), %ymm2
    vpbroadcastd 44(%rdi), %ymm3
    vpbroadcastd 48(%rdi), %ymm4
    vpbroadcastd 52(%rdi), %ymm5
    vpbroadcastd 56(%rdi), %ymm6
    vpbroadcastd 60(%rdi), %ymm7

    leaq        .Lk256(%rip), %r8

    RND256 %ymm0,%ymm1,%ymm2,%ymm3,%ymm4,%ymm5,%ymm6,%ymm7, 128, 16
    RND256 %ymm7,%ymm0,%ymm1,%ymm2,%ymm3,%ymm4,%ymm5,%ymm6, 160, 20
    RND256 %ymm6,%ymm7,%ymm0,%ymm1,%ymm2,%ymm3,%ymm4,%ymm5, 192, 24
    RND256 %ymm5,%ymm6,%ymm7,%ymm0,%ymm1,%ymm2,%ymm3,%ymm4, 224, 28
    RND256 %ymm4,%ymm5,%ymm6,%ymm7,%ymm0,%ymm1,%ymm2,%ymm3, 256, 32
    RND256 %ymm3,%ymm4,%ymm5,%ymm6,%ymm7,%ymm0,%ymm1,%ymm2, 288, 36
    RND256 %ymm2,%ymm3,%ymm4,%ymm5,%ymm6,%ymm7,%ymm0,%ymm1, 320, 40
    RND256 %ymm1,%ymm2,%ymm3,%ymm4,%ymm5,%ymm6,%ymm7,%ymm0, 352, 44
    RND256 %ymm0,%ymm1,%ymm2,%ymm3,%ymm4,%ymm5,%ymm6,%ymm7, 384, 48
    RND256 %ymm7,%ymm0,%ymm1,%ymm2,%ymm3,%ymm4,%ymm5,%ymm6, 416, 52
    RND256 %ymm6,%ymm7,%ymm0,%ymm1,%ymm2,%ymm3,%ymm4,%ymm5, 448, 56
    RND256 %ymm5,%ymm6,%ymm7,%ymm0,%ymm1,%ymm2,%ymm3,%ymm4, 480, 60

    addq        $64, %r8
    movl        $3, %r10d
.p2align 4
.Lh8_r16:
    SCHED256   0,  32, 288, 448
    RND256 %ymm4,%ymm5,%ymm6,%ymm7,%ymm0,%ymm1,%ymm2,%ymm3,   0,  0
    SCHED256  32,  64, 320, 480
    RND256 %ymm3,%ymm4,%ymm5,%ymm6,%ymm7,%ymm0,%ymm1,%ymm2,  32,  4
    SCHED256  64,  96, 352,   0
    RND256 %ymm2,%ymm3,%ymm4,%ymm5,%ymm6,%ymm7,%ymm0,%ymm1,  64,  8
    SCHED256  96, 128, 384,  32
    RND256 %ymm1,%ymm2,%ymm3,%ymm4,%ymm5,%ymm6,%ymm7,%ymm0,  96, 12
    SCHED256 128, 160, 416,  64
    RND256 %ymm0,%ymm1,%ymm2,%ymm3,%ymm4,%ymm5,%ymm6,%ymm7, 128, 16
    SCHED256 160, 192, 448,  96
    RND256 %ymm7,%ymm0,%ymm1,%ymm2,%ymm3,%ymm4,%ymm5,%ymm6, 160, 20
    SCHED256 192, 224, 480, 128
    RND256 %ymm6,%ymm7,%ymm0,%ymm1,%ymm2,%ymm3,%ymm4,%ymm5, 192, 24
    SCHED256 224, 256,   0, 160
    RND256 %ymm5,%ymm6,%ymm7,%ymm0,%ymm1,%ymm2,%ymm3,%ymm4, 224, 28

    SCHED256 256, 288,  32, 192
    RND256 %ymm4,%ymm5,%ymm6,%ymm7,%ymm0,%ymm1,%ymm2,%ymm3, 256, 32
    SCHED256 288, 320,  64, 224
    RND256 %ymm3,%ymm4,%ymm5,%ymm6,%ymm7,%ymm0,%ymm1,%ymm2, 288, 36
    SCHED256 320, 352,  96, 256
    RND256 %ymm2,%ymm3,%ymm4,%ymm5,%ymm6,%ymm7,%ymm0,%ymm1, 320, 40
    SCHED256 352, 384, 128, 288
    RND256 %ymm1,%ymm2,%ymm3,%ymm4,%ymm5,%ymm6,%ymm7,%ymm0, 352, 44
    SCHED256 384, 416, 160, 320
    RND256 %ymm0,%ymm1,%ymm2,%ymm3,%ymm4,%ymm5,%ymm6,%ymm7, 384, 48
    SCHED256 416, 448, 192, 352
    RND256 %ymm7,%ymm0,%ymm1,%ymm2,%ymm3,%ymm4,%ymm5,%ymm6, 416, 52
    SCHED256 448, 480, 224, 384
    RND256 %ymm6,%ymm7,%ymm0,%ymm1,%ymm2,%ymm3,%ymm4,%ymm5, 448, 56
    SCHED256 480,   0, 256, 416
    RND256 %ymm5,%ymm6,%ymm7,%ymm0,%ymm1,%ymm2,%ymm3,%ymm4, 480, 60

    addq        $64, %r8
    decl        %r10d
    jnz         .Lh8_r16

    vpbroadcastd 0(%rdi),  %ymm8
    vpaddd      %ymm8, %ymm4, %ymm0
    vpbroadcastd 4(%rdi),  %ymm8
    vpaddd      %ymm8, %ymm5, %ymm1
    vpbroadcastd 8(%rdi),  %ymm8
    vpaddd      %ymm8, %ymm6, %ymm2
    vpbroadcastd 12(%rdi), %ymm8
    vpaddd      %ymm8, %ymm7, %ymm3

    vmovdqa     %ymm0, 0(%r9)
    vmovdqa     %ymm1, 32(%r9)
    vmovdqa     %ymm2, 64(%r9)
    vmovdqa     %ymm3, 96(%r9)

    movq        %rbp, %rsp
    popq        %rbp
    vzeroupper
    ret
.size sha256_h_8x_r4_avx2, .-sha256_h_8x_r4_avx2

.section .note.GNU-stack,"",@progbits
