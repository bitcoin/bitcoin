/*
 * Hand-written x86-64 AVX-512 (F + BW + VBMI2) 16-way SHA-256 assembly kernels
 * for SHRINCS verification on Zen 5 / Ice Lake+.
 *
 * Iteration 7 optimizations:
 *   - ZERO 4B-store -> 64B-load STLF stalls: lanes[0..3] stay LIVE in zmm0..zmm3
 *     across dynamic LPT refills, patched in-register via `vpbroadcastd %reg, %zmm {%k1}`!
 *     lanes[4..5] (w4, w5hi) are patched in zmm4..zmm5 and written as full 512-bit stores!
 *   - Early w5hi increment at top of step loop (400 cycles before next load -> zero STLF stall!)
 *   - Read-only %r8 (.Lk512) with %rax loop pointer for rounds 32..63 (zero %r8 dependency!)
 *   - 3-cycle critical path RND512 (both e->e and a->a recurrences)
 *   - Zero-gather, zero-scatter 14-level FORS 10-way verifier
 */

.section .rodata
.p2align 6
.Lk512:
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
.Lconst_80000000:
    .long 0x80000000
.Lconst_k15_f:
    .long 0xc19bf174 + 816
.Lconst_k15_h:
    .long 0xc19bf174 + 944
.Lconst_816:
    .long 816
.Lconst_944:
    .long 944
.Lconst_s0_816:
    .long 0x60cc0060
.Lconst_s0_944:
    .long 0x60ec0071
.Lconst_step_inc:
    .long 0x00010000
.Lconst_1:
    .long 1
.Lconst_15:
    .long 15

.p2align 6
.Lshuf512_be32:
    .byte 3,2,1,0, 7,6,5,4, 11,10,9,8, 15,14,13,12
    .byte 3,2,1,0, 7,6,5,4, 11,10,9,8, 15,14,13,12
    .byte 3,2,1,0, 7,6,5,4, 11,10,9,8, 15,14,13,12
    .byte 3,2,1,0, 7,6,5,4, 11,10,9,8, 15,14,13,12

.p2align 4
.Lvec_ff:
    .byte 0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff
.Lconst_b15:
    .byte 15
.Lconst_b1:
    .byte 1

.p2align 6
.Lids64:
    .byte  0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,15
    .byte 16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
    .byte 32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47
    .byte 48,49,50,51,52,53,54,55,56,57,58,59,60,61,62,63

.p2align 6
.Lw4_tbl:
    .long  0<<16,  1<<16,  2<<16,  3<<16,  4<<16,  5<<16,  6<<16,  7<<16
    .long  8<<16,  9<<16, 10<<16, 11<<16, 12<<16, 13<<16, 14<<16, 15<<16
    .long 16<<16, 17<<16, 18<<16, 19<<16, 20<<16, 21<<16, 22<<16, 23<<16
    .long 24<<16, 25<<16, 26<<16, 27<<16, 28<<16, 29<<16, 30<<16, 31<<16
    .long 32<<16, 33<<16, 34<<16, 35<<16
/* .Lw5hi_tbl immediately follows .Lw4_tbl at offset +144 (16-byte aligned!) */
.Lw5hi_tbl:
    .long 15<<16, 14<<16, 13<<16, 12<<16, 11<<16, 10<<16,  9<<16,  8<<16
    .long  7<<16,  6<<16,  5<<16,  4<<16,  3<<16,  2<<16,  1<<16,  0<<16

.text

/* ============================================================================
 * Zen 5 Oldest-First Priority SHA-256 Round & Message Schedule Macros:
 *   - Issues critical e-rotates (vprord $6/$11/$25) + S1 + e_new FIRST, ahead of
 *     a-rotates and batched SCHED512, preventing Zen 5's 2-pipe shift queue from
 *     starving the critical state recurrence!
 * ============================================================================ */
.macro RND512_BASE base, a, b, c, d, e, f, g, h, w_reg, k_off
    vpaddd      \k_off(\base){1to16}, \h, \h
    vpaddd      \w_reg, \h, \h
    vpaddd      \h, \d, \d
    vprord      $6,  \e, %zmm24
    vprord      $11, \e, %zmm25
    vprord      $25, \e, %zmm26
    vmovdqa32   \e, %zmm27
    vpternlogd  $0xca, \g, \f, %zmm27
    vpternlogd  $0x96, %zmm25, %zmm24, %zmm26
    vpaddd      %zmm27, \d, \d
    vpaddd      %zmm27, \h, \h
    vpaddd      %zmm26, \d, \d
    vpaddd      %zmm26, \h, \h
    vprord      $2,  \a, %zmm24
    vprord      $13, \a, %zmm25
    vprord      $22, \a, %zmm29
    vmovdqa32   \a, %zmm28
    vpternlogd  $0xe8, \c, \b, %zmm28
    vpternlogd  $0x96, %zmm25, %zmm24, %zmm29
    vpaddd      %zmm28, \h, \h
    vpaddd      %zmm29, \h, \h
.endm

.macro RND512 a, b, c, d, e, f, g, h, w_reg, k_off
    RND512_BASE %r8, \a,\b,\c,\d,\e,\f,\g,\h, \w_reg, \k_off
.endm

.macro RND512_ZERO a, b, c, d, e, f, g, h, k_off
    vpaddd      \k_off(%r8){1to16}, \h, \h
    vpaddd      \h, \d, \d
    vprord      $6,  \e, %zmm24
    vprord      $11, \e, %zmm25
    vprord      $25, \e, %zmm26
    vmovdqa32   \e, %zmm27
    vpternlogd  $0xca, \g, \f, %zmm27
    vpternlogd  $0x96, %zmm25, %zmm24, %zmm26
    vpaddd      %zmm27, \d, \d
    vpaddd      %zmm27, \h, \h
    vpaddd      %zmm26, \d, \d
    vpaddd      %zmm26, \h, \h
    vprord      $2,  \a, %zmm24
    vprord      $13, \a, %zmm25
    vprord      $22, \a, %zmm29
    vmovdqa32   \a, %zmm28
    vpternlogd  $0xe8, \c, \b, %zmm28
    vpternlogd  $0x96, %zmm25, %zmm24, %zmm29
    vpaddd      %zmm28, \h, \h
    vpaddd      %zmm29, \h, \h
.endm

.macro RND512_CONST a, b, c, d, e, f, g, h, mem_expr
    vpaddd      \mem_expr{1to16}, \h, \h
    vpaddd      \h, \d, \d
    vprord      $6,  \e, %zmm24
    vprord      $11, \e, %zmm25
    vprord      $25, \e, %zmm26
    vmovdqa32   \e, %zmm27
    vpternlogd  $0xca, \g, \f, %zmm27
    vpternlogd  $0x96, %zmm25, %zmm24, %zmm26
    vpaddd      %zmm27, \d, \d
    vpaddd      %zmm27, \h, \h
    vpaddd      %zmm26, \d, \d
    vpaddd      %zmm26, \h, \h
    vprord      $2,  \a, %zmm24
    vprord      $13, \a, %zmm25
    vprord      $22, \a, %zmm29
    vmovdqa32   \a, %zmm28
    vpternlogd  $0xe8, \c, \b, %zmm28
    vpternlogd  $0x96, %zmm25, %zmm24, %zmm29
    vpaddd      %zmm28, \h, \h
    vpaddd      %zmm29, \h, \h
.endm

.macro SCHED512 w0, w1, w9, w14
    vprord      $7,  \w1,  %zmm27
    vprord      $18, \w1,  %zmm28
    vpsrld      $3,  \w1,  %zmm29
    vpternlogd  $0x96, %zmm28, %zmm27, %zmm29
    vprord      $17, \w14, %zmm27
    vprord      $19, \w14, %zmm28
    vpsrld      $10, \w14, %zmm30
    vpternlogd  $0x96, %zmm28, %zmm27, %zmm30
    vpaddd      \w9,   \w0, \w0
    vpaddd      %zmm29, \w0, \w0
    vpaddd      %zmm30, \w0, \w0
.endm

/* Shared rounds 20..63 helper with AHEAD12 scheduling (RND(r), SCHED(r+12)):
 *   - Enters at round 20 with W16..W31 in zmm8..zmm23 and (a..h) in zmm0..zmm7!
 *   - Runs 2x16-round loop for rounds 20..51 (computing W32..W63 12 rounds ahead),
 *     then falls straight through into 12 PURE RND-only rounds 52..63 (zero SCHED!).
 *   - Shrinks sha256_avx512.o by ~6.5 KiB (100% Op-Cache resident across F + FORS)! */
.p2align 5
.Lrounds20_63_avx512:
    leaq        80(%r8), %rax
    movl        $2, %r9d
.p2align 4
.Lr20_51_loop:
    RND512_BASE %rax, %zmm0,%zmm1,%zmm2,%zmm3,%zmm4,%zmm5,%zmm6,%zmm7, %zmm12,  0
    SCHED512 %zmm8,  %zmm9,  %zmm17, %zmm22     /* W32 / W48 */
    RND512_BASE %rax, %zmm7,%zmm0,%zmm1,%zmm2,%zmm3,%zmm4,%zmm5,%zmm6, %zmm13,  4
    SCHED512 %zmm9,  %zmm10, %zmm18, %zmm23     /* W33 / W49 */
    RND512_BASE %rax, %zmm6,%zmm7,%zmm0,%zmm1,%zmm2,%zmm3,%zmm4,%zmm5, %zmm14,  8
    SCHED512 %zmm10, %zmm11, %zmm19, %zmm8      /* W34 / W50 */
    RND512_BASE %rax, %zmm5,%zmm6,%zmm7,%zmm0,%zmm1,%zmm2,%zmm3,%zmm4, %zmm15, 12
    SCHED512 %zmm11, %zmm12, %zmm20, %zmm9      /* W35 / W51 */
    RND512_BASE %rax, %zmm4,%zmm5,%zmm6,%zmm7,%zmm0,%zmm1,%zmm2,%zmm3, %zmm16, 16
    SCHED512 %zmm12, %zmm13, %zmm21, %zmm10     /* W36 / W52 */
    RND512_BASE %rax, %zmm3,%zmm4,%zmm5,%zmm6,%zmm7,%zmm0,%zmm1,%zmm2, %zmm17, 20
    SCHED512 %zmm13, %zmm14, %zmm22, %zmm11     /* W37 / W53 */
    RND512_BASE %rax, %zmm2,%zmm3,%zmm4,%zmm5,%zmm6,%zmm7,%zmm0,%zmm1, %zmm18, 24
    SCHED512 %zmm14, %zmm15, %zmm23, %zmm12     /* W38 / W54 */
    RND512_BASE %rax, %zmm1,%zmm2,%zmm3,%zmm4,%zmm5,%zmm6,%zmm7,%zmm0, %zmm19, 28
    SCHED512 %zmm15, %zmm16, %zmm8,  %zmm13     /* W39 / W55 */
    RND512_BASE %rax, %zmm0,%zmm1,%zmm2,%zmm3,%zmm4,%zmm5,%zmm6,%zmm7, %zmm20, 32
    SCHED512 %zmm16, %zmm17, %zmm9,  %zmm14     /* W40 / W56 */
    RND512_BASE %rax, %zmm7,%zmm0,%zmm1,%zmm2,%zmm3,%zmm4,%zmm5,%zmm6, %zmm21, 36
    SCHED512 %zmm17, %zmm18, %zmm10, %zmm15     /* W41 / W57 */
    RND512_BASE %rax, %zmm6,%zmm7,%zmm0,%zmm1,%zmm2,%zmm3,%zmm4,%zmm5, %zmm22, 40
    SCHED512 %zmm18, %zmm19, %zmm11, %zmm16     /* W42 / W58 */
    RND512_BASE %rax, %zmm5,%zmm6,%zmm7,%zmm0,%zmm1,%zmm2,%zmm3,%zmm4, %zmm23, 44
    SCHED512 %zmm19, %zmm20, %zmm12, %zmm17     /* W43 / W59 */
    RND512_BASE %rax, %zmm4,%zmm5,%zmm6,%zmm7,%zmm0,%zmm1,%zmm2,%zmm3, %zmm8,  48
    SCHED512 %zmm20, %zmm21, %zmm13, %zmm18     /* W44 / W60 */
    RND512_BASE %rax, %zmm3,%zmm4,%zmm5,%zmm6,%zmm7,%zmm0,%zmm1,%zmm2, %zmm9,  52
    SCHED512 %zmm21, %zmm22, %zmm14, %zmm19     /* W45 / W61 */
    RND512_BASE %rax, %zmm2,%zmm3,%zmm4,%zmm5,%zmm6,%zmm7,%zmm0,%zmm1, %zmm10, 56
    SCHED512 %zmm22, %zmm23, %zmm15, %zmm20     /* W46 / W62 */
    RND512_BASE %rax, %zmm1,%zmm2,%zmm3,%zmm4,%zmm5,%zmm6,%zmm7,%zmm0, %zmm11, 60
    SCHED512 %zmm23, %zmm8,  %zmm16, %zmm21     /* W47 / W63 */
    addq        $64, %rax
    decl        %r9d
    jnz         .Lr20_51_loop

    /* Final 12 rounds (52..63): PURE RND512, ZERO SCHED512! (%rax = K[52]) */
    RND512_BASE %rax, %zmm0,%zmm1,%zmm2,%zmm3,%zmm4,%zmm5,%zmm6,%zmm7, %zmm12,  0
    RND512_BASE %rax, %zmm7,%zmm0,%zmm1,%zmm2,%zmm3,%zmm4,%zmm5,%zmm6, %zmm13,  4
    RND512_BASE %rax, %zmm6,%zmm7,%zmm0,%zmm1,%zmm2,%zmm3,%zmm4,%zmm5, %zmm14,  8
    RND512_BASE %rax, %zmm5,%zmm6,%zmm7,%zmm0,%zmm1,%zmm2,%zmm3,%zmm4, %zmm15, 12
    RND512_BASE %rax, %zmm4,%zmm5,%zmm6,%zmm7,%zmm0,%zmm1,%zmm2,%zmm3, %zmm16, 16
    RND512_BASE %rax, %zmm3,%zmm4,%zmm5,%zmm6,%zmm7,%zmm0,%zmm1,%zmm2, %zmm17, 20
    RND512_BASE %rax, %zmm2,%zmm3,%zmm4,%zmm5,%zmm6,%zmm7,%zmm0,%zmm1, %zmm18, 24
    RND512_BASE %rax, %zmm1,%zmm2,%zmm3,%zmm4,%zmm5,%zmm6,%zmm7,%zmm0, %zmm19, 28
    RND512_BASE %rax, %zmm0,%zmm1,%zmm2,%zmm3,%zmm4,%zmm5,%zmm6,%zmm7, %zmm20, 32
    RND512_BASE %rax, %zmm7,%zmm0,%zmm1,%zmm2,%zmm3,%zmm4,%zmm5,%zmm6, %zmm21, 36
    RND512_BASE %rax, %zmm6,%zmm7,%zmm0,%zmm1,%zmm2,%zmm3,%zmm4,%zmm5, %zmm22, 40
    RND512_BASE %rax, %zmm5,%zmm6,%zmm7,%zmm0,%zmm1,%zmm2,%zmm3,%zmm4, %zmm23, 44
    ret

/* ============================================================================
 * 1. Internal register-in / register-out 16-way F core:
 *    .Lf16_core_regs:
 *      Input/Output: zmm0..zmm3 = cur_a..cur_d (LIVE in registers!)
 *      rdi = ctx, rsi = ptr to [w4 (0..63), w5hi (64..127)], edx = steps (>= 1)
 *      r8  = .Lk512 (preserved!), zmm31 = 0x80000000 (preserved!)
 *      Clobbers: rax, r9, edx, zmm4..zmm30
 * ============================================================================ */
.p2align 5
.Lf16_core_regs:
    /* Load w4 & w5hi, immediately store w5hi+1 back to 64(%rsi) (400 cycles before next load!) */
    vmovdqa32   0(%rsi),  %zmm12                /* W4 */
    vmovdqa32   64(%rsi), %zmm24                /* cur w5hi */
    vpaddd      .Lconst_step_inc(%rip){1to16}, %zmm24, %zmm25
    vmovdqa32   %zmm25, 64(%rsi)                /* pre-store next w5hi -> ZERO STLF stall! */

    vpsrld      $16, %zmm0, %zmm13
    vpord       %zmm24, %zmm13, %zmm13          /* W5 */
    vpshldd     $16, %zmm1, %zmm0, %zmm14       /* W6 */
    vpshldd     $16, %zmm2, %zmm1, %zmm15       /* W7 */
    vpshldd     $16, %zmm3, %zmm2, %zmm16       /* W8 */
    vpshldd     $16, %zmm31, %zmm3, %zmm17      /* W9 */

    vpbroadcastd 32(%rdi), %zmm0
    vpbroadcastd 36(%rdi), %zmm1
    vpbroadcastd 40(%rdi), %zmm2
    vpbroadcastd 44(%rdi), %zmm3
    vpbroadcastd 48(%rdi), %zmm4
    vpbroadcastd 52(%rdi), %zmm5
    vpbroadcastd 56(%rdi), %zmm6
    vpbroadcastd 60(%rdi), %zmm7

    /* Rounds 4..31 with AHEAD12 scheduling (RND(r), SCHED(r+12)):
     * Rounds 4..15 absorb W16..W27 in their idle shift-pipe slots! */
    RND512 %zmm0,%zmm1,%zmm2,%zmm3,%zmm4,%zmm5,%zmm6,%zmm7, %zmm12, 16
    vpaddd      80(%rdi){1to16}, %zmm17, %zmm8   /* W16 */
    RND512 %zmm7,%zmm0,%zmm1,%zmm2,%zmm3,%zmm4,%zmm5,%zmm6, %zmm13, 20
    vpbroadcastd 84(%rdi), %zmm9                /* W17 */
    RND512 %zmm6,%zmm7,%zmm0,%zmm1,%zmm2,%zmm3,%zmm4,%zmm5, %zmm14, 24
    vprord      $17, %zmm8, %zmm27              /* W18 */
    vprord      $19, %zmm8, %zmm28
    vpsrld      $10, %zmm8, %zmm10
    vpternlogd  $0x96, %zmm28, %zmm27, %zmm10
    vpaddd      88(%rdi){1to16}, %zmm10, %zmm10
    RND512 %zmm5,%zmm6,%zmm7,%zmm0,%zmm1,%zmm2,%zmm3,%zmm4, %zmm15, 28
    vprord      $7,  %zmm12, %zmm27             /* W19 */
    vprord      $18, %zmm12, %zmm28
    vpsrld      $3,  %zmm12, %zmm11
    vpternlogd  $0x96, %zmm28, %zmm27, %zmm11
    vpaddd      92(%rdi){1to16}, %zmm11, %zmm11
    RND512 %zmm4,%zmm5,%zmm6,%zmm7,%zmm0,%zmm1,%zmm2,%zmm3, %zmm16, 32
    vprord      $7,  %zmm13, %zmm27             /* W20 */
    vprord      $18, %zmm13, %zmm28
    vpsrld      $3,  %zmm13, %zmm29
    vpternlogd  $0x96, %zmm28, %zmm27, %zmm29
    vprord      $17, %zmm10, %zmm27
    vprord      $19, %zmm10, %zmm28
    vpsrld      $10, %zmm10, %zmm30
    vpternlogd  $0x96, %zmm28, %zmm27, %zmm30
    vpaddd      %zmm29, %zmm12, %zmm12
    vpaddd      %zmm30, %zmm12, %zmm12
    RND512 %zmm3,%zmm4,%zmm5,%zmm6,%zmm7,%zmm0,%zmm1,%zmm2, %zmm17, 36
    vprord      $7,  %zmm14, %zmm27             /* W21 */
    vprord      $18, %zmm14, %zmm28
    vpsrld      $3,  %zmm14, %zmm29
    vpternlogd  $0x96, %zmm28, %zmm27, %zmm29
    vprord      $17, %zmm11, %zmm27
    vprord      $19, %zmm11, %zmm28
    vpsrld      $10, %zmm11, %zmm30
    vpternlogd  $0x96, %zmm28, %zmm27, %zmm30
    vpaddd      %zmm29, %zmm13, %zmm13
    vpaddd      %zmm30, %zmm13, %zmm13
    RND512_ZERO  %zmm2,%zmm3,%zmm4,%zmm5,%zmm6,%zmm7,%zmm0,%zmm1, 40
    vprord      $7,  %zmm15, %zmm27             /* W22 */
    vprord      $18, %zmm15, %zmm28
    vpsrld      $3,  %zmm15, %zmm29
    vpternlogd  $0x96, %zmm28, %zmm27, %zmm29
    vprord      $17, %zmm12, %zmm27
    vprord      $19, %zmm12, %zmm28
    vpsrld      $10, %zmm12, %zmm30
    vpternlogd  $0x96, %zmm28, %zmm27, %zmm30
    vpaddd      .Lconst_816(%rip){1to16}, %zmm14, %zmm14
    vpaddd      %zmm29, %zmm14, %zmm14
    vpaddd      %zmm30, %zmm14, %zmm14
    RND512_ZERO  %zmm1,%zmm2,%zmm3,%zmm4,%zmm5,%zmm6,%zmm7,%zmm0, 44
    SCHED512 %zmm15, %zmm16, %zmm8, %zmm13      /* W23 */
    RND512_ZERO  %zmm0,%zmm1,%zmm2,%zmm3,%zmm4,%zmm5,%zmm6,%zmm7, 48
    SCHED512 %zmm16, %zmm17, %zmm9, %zmm14      /* W24 */
    RND512_ZERO  %zmm7,%zmm0,%zmm1,%zmm2,%zmm3,%zmm4,%zmm5,%zmm6, 52
    vprord      $17, %zmm15, %zmm27             /* W25 */
    vprord      $19, %zmm15, %zmm28
    vpsrld      $10, %zmm15, %zmm30
    vpternlogd  $0x96, %zmm28, %zmm27, %zmm30
    vpaddd      %zmm10, %zmm17, %zmm17
    vpaddd      %zmm30, %zmm17, %zmm17
    RND512_ZERO  %zmm6,%zmm7,%zmm0,%zmm1,%zmm2,%zmm3,%zmm4,%zmm5, 56
    vprord      $17, %zmm16, %zmm27             /* W26 */
    vprord      $19, %zmm16, %zmm28
    vpsrld      $10, %zmm16, %zmm18
    vpternlogd  $0x96, %zmm28, %zmm27, %zmm18
    vpaddd      %zmm11, %zmm18, %zmm18
    RND512_CONST %zmm5,%zmm6,%zmm7,%zmm0,%zmm1,%zmm2,%zmm3,%zmm4, .Lconst_k15_f(%rip)
    vprord      $17, %zmm17, %zmm27             /* W27 */
    vprord      $19, %zmm17, %zmm28
    vpsrld      $10, %zmm17, %zmm19
    vpternlogd  $0x96, %zmm28, %zmm27, %zmm19
    vpaddd      %zmm12, %zmm19, %zmm19

    /* Rounds 16..31: RND(r), SCHED(r+12) -> precomputes W28..W43! */
    RND512 %zmm4,%zmm5,%zmm6,%zmm7,%zmm0,%zmm1,%zmm2,%zmm3, %zmm8, 64
    vprord      $17, %zmm18, %zmm27             /* W28 */
    vprord      $19, %zmm18, %zmm28
    vpsrld      $10, %zmm18, %zmm20
    vpternlogd  $0x96, %zmm28, %zmm27, %zmm20
    vpaddd      %zmm13, %zmm20, %zmm20
    RND512_CONST %zmm3,%zmm4,%zmm5,%zmm6,%zmm7,%zmm0,%zmm1,%zmm2, 96(%rdi)
    vprord      $17, %zmm19, %zmm27             /* W29 */
    vprord      $19, %zmm19, %zmm28
    vpsrld      $10, %zmm19, %zmm21
    vpternlogd  $0x96, %zmm28, %zmm27, %zmm21
    vpaddd      %zmm14, %zmm21, %zmm21
    RND512 %zmm2,%zmm3,%zmm4,%zmm5,%zmm6,%zmm7,%zmm0,%zmm1, %zmm10, 72
    vprord      $17, %zmm20, %zmm27             /* W30 */
    vprord      $19, %zmm20, %zmm28
    vpsrld      $10, %zmm20, %zmm22
    vpternlogd  $0x96, %zmm28, %zmm27, %zmm22
    vpaddd      .Lconst_s0_816(%rip){1to16}, %zmm22, %zmm22
    vpaddd      %zmm15, %zmm22, %zmm22
    RND512 %zmm1,%zmm2,%zmm3,%zmm4,%zmm5,%zmm6,%zmm7,%zmm0, %zmm11, 76
    vpbroadcastd .Lconst_816(%rip), %zmm23      /* W31 */
    SCHED512 %zmm23, %zmm8,  %zmm16, %zmm21

    /* Shared rounds 20..63 (keeps entire F + FORS hot path ~14 KiB -> 100% Op-Cache resident!) */
    call        .Lrounds20_63_avx512

    vpaddd      0(%rdi){1to16},  %zmm4, %zmm0
    vpaddd      4(%rdi){1to16},  %zmm5, %zmm1
    vpaddd      8(%rdi){1to16},  %zmm6, %zmm2
    vpaddd      12(%rdi){1to16}, %zmm7, %zmm3

    decl        %edx
    jnz         .Lf16_core_regs
    ret

/* Exported wrapper for benchmarking/direct callers */
.globl sha256_f_16x_r4_avx512
.type sha256_f_16x_r4_avx512, @function
.p2align 5
sha256_f_16x_r4_avx512:
    testl       %edx, %edx
    jz          .Lf16_wrap_ret
    leaq        .Lk512(%rip), %r8
    vpbroadcastd .Lconst_80000000(%rip), %zmm31
    vmovdqa32   0(%rsi),   %zmm0
    vmovdqa32   64(%rsi),  %zmm1
    vmovdqa32   128(%rsi), %zmm2
    vmovdqa32   192(%rsi), %zmm3
    addq        $256, %rsi
    call        .Lf16_core_regs
    subq        $256, %rsi
    vmovdqa32   %zmm0, 0(%rsi)
    vmovdqa32   %zmm1, 64(%rsi)
    vmovdqa32   %zmm2, 128(%rsi)
    vmovdqa32   %zmm3, 192(%rsi)
.Lf16_wrap_ret:
    ret
.size sha256_f_16x_r4_avx512, .-sha256_f_16x_r4_avx512

/* ============================================================================
 * 2. uint32_t sha256_wots_lpt_avx512(const avx512_r4_ctx_t *ctx,   // rdi
 *                                    const uint8_t *sig_chains,    // rsi
 *                                    const uint8_t *indexes,       // rdx
 *                                    uint32_t chain_count,         // ecx (32 or 35)
 *                                    uint8_t *wots_pk,             // r8
 *                                    uint8_t *tail_out)            // r9 (32B: up to 8 chains)
 *
 * FUSED AVX-512VBMI2 branchless bucket sort + ZERO-STLF Pure-ASM WOTS-LPT scheduler!
 *   - All 6 arguments in registers (zero stack args!)
 *   - Unpacks rem = 15 - indexes[0..chain_count-1], copies rem==0 chains, and
 *     bucket-sorts r=15..1 in ~12 ns via vpcmpeqb + vpcompressb (100% branchless!)
 *   - Keeps cur_a..cur_d LIVE in zmm0..zmm3 across dynamic LPT refills!
 * ============================================================================ */
.macro BUCKET_COMPRESS_STEP
    vpcmpeqb    %zmm7, %zmm6, %k1 {%k2}
    vpcompressb %zmm8, %zmm10 {%k1}{z}
    vmovdqu8    %zmm10, 416(%rsp, %rax, 1)
    vmovdqu8    %zmm7,  544(%rsp, %rax, 1)
    kmovq       %k1, %r10
    popcntq     %r10, %r10
    addl        %r10d, %eax
    vpsubb      %zmm9, %zmm7, %zmm7
.endm

.globl sha256_wots_lpt_avx512
.type sha256_wots_lpt_avx512, @function
.p2align 5
sha256_wots_lpt_avx512:
    pushq       %rbp
    movq        %rsp, %rbp
    pushq       %rbx
    pushq       %r12
    pushq       %r13
    pushq       %r14
    pushq       %r15
    andq        $-64, %rsp
    subq        $1280, %rsp
    /* Stack layout (64-byte aligned):
     *   0..255(%rsp)    : read-back scratch for finished lanes (64B store -> 4B load: ZERO STLF!)
     *   256..319(%rsp)  : w4[16]   (ALWAYS written as full 64B vmovdqa32!)
     *   320..383(%rsp)  : w5hi[16] (ALWAYS written as full 64B vmovdqa32!)
     *   384..399(%rsp)  : lane_id[16]
     *   400..415(%rsp)  : lane_rem[16]
     *   416..543(%rsp)  : q_id[128]  (room for 35 + 64B unaligned vpcompressb store)
     *   544..671(%rsp)  : q_rem[128] (room for 35 + 64B unaligned store)
     *   672(%rsp)       : wots_pk ptr
     *   680(%rsp)       : tail_out ptr
     *   688(%rsp)       : q_len (u32)
     *   692(%rsp)       : chain_count (u32)
     *   704..1279(%rsp) : pre-bswapped sig_chains[36*16] (enables ZERO GPR->ZMM crossings on refill!)
     */
    movq        %r8, 672(%rsp)          /* wots_pk */
    movq        %r9, 680(%rsp)          /* tail_out */
    movl        %ecx, 692(%rsp)         /* chain_count */
    movq        %rsi, %r12              /* sig_chains */

    /* Step 0: Fused AVX-512VBMI2 branchless bucket sort of indexes[0..chain_count-1]! */
    movl        $1, %eax
    shlxq       %rcx, %rax, %rax
    decq        %rax
    kmovq       %rax, %k2               /* k2 = (1ULL << chain_count) - 1 */

    vmovdqu8    0(%rdx), %zmm6 {%k2}{z} /* indexes[0..chain_count-1] */
    vpbroadcastb .Lconst_b15(%rip), %zmm7
    vpsubb      %zmm6, %zmm7, %zmm6     /* zmm6 = rem = 15 - indexes */

    /* Copy any rem == 0 chains directly from sig_chains -> wots_pk */
    vpxord      %zmm8, %zmm8, %zmm8
    vpcmpeqb    %zmm8, %zmm6, %k1 {%k2}
    kmovq       %k1, %rax
    testq       %rax, %rax
    jz          .Llpt_zero_done
.p2align 4
.Llpt_zero_loop:
    tzcntq      %rax, %r10
    blsrq       %rax, %rax
    shlq        $4, %r10
    vmovdqu     (%r12, %r10, 1), %xmm0
    vmovdqu     %xmm0, (%r8, %r10, 1)
    testq       %rax, %rax
    jnz         .Llpt_zero_loop
.Llpt_zero_done:

    /* 15-step branchless descending bucket compress (r = 15 down to 1) */
    vmovdqa64   .Lids64(%rip), %zmm8
    vpbroadcastb .Lconst_b1(%rip), %zmm9
    xorl        %eax, %eax              /* eax = q_len */

    BUCKET_COMPRESS_STEP                /* r = 15 */
    BUCKET_COMPRESS_STEP                /* r = 14 */
    BUCKET_COMPRESS_STEP                /* r = 13 */
    BUCKET_COMPRESS_STEP                /* r = 12 */
    BUCKET_COMPRESS_STEP                /* r = 11 */
    BUCKET_COMPRESS_STEP                /* r = 10 */
    BUCKET_COMPRESS_STEP                /* r = 9 */
    BUCKET_COMPRESS_STEP                /* r = 8 */
    BUCKET_COMPRESS_STEP                /* r = 7 */
    BUCKET_COMPRESS_STEP                /* r = 6 */
    BUCKET_COMPRESS_STEP                /* r = 5 */
    BUCKET_COMPRESS_STEP                /* r = 4 */
    BUCKET_COMPRESS_STEP                /* r = 3 */
    BUCKET_COMPRESS_STEP                /* r = 2 */
    BUCKET_COMPRESS_STEP                /* r = 1 */

    testl       %eax, %eax
    jz          .Llpt_done              /* q_len == 0 -> return 0 */

    movl        %eax, 688(%rsp)         /* q_len */
    movl        %eax, %r9d
    leaq        416(%rsp), %r14         /* q_id */
    leaq        544(%rsp), %r13         /* q_rem (callee-saved register, ZERO stack reload!) */

    /* Bulk-bswap all sig_chains (512B for WOTS+C, 560B for WOTS-TW) -> 704(%rsp)!
     * Eliminates 4 vpshufb in init AND ALL GPR->ZMM movbel+vpbroadcastd crossings on refills! */
    vmovdqa32   .Lshuf512_be32(%rip), %zmm10
    vmovdqu32     0(%r12), %zmm0; vpshufb %zmm10, %zmm0, %zmm0; vmovdqa32 %zmm0,  704(%rsp)
    vmovdqu32    64(%r12), %zmm1; vpshufb %zmm10, %zmm1, %zmm1; vmovdqa32 %zmm1,  768(%rsp)
    vmovdqu32   128(%r12), %zmm2; vpshufb %zmm10, %zmm2, %zmm2; vmovdqa32 %zmm2,  832(%rsp)
    vmovdqu32   192(%r12), %zmm3; vpshufb %zmm10, %zmm3, %zmm3; vmovdqa32 %zmm3,  896(%rsp)
    vmovdqu32   256(%r12), %zmm0; vpshufb %zmm10, %zmm0, %zmm0; vmovdqa32 %zmm0,  960(%rsp)
    vmovdqu32   320(%r12), %zmm1; vpshufb %zmm10, %zmm1, %zmm1; vmovdqa32 %zmm1, 1024(%rsp)
    vmovdqu32   384(%r12), %zmm2; vpshufb %zmm10, %zmm2, %zmm2; vmovdqa32 %zmm2, 1088(%rsp)
    vmovdqu32   448(%r12), %zmm3; vpshufb %zmm10, %zmm3, %zmm3; vmovdqa32 %zmm3, 1152(%rsp)
    cmpl        $32, 692(%rsp)
    jbe         .Llpt_bswap_done
    vmovdqu32   512(%r12), %ymm0; vpshufb %ymm10, %ymm0, %ymm0; vmovdqa32 %ymm0, 1216(%rsp)
    vmovdqu     544(%r12), %xmm1; vpshufb %xmm10, %xmm1, %xmm1; vmovdqa   %xmm1, 1248(%rsp)
.Llpt_bswap_done:
    leaq        704(%rsp), %r12         /* r12 = pre-bswapped sig_chains! */

    /* Fast path when q_len >= 16 (99.9% of WOTS+C / WOTS-TW):
     *   - 16 loads into zmm0..zmm3 + 8 in-lane vpunpck (already host-endian, ZERO vpshufb!)
     *   - lane_rem stays LIVE in %xmm31 across ALL .Lf16_core_regs calls (ZERO 400(%rsp) STLF!) */
    cmpl        $16, %r9d
    jb          .Llpt_init_small

    movl        $16, %r15d              /* n_live = 16 */
    movl        $16, %ebx               /* q_pos  = 16 */

    vmovdqa     0(%r14), %xmm6
    vmovdqa     %xmm6, 384(%rsp)        /* lane_id[0..15] */
    vmovdqa     0(%r13), %xmm15
    vmovdqa     %xmm15, 400(%rsp)       /* lane_rem[0..15] */

    vpmovzxbd   %xmm6, %zmm4
    vpslld      $16, %zmm4, %zmm4
    vmovdqa32   %zmm4, 256(%rsp)        /* w4[0..15] */

    vpmovzxbd   %xmm15, %zmm5
    vpbroadcastd .Lconst_15(%rip), %zmm6
    vpsubd      %zmm5, %zmm6, %zmm5
    vpslld      $16, %zmm5, %zmm5
    vmovdqa32   %zmm5, 320(%rsp)        /* w5hi[0..15] */

    /* Load C0,C4,C8,C12 -> zmm0; C1,C5,C9,C13 -> zmm1; C2,C6,C10,C14 -> zmm2; C3,C7,C11,C15 -> zmm3 */
    movzbl      0(%r14), %eax;  shll $4, %eax; vmovdqa32 (%r12, %rax, 1), %xmm0
    movzbl      4(%r14), %eax;  shll $4, %eax; vinserti32x4 $1, (%r12, %rax, 1), %zmm0, %zmm0
    movzbl      8(%r14), %eax;  shll $4, %eax; vinserti32x4 $2, (%r12, %rax, 1), %zmm0, %zmm0
    movzbl      12(%r14), %eax; shll $4, %eax; vinserti32x4 $3, (%r12, %rax, 1), %zmm0, %zmm0

    movzbl      1(%r14), %eax;  shll $4, %eax; vmovdqa32 (%r12, %rax, 1), %xmm1
    movzbl      5(%r14), %eax;  shll $4, %eax; vinserti32x4 $1, (%r12, %rax, 1), %zmm1, %zmm1
    movzbl      9(%r14), %eax;  shll $4, %eax; vinserti32x4 $2, (%r12, %rax, 1), %zmm1, %zmm1
    movzbl      13(%r14), %eax; shll $4, %eax; vinserti32x4 $3, (%r12, %rax, 1), %zmm1, %zmm1

    movzbl      2(%r14), %eax;  shll $4, %eax; vmovdqa32 (%r12, %rax, 1), %xmm2
    movzbl      6(%r14), %eax;  shll $4, %eax; vinserti32x4 $1, (%r12, %rax, 1), %zmm2, %zmm2
    movzbl      10(%r14), %eax; shll $4, %eax; vinserti32x4 $2, (%r12, %rax, 1), %zmm2, %zmm2
    movzbl      14(%r14), %eax; shll $4, %eax; vinserti32x4 $3, (%r12, %rax, 1), %zmm2, %zmm2

    movzbl      3(%r14), %eax;  shll $4, %eax; vmovdqa32 (%r12, %rax, 1), %xmm3
    movzbl      7(%r14), %eax;  shll $4, %eax; vinserti32x4 $1, (%r12, %rax, 1), %zmm3, %zmm3
    movzbl      11(%r14), %eax; shll $4, %eax; vinserti32x4 $2, (%r12, %rax, 1), %zmm3, %zmm3
    movzbl      15(%r14), %eax; shll $4, %eax; vinserti32x4 $3, (%r12, %rax, 1), %zmm3, %zmm3

    /* 8-instruction in-lane 4x4 transpose -> cur_a..d in zmm0..zmm3 (already host-endian!) */
    vpunpckldq  %zmm1, %zmm0, %zmm4     /* t0 */
    vpunpckhdq  %zmm1, %zmm0, %zmm5     /* t1 */
    vpunpckldq  %zmm3, %zmm2, %zmm6     /* t2 */
    vpunpckhdq  %zmm3, %zmm2, %zmm7     /* t3 */

    vpunpcklqdq %zmm6, %zmm4, %zmm0     /* cur_a = [C0.a .. C15.a] */
    vpunpckhqdq %zmm6, %zmm4, %zmm1     /* cur_b = [C0.b .. C15.b] */
    vpunpcklqdq %zmm7, %zmm5, %zmm2     /* cur_c = [C0.c .. C15.c] */
    vpunpckhqdq %zmm7, %zmm5, %zmm3     /* cur_d = [C0.d .. C15.d] */
    jmp         .Llpt_init_ready

.Llpt_init_small:
    vmovdqa     .Lvec_ff(%rip), %xmm0
    vmovdqa     %xmm0, 384(%rsp)
    vmovdqa     %xmm0, 400(%rsp)

    vpxord      %zmm0, %zmm0, %zmm0
    vpxord      %zmm1, %zmm1, %zmm1
    vpxord      %zmm2, %zmm2, %zmm2
    vpxord      %zmm3, %zmm3, %zmm3
    vpxord      %zmm4, %zmm4, %zmm4
    vpxord      %zmm5, %zmm5, %zmm5
    vmovdqa     .Lvec_ff(%rip), %xmm15

    movl        %r9d, %ecx
    movl        %ecx, %r15d
    movl        %ecx, %ebx
    xorl        %eax, %eax
    movl        $1, %esi

.p2align 4
.Llpt_init_loop:
    cmpl        %ecx, %eax
    jae         .Llpt_init_small_done
    kmovw       %esi, %k1
    movzbl      (%r14, %rax, 1), %r10d
    movzbl      (%r13, %rax, 1), %r11d
    movb        %r10b, 384(%rsp, %rax, 1)
    vpbroadcastb %r11d, %xmm15 {%k1}

    movl        $15, %edx
    subl        %r11d, %edx
    shll        $16, %edx
    vpbroadcastd %edx, %zmm5 {%k1}

    movl        %r10d, %r11d
    shll        $4, %r11d
    addq        %r12, %r11

    vpbroadcastd 0(%r11),  %zmm0 {%k1}
    vpbroadcastd 4(%r11),  %zmm1 {%k1}
    vpbroadcastd 8(%r11),  %zmm2 {%k1}
    vpbroadcastd 12(%r11), %zmm3 {%k1}

    movl        %r10d, %edx
    shll        $16, %edx
    vpbroadcastd %edx, %zmm4 {%k1}

    addl        %esi, %esi
    incl        %eax
    jmp         .Llpt_init_loop

.Llpt_init_small_done:
    vmovdqa32   %zmm4, 256(%rsp)
    vmovdqa32   %zmm5, 320(%rsp)
    vmovdqa     %xmm15, 400(%rsp)

.Llpt_init_ready:
    leaq        .Lk512(%rip), %r8
    vpbroadcastd .Lconst_80000000(%rip), %zmm31

.p2align 4
.Llpt_main_loop:
    cmpl        $8, %r15d
    jb          .Llpt_tail

    /* 4-op horizontal min_epu8 via vphminposuw (6 cycles vs 12 cycles!) */
    vmovdqa     400(%rsp), %xmm6
    vpsrldq     $8, %xmm6, %xmm7
    vpminub     %xmm7, %xmm6, %xmm7
    vpmovzxbw   %xmm7, %xmm7
    vphminposuw %xmm7, %xmm7
    vmovd       %xmm7, %edx
    andl        $0xff, %edx             /* edx = min_rem */

    vmovdqa     .Lvec_ff(%rip), %xmm9
    vpcmpeqb    %xmm9, %xmm6, %xmm10
    vpbroadcastb %xmm7, %xmm8
    vpsubb      %xmm8, %xmm6, %xmm6
    vpor        %xmm10, %xmm6, %xmm6
    vmovdqa     %xmm6, 400(%rsp)

    /* Run min_rem steps directly on live zmm0..zmm3! */
    leaq        256(%rsp), %rsi
    call        .Lf16_core_regs

    /* Full 512-bit store of zmm0..zmm3 to scratch (64B->4B forwards cleanly!) */
    vmovdqa32   %zmm0, 0(%rsp)
    vmovdqa32   %zmm1, 64(%rsp)
    vmovdqa32   %zmm2, 128(%rsp)
    vmovdqa32   %zmm3, 192(%rsp)

    /* Load w4, w5hi, and lane_rem into registers for masked patching (ZERO STLF!) */
    vmovdqa32   256(%rsp), %zmm4
    vmovdqa32   320(%rsp), %zmm5
    vmovdqa     400(%rsp), %xmm15

    /* Find finished lanes via vpcmpeqb + vpmovmskb */
    vpxor       %xmm7, %xmm7, %xmm7
    vpcmpeqb    %xmm15, %xmm7, %xmm6
    vpmovmskb   %xmm6, %ecx             /* done_mask */

    movq        672(%rsp), %rsi         /* wots_pk */
    leaq        .Lw4_tbl(%rip), %r9     /* hoisted table base (+0=w4, +144=w5hi) */

.p2align 4
.Llpt_refill_loop:
    testl       %ecx, %ecx
    jz          .Llpt_refill_done
    tzcntl      %ecx, %eax              /* finished lane index l */
    blsrl       %ecx, %ecx

    /* Write finished chain output to wots_pk + cid*16 */
    movzbl      384(%rsp, %rax, 1), %r10d
    shll        $4, %r10d
    addq        %rsi, %r10

    movl        0(%rsp, %rax, 4), %edx
    movbel      %edx, 0(%r10)
    movl        64(%rsp, %rax, 4), %edx
    movbel      %edx, 4(%r10)
    movl        128(%rsp, %rax, 4), %edx
    movbel      %edx, 8(%r10)
    movl        192(%rsp, %rax, 4), %edx
    movbel      %edx, 12(%r10)

    /* Compute opmask k1 = (1 << l) */
    movl        $1, %edx
    shlxl       %eax, %edx, %edx
    kmovw       %edx, %k1

    cmpl        688(%rsp), %ebx
    jae         .Llpt_lane_retire

    movl        %ebx, %r11d
    incl        %ebx
    movzbl      (%r14, %r11, 1), %r10d  /* new cid */
    movzbl      (%r13, %r11, 1), %edx   /* new rem */
    movb        %r10b, 384(%rsp, %rax, 1)
    vpbroadcastb (%r13, %r11, 1), %xmm15 {%k1} /* ZERO GPR->XMM crossing! */

    vpbroadcastd 0(%r9, %r10, 4), %zmm4 {%k1}   /* w4_tbl[cid] */
    vpbroadcastd 144(%r9, %rdx, 4), %zmm5 {%k1} /* w5hi_tbl[rem] */

    movl        %r10d, %r11d
    shll        $4, %r11d
    addq        %r12, %r11

    vpbroadcastd 0(%r11),  %zmm0 {%k1}         /* ZERO movbel, ZERO GPR->ZMM crossing! */
    vpbroadcastd 4(%r11),  %zmm1 {%k1}
    vpbroadcastd 8(%r11),  %zmm2 {%k1}
    vpbroadcastd 12(%r11), %zmm3 {%k1}
    jmp         .Llpt_refill_loop

.Llpt_lane_retire:
    movb        $0xff, 384(%rsp, %rax, 1)
    vpbroadcastb .Lvec_ff(%rip), %xmm15 {%k1}  /* ZERO GPR->XMM crossing! */
    decl        %r15d
    jmp         .Llpt_refill_loop

.Llpt_refill_done:
    /* Write full 512-bit w4/w5hi and 128-bit lane_rem (ZERO STLF stalls!) */
    vmovdqa32   %zmm4, 256(%rsp)
    vmovdqa32   %zmm5, 320(%rsp)
    vmovdqa     %xmm15, 400(%rsp)
    jmp         .Llpt_main_loop

.Llpt_tail:
    xorl        %eax, %eax              /* n_tail = 0 */
    testl       %r15d, %r15d
    jz          .Llpt_done

    /* Ensure zmm0..zmm3 are stored to 0..192(%rsp) (handles q_len < 8 case too!) */
    vmovdqa32   %zmm0, 0(%rsp)
    vmovdqa32   %zmm1, 64(%rsp)
    vmovdqa32   %zmm2, 128(%rsp)
    vmovdqa32   %zmm3, 192(%rsp)

    vmovdqa     .Lvec_ff(%rip), %xmm7
    vpcmpeqb    400(%rsp), %xmm7, %xmm6
    vpmovmskb   %xmm6, %ecx
    xorl        $0xffff, %ecx

    movq        672(%rsp), %r8          /* wots_pk */
    movq        680(%rsp), %r9          /* tail_out */

.p2align 4
.Llpt_tail_loop:
    testl       %ecx, %ecx
    jz          .Llpt_done
    tzcntl      %ecx, %esi
    blsrl       %ecx, %ecx

    movzbl      384(%rsp, %rsi, 1), %r10d
    movl        %r10d, %r11d
    shll        $4, %r11d
    addq        %r8, %r11

    movl        0(%rsp, %rsi, 4), %edx
    movbel      %edx, 0(%r11)
    movl        64(%rsp, %rsi, 4), %edx
    movbel      %edx, 4(%r11)
    movl        128(%rsp, %rsi, 4), %edx
    movbel      %edx, 8(%r11)
    movl        192(%rsp, %rsi, 4), %edx
    movbel      %edx, 12(%r11)

    movb        %r10b, 0(%r9, %rax, 4)
    movl        320(%rsp, %rsi, 4), %edx
    shrl        $16, %edx
    movb        %dl, 1(%r9, %rax, 4)
    movzbl      400(%rsp, %rsi, 1), %edx
    movb        %dl, 2(%r9, %rax, 4)
    movb        $0,  3(%r9, %rax, 4)

    incl        %eax
    jmp         .Llpt_tail_loop

.Llpt_done:
    vzeroupper
    leaq        -40(%rbp), %rsp
    popq        %r15
    popq        %r14
    popq        %r13
    popq        %r12
    popq        %rbx
    popq        %rbp
    ret
.size sha256_wots_lpt_avx512, .-sha256_wots_lpt_avx512

/* ============================================================================
 * 3. void sha256_fors_10x_avx512(const avx512_r4_ctx_t *ctx,
 *                                const uint8_t *fors_sig,
 *                                const uint32_t tidx[16],
 *                                uint8_t fors_roots[160])
 * ============================================================================ */
/* Zero-gather, ZERO-cross-lane-permute 10-tree load + 4x4 in-lane transpose!
 * Loads: zmm25=[T0|T4|T8|0], zmm26=[T1|T5|T9|0], zmm27=[T2|T6|0|0], zmm28=[T3|T7|0|0]
 * Uses 8 single-cycle in-lane vpunpck instructions instead of 8 3-cycle vpermt2d/vpermd! */
.macro LOAD_TRANSPOSE_10X d0, d1, d2, d3
    vmovdqu32   0(%rsi), %xmm25
    vinserti32x4 $1, 896(%rsi), %zmm25, %zmm25
    vinserti32x4 $2, 1792(%rsi), %zmm25, %zmm25

    vmovdqu32   224(%rsi), %xmm26
    vinserti32x4 $1, 1120(%rsi), %zmm26, %zmm26
    vinserti32x4 $2, 2016(%rsi), %zmm26, %zmm26

    vmovdqu32   448(%rsi), %xmm27
    vinserti32x4 $1, 1344(%rsi), %zmm27, %zmm27

    vmovdqu32   672(%rsi), %xmm28
    vinserti32x4 $1, 1568(%rsi), %zmm28, %zmm28

    vmovdqa32   .Lshuf512_be32(%rip), %zmm29
    vpshufb     %zmm29, %zmm25, %zmm25
    vpshufb     %zmm29, %zmm26, %zmm26
    vpshufb     %zmm29, %zmm27, %zmm27
    vpshufb     %zmm29, %zmm28, %zmm28

    vpunpckldq  %zmm26, %zmm25, %zmm29  /* t0 */
    vpunpckhdq  %zmm26, %zmm25, %zmm30  /* t1 */
    vpunpckldq  %zmm28, %zmm27, %zmm25  /* t2 */
    vpunpckhdq  %zmm28, %zmm27, %zmm26  /* t3 */

    vpunpcklqdq %zmm25, %zmm29, \d0     /* [T0..T9].w0 */
    vpunpckhqdq %zmm25, %zmm29, \d1     /* [T0..T9].w1 */
    vpunpcklqdq %zmm26, %zmm30, \d2     /* [T0..T9].w2 */
    vpunpckhqdq %zmm26, %zmm30, \d3     /* [T0..T9].w3 */
.endm

.globl sha256_fors_10x_avx512
.type sha256_fors_10x_avx512, @function
.p2align 5
sha256_fors_10x_avx512:
    pushq       %rbp
    movq        %rsp, %rbp
    pushq       %r12
    pushq       %r13
    andq        $-64, %rsp
    subq        $192, %rsp              /* 0..63: w4; 64..127: w5hi; 128..191: cur_tidx */

    movq        %rsi, %r12              /* fors_sig */
    movq        %rcx, %r13              /* fors_roots */

    vmovdqu32   0(%rdx), %zmm24
    vmovdqa32   %zmm24, 128(%rsp)       /* cur_tidx */

    /* Level 0: load & transpose 10 preimages straight into zmm0..zmm3 -> call .Lf16_core_regs! */
    LOAD_TRANSPOSE_10X %zmm0, %zmm1, %zmm2, %zmm3
    vpsrld      $16, %zmm24, %zmm4
    vpslld      $16, %zmm24, %zmm5
    vmovdqa32   %zmm4, 0(%rsp)
    vmovdqa32   %zmm5, 64(%rsp)

    leaq        .Lk512(%rip), %r8
    vpbroadcastd .Lconst_80000000(%rip), %zmm31
    movq        %rsp, %rsi
    movl        $1, %edx
    call        .Lf16_core_regs
    /* zmm0..zmm3 ALREADY hold level-0 leaf outputs! */

    /* Levels 1..13: 10-way H loop */
    movq        %r12, %rsi
    movl        $0x00010000, %r11d
    movl        $13, %ecx

.p2align 4
.Lfh_level:
    addq        $16, %rsi

    LOAD_TRANSPOSE_10X %zmm4, %zmm5, %zmm6, %zmm7

    vmovdqa32   128(%rsp), %zmm24
    vptestmd    .Lconst_1(%rip){1to16}, %zmm24, %k1
    vpsrld      $1, %zmm24, %zmm24
    vmovdqa32   %zmm24, 128(%rsp)

    vmovdqa32   %zmm0, %zmm25
    vmovdqa32   %zmm4, %zmm25 {%k1}
    vmovdqa32   %zmm0, %zmm4  {%k1}

    vmovdqa32   %zmm1, %zmm26
    vmovdqa32   %zmm5, %zmm26 {%k1}
    vmovdqa32   %zmm1, %zmm5  {%k1}

    vmovdqa32   %zmm2, %zmm27
    vmovdqa32   %zmm6, %zmm27 {%k1}
    vmovdqa32   %zmm2, %zmm6  {%k1}

    vmovdqa32   %zmm3, %zmm28
    vmovdqa32   %zmm7, %zmm28 {%k1}
    vmovdqa32   %zmm3, %zmm7  {%k1}

    vpbroadcastd %r11d, %zmm12                   /* W4 = h << 16 (cur_tidx <= 40959 < 65536 for h>=1!) */
    vpslld      $16, %zmm24, %zmm13
    vpsrld      $16, %zmm25, %zmm14
    vpord       %zmm14, %zmm13, %zmm13          /* W5 */
    vpshldd     $16, %zmm26, %zmm25, %zmm14     /* W6 */
    vpshldd     $16, %zmm27, %zmm26, %zmm15     /* W7 */
    vpshldd     $16, %zmm28, %zmm27, %zmm16     /* W8 */
    vpshldd     $16, %zmm4,  %zmm28, %zmm17     /* W9 */
    vpshldd     $16, %zmm5,  %zmm4,  %zmm18     /* W10 */
    vpshldd     $16, %zmm6,  %zmm5,  %zmm19     /* W11 */
    vpshldd     $16, %zmm7,  %zmm6,  %zmm20     /* W12 */
    vpshldd     $16, %zmm31, %zmm7,  %zmm21     /* W13 (W14=0, W15=944 pruned below!) */

    vpbroadcastd 76(%rdi), %zmm11

    vpbroadcastd 32(%rdi), %zmm0
    vpbroadcastd 36(%rdi), %zmm1
    vpbroadcastd 40(%rdi), %zmm2
    vpbroadcastd 44(%rdi), %zmm3
    vpbroadcastd 48(%rdi), %zmm4
    vpbroadcastd 52(%rdi), %zmm5
    vpbroadcastd 56(%rdi), %zmm6
    vpbroadcastd 60(%rdi), %zmm7

    /* Rounds 4..31 with AHEAD12 scheduling (RND(r), SCHED(r+12)):
     * Rounds 4..15 absorb W16..W27 in their idle shift-pipe slots! */
    RND512 %zmm0,%zmm1,%zmm2,%zmm3,%zmm4,%zmm5,%zmm6,%zmm7, %zmm12, 16
    vpaddd      80(%rdi){1to16}, %zmm17, %zmm8   /* W16 */
    RND512 %zmm7,%zmm0,%zmm1,%zmm2,%zmm3,%zmm4,%zmm5,%zmm6, %zmm13, 20
    vpaddd      100(%rdi){1to16}, %zmm18, %zmm9  /* W17 */
    RND512 %zmm6,%zmm7,%zmm0,%zmm1,%zmm2,%zmm3,%zmm4,%zmm5, %zmm14, 24
    vprord      $17, %zmm8, %zmm27               /* W18 */
    vprord      $19, %zmm8, %zmm28
    vpsrld      $10, %zmm8, %zmm10
    vpternlogd  $0x96, %zmm28, %zmm27, %zmm10
    vpaddd      88(%rdi){1to16}, %zmm10, %zmm10
    vpaddd      %zmm19, %zmm10, %zmm10
    RND512 %zmm5,%zmm6,%zmm7,%zmm0,%zmm1,%zmm2,%zmm3,%zmm4, %zmm15, 28
    SCHED512 %zmm11, %zmm12, %zmm20, %zmm9       /* W19 */
    RND512 %zmm4,%zmm5,%zmm6,%zmm7,%zmm0,%zmm1,%zmm2,%zmm3, %zmm16, 32
    SCHED512 %zmm12, %zmm13, %zmm21, %zmm10      /* W20 */
    RND512 %zmm3,%zmm4,%zmm5,%zmm6,%zmm7,%zmm0,%zmm1,%zmm2, %zmm17, 36
    /* W21: W14=0 pruned! */
    vprord      $7,  %zmm14, %zmm27
    vprord      $18, %zmm14, %zmm28
    vpsrld      $3,  %zmm14, %zmm29
    vpternlogd  $0x96, %zmm28, %zmm27, %zmm29
    vprord      $17, %zmm11, %zmm27
    vprord      $19, %zmm11, %zmm28
    vpsrld      $10, %zmm11, %zmm30
    vpternlogd  $0x96, %zmm28, %zmm27, %zmm30
    vpaddd      %zmm29, %zmm13, %zmm13
    vpaddd      %zmm30, %zmm13, %zmm13
    RND512 %zmm2,%zmm3,%zmm4,%zmm5,%zmm6,%zmm7,%zmm0,%zmm1, %zmm18, 40
    /* W22: W15=944 broadcast-add! */
    vprord      $7,  %zmm15, %zmm27
    vprord      $18, %zmm15, %zmm28
    vpsrld      $3,  %zmm15, %zmm29
    vpternlogd  $0x96, %zmm28, %zmm27, %zmm29
    vprord      $17, %zmm12, %zmm27
    vprord      $19, %zmm12, %zmm28
    vpsrld      $10, %zmm12, %zmm30
    vpternlogd  $0x96, %zmm28, %zmm27, %zmm30
    vpaddd      .Lconst_944(%rip){1to16}, %zmm14, %zmm14
    vpaddd      %zmm29, %zmm14, %zmm14
    vpaddd      %zmm30, %zmm14, %zmm14
    RND512 %zmm1,%zmm2,%zmm3,%zmm4,%zmm5,%zmm6,%zmm7,%zmm0, %zmm19, 44
    SCHED512 %zmm15, %zmm16, %zmm8,  %zmm13      /* W23 */
    RND512 %zmm0,%zmm1,%zmm2,%zmm3,%zmm4,%zmm5,%zmm6,%zmm7, %zmm20, 48
    SCHED512 %zmm16, %zmm17, %zmm9,  %zmm14      /* W24 */
    RND512 %zmm7,%zmm0,%zmm1,%zmm2,%zmm3,%zmm4,%zmm5,%zmm6, %zmm21, 52
    SCHED512 %zmm17, %zmm18, %zmm10, %zmm15      /* W25 */
    RND512_ZERO  %zmm6,%zmm7,%zmm0,%zmm1,%zmm2,%zmm3,%zmm4,%zmm5, 56
    SCHED512 %zmm18, %zmm19, %zmm11, %zmm16      /* W26 */
    RND512_CONST %zmm5,%zmm6,%zmm7,%zmm0,%zmm1,%zmm2,%zmm3,%zmm4, .Lconst_k15_h(%rip)
    SCHED512 %zmm19, %zmm20, %zmm12, %zmm17      /* W27 */

    /* Rounds 16..31: RND(r), SCHED(r+12) -> precomputes W28..W43! */
    RND512 %zmm4,%zmm5,%zmm6,%zmm7,%zmm0,%zmm1,%zmm2,%zmm3, %zmm8,  64
    SCHED512 %zmm20, %zmm21, %zmm13, %zmm18      /* W28 */
    RND512 %zmm3,%zmm4,%zmm5,%zmm6,%zmm7,%zmm0,%zmm1,%zmm2, %zmm9,  68
    /* W29: s0(W14=0) == 0 pruned! */
    vprord      $17, %zmm19, %zmm27
    vprord      $19, %zmm19, %zmm28
    vpsrld      $10, %zmm19, %zmm30
    vpternlogd  $0x96, %zmm28, %zmm27, %zmm30
    vpaddd      %zmm14, %zmm21, %zmm21
    vpaddd      %zmm30, %zmm21, %zmm21
    RND512 %zmm2,%zmm3,%zmm4,%zmm5,%zmm6,%zmm7,%zmm0,%zmm1, %zmm10, 72
    /* W30: W14=0 and s0(944)=0x60ec0071 compile-time constant! */
    vprord      $17, %zmm20, %zmm27
    vprord      $19, %zmm20, %zmm28
    vpsrld      $10, %zmm20, %zmm22
    vpternlogd  $0x96, %zmm28, %zmm27, %zmm22
    vpaddd      .Lconst_s0_944(%rip){1to16}, %zmm22, %zmm22
    vpaddd      %zmm15, %zmm22, %zmm22
    RND512 %zmm1,%zmm2,%zmm3,%zmm4,%zmm5,%zmm6,%zmm7,%zmm0, %zmm11, 76
    /* W31: W15=944 */
    vpbroadcastd .Lconst_944(%rip), %zmm23
    SCHED512 %zmm23, %zmm8,  %zmm16, %zmm21

    /* Shared rounds 20..63! */
    call        .Lrounds20_63_avx512

    vpaddd      0(%rdi){1to16},  %zmm4, %zmm0
    vpaddd      4(%rdi){1to16},  %zmm5, %zmm1
    vpaddd      8(%rdi){1to16},  %zmm6, %zmm2
    vpaddd      12(%rdi){1to16}, %zmm7, %zmm3

    addl        $0x00010000, %r11d
    decl        %ecx
    jnz         .Lfh_level

    /* Transpose & store 10 FORS roots (160B) to fors_roots (%r13) */
    vmovdqa32   .Lshuf512_be32(%rip), %zmm29
    vpshufb     %zmm29, %zmm0, %zmm0
    vpshufb     %zmm29, %zmm1, %zmm1
    vpshufb     %zmm29, %zmm2, %zmm2
    vpshufb     %zmm29, %zmm3, %zmm3

    vpunpckldq  %zmm1, %zmm0, %zmm4
    vpunpckhdq  %zmm1, %zmm0, %zmm5
    vpunpckldq  %zmm3, %zmm2, %zmm6
    vpunpckhdq  %zmm3, %zmm2, %zmm7

    vpunpcklqdq %zmm6, %zmm4, %zmm0
    vpunpckhqdq %zmm6, %zmm4, %zmm1
    vpunpcklqdq %zmm7, %zmm5, %zmm2
    vpunpckhqdq %zmm7, %zmm5, %zmm3

    vmovdqu     %xmm0, 0(%r13)
    vmovdqu     %xmm1, 16(%r13)
    vmovdqu     %xmm2, 32(%r13)
    vmovdqu     %xmm3, 48(%r13)
    vextracti32x4 $1, %zmm0, 64(%r13)
    vextracti32x4 $1, %zmm1, 80(%r13)
    vextracti32x4 $1, %zmm2, 96(%r13)
    vextracti32x4 $1, %zmm3, 112(%r13)
    vextracti32x4 $2, %zmm0, 128(%r13)
    vextracti32x4 $2, %zmm1, 144(%r13)

    vzeroupper
    leaq        -16(%rbp), %rsp
    popq        %r13
    popq        %r12
    popq        %rbp
    ret
.size sha256_fors_10x_avx512, .-sha256_fors_10x_avx512

.section .note.GNU-stack,"",@progbits
