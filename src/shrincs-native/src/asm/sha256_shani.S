/*
 * Hand-written x86-64 SHA-NI assembly kernels for SHRINCS verification.
 *
 * Kernels:
 *   1. sha256_compress_shani      : multi-block SHA-256 compression
 *   2. sha256_precomp_r4_shani    : precompute SHA-NI (st0, st1) after rounds 0..3
 *   3. sha256_wots_chain1_shani   : 1-way WOTS F-chain (rounds 0..3 skipped, XMM-resident loop)
 *   4. sha256_wots_chain2_shani   : 2-way interleaved WOTS F-chains (rounds 0..3 skipped, 0 spills)
 *   5. sha256_h_1x_shani          : specialized 1-block H (54B payload)
 *   6. sha256_h_2x_shani          : 2-way interleaved 1-block H (for FORS)
 *   7. sha256_f_2x_shani          : 2-way interleaved 1-block F (for FORS leaves)
 *   8. sha256_h_grind_shani       : specialized 1-block H_grind (52B payload)
 */

.section .rodata
.p2align 6
.Lsha256_k:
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
.Lshuf_be32:
    .byte 3,2,1,0, 7,6,5,4, 11,10,9,8, 15,14,13,12

/* abcd=[A,B,C,D] (host u32) -> MSG1 payload [0, A>>16, (A<<16)|(B>>16), (B<<16)|(C>>16)] */
.p2align 4
.Lshuf_abcd_to_msg1:
    .byte 0x80,0x80,0x80,0x80, 2,3,0x80,0x80, 6,7,0,1, 10,11,4,5

/* abcd=[A,B,C,D] (host u32) -> MSG2 payload [(C<<16)|(D>>16), D<<16, 0, 0] */
.p2align 4
.Lshuf_abcd_to_msg2:
    .byte 14,15,8,9, 0x80,0x80,12,13, 0x80,0x80,0x80,0x80, 0x80,0x80,0x80,0x80

/* Direct st0=[F,E,B,A] & st1=[H,G,D,C] -> MSG1/MSG2 shuffles (skips pshufd+pblendw!) */
.p2align 4
.Lshuf_st0_to_m1:
    .byte 0x80,0x80,0x80,0x80, 14,15,0x80,0x80, 10,11,12,13, 0x80,0x80,8,9

.p2align 4
.Lshuf_st1_to_m1:
    .byte 0x80,0x80,0x80,0x80, 0x80,0x80,0x80,0x80, 0x80,0x80,0x80,0x80, 14,15,0x80,0x80

.p2align 4
.Lshuf_st1_to_m2l:
    .byte 10,11,12,13, 0x80,0x80,8,9, 0x80,0x80,0x80,0x80, 0x80,0x80,0x80,0x80

/* Padding for F: W9 |= 0x8000 */
.p2align 4
.Lf_pad_msg2:
    .long 0x00000000, 0x00008000, 0x00000000, 0x00000000

/* Constant MSG3 for F: [0, 0, 0, 816] */
.p2align 4
.Lf_msg3:
    .long 0x00000000, 0x00000000, 0x00000000, 0x00000330

/* H-block (54B) byte-shuffle masks for 16-byte big-endian L/R nodes */
.p2align 4
.Lshuf_h_lo:
    .byte 0x80,0x80,0x80,0x80, 1,0,0x80,0x80, 5,4,3,2, 9,8,7,6

.p2align 4
.Lshuf_h_hi:
    .byte 13,12,11,10, 0x80,0x80,15,14, 0x80,0x80,0x80,0x80, 0x80,0x80,0x80,0x80

.p2align 4
.Lh_pad_msg3:
    .long 0x00000000, 0x00008000, 0x00000000, 0x000003b0

.p2align 4
.Lsha256_iv_st0:
    /* [F, E, B, A] = [0x9b05688c, 0x510e527f, 0xbb67ae85, 0x6a09e667] */
    .long 0x9b05688c, 0x510e527f, 0xbb67ae85, 0x6a09e667

.p2align 4
.Lsha256_iv_st1:
    /* [H, G, D, C] = [0x5be0cd19, 0x1f83d9ab, 0xa54ff53a, 0x3c6ef372] */
    .long 0x5be0cd19, 0x1f83d9ab, 0xa54ff53a, 0x3c6ef372

/* H_grind (52B) masks for host-u32 [D0,D1,D2,D3] and [D4,D5,D6,D7] */
.p2align 4
.Lshuf_g_m0:
    .byte 0x80,0x80,0x80,0x80, 0x80,0x80,0x80,0x80, 2,3,0x80,0x80, 6,7,0,1

.p2align 4
.Lshuf_g_m1a:
    .byte 10,11,4,5, 14,15,8,9, 0x80,0x80,12,13, 0x80,0x80,0x80,0x80

.p2align 4
.Lg_pad_msg3:
    .long 0x00000000, 0x80000000, 0x00000000, 0x000003a0

.p2align 4
.Lsf_outer_msg3:
    .long 0x00000000, 0x00000000, 0x00000000, 0x00000248

.p2align 4
.Lsl_outer_msg0:
    .long 0x00000000, 0x80000000, 0x00000000, 0x00000000

.p2align 4
.Lmask_adrs9:
    .byte 0xff,0xff,0xff,0xff, 0xff,0xff,0xff,0xff, 0xff,0x00,0x00,0x00, 0x00,0x00,0x00,0x00

.p2align 4
.Ladrs_xmss_type:
    .byte 0x00,0x00,0x00,0x00, 0x00,0x00,0x00,0x00, 0x00,0x02,0x00,0x00, 0x00,0x00,0x00,0x00

.p2align 4
.Lsl_outer_msg3:
    .long 0x00000000, 0x00000000, 0x00000000, 0x00000220

.text

/* ============================================================================
 * Macros for 1-way SHA-NI rounds (st0=xmm1, st1=xmm2, m0..m3=xmm4..xmm7, tmp=xmm8, K=r8)
 * ============================================================================ */

/* Standard 4 rounds + Algebraic-Split sha256msg2 (palignr OFF critical path -> -2.24 ns/blk on Zen 5!)
 * Exploits exact linearity of sha256msg2 in lane 3:
 *   ((x3 + y0) + s1(res1)) == ((x3 + s1(res1)) + y0) mod 2^32
 * so psrldq($4, m_prev) is added to m_next 10 cycles early, sha256msg2 fires the
 * instant m_cur arrives, and pslldq($12, m_cur) is added to lane 3 after! */
.macro SHANI_1X_BODY k_off, m_cur, m_next, m_prev
    movdqa      \m_prev, %xmm8
    psrldq      $4, %xmm8
    paddd       %xmm8, \m_next
    movdqa      \m_cur, %xmm8
    pslldq      $12, %xmm8
    sha256msg2  \m_cur, \m_next
    paddd       %xmm8, \m_next
    movdqa      \m_cur, %xmm0
    paddd       \k_off(%r8), %xmm0
    sha256rnds2 %xmm1, %xmm2
    pshufd      $0x0e, %xmm0, %xmm0
    sha256rnds2 %xmm2, %xmm1
    sha256msg1  \m_cur, \m_prev
.endm

/* Rounds 52..55 and 56..59: finish m_next with algebraic-split sha256msg2, no msg1 needed */
.macro SHANI_1X_TAIL k_off, m_cur, m_next, m_prev
    movdqa      \m_prev, %xmm8
    psrldq      $4, %xmm8
    paddd       %xmm8, \m_next
    movdqa      \m_cur, %xmm8
    pslldq      $12, %xmm8
    sha256msg2  \m_cur, \m_next
    paddd       %xmm8, \m_next
    movdqa      \m_cur, %xmm0
    paddd       \k_off(%r8), %xmm0
    sha256rnds2 %xmm1, %xmm2
    pshufd      $0x0e, %xmm0, %xmm0
    sha256rnds2 %xmm2, %xmm1
.endm

/* Execute rounds 4..47, with internal entry point at round 8 for overlapped outer block 0! */
.macro SHANI_1X_ROUNDS_4_TO_7
    /* Rounds 4-7 */
    movdqa      %xmm5, %xmm0
    paddd       16(%r8), %xmm0
    sha256rnds2 %xmm1, %xmm2
    sha256msg1  %xmm5, %xmm4
    pshufd      $0x0e, %xmm0, %xmm0
    sha256rnds2 %xmm2, %xmm1
.endm

.macro SHANI_1X_ROUNDS_8_TO_47
    /* Rounds 8-11 */
    movdqa      %xmm6, %xmm0
    paddd       32(%r8), %xmm0
    sha256rnds2 %xmm1, %xmm2
    sha256msg1  %xmm6, %xmm5
    pshufd      $0x0e, %xmm0, %xmm0
    sha256rnds2 %xmm2, %xmm1

    /* Rounds 12-15 (algebraic-split sha256msg2) */
    movdqa      %xmm6, %xmm8
    psrldq      $4, %xmm8
    paddd       %xmm8, %xmm4
    movdqa      %xmm7, %xmm8
    pslldq      $12, %xmm8
    sha256msg2  %xmm7, %xmm4
    paddd       %xmm8, %xmm4
    movdqa      %xmm7, %xmm0
    paddd       48(%r8), %xmm0
    sha256rnds2 %xmm1, %xmm2
    pshufd      $0x0e, %xmm0, %xmm0
    sha256rnds2 %xmm2, %xmm1
    sha256msg1  %xmm7, %xmm6

    SHANI_1X_BODY  64, %xmm4, %xmm5, %xmm7
    SHANI_1X_BODY  80, %xmm5, %xmm6, %xmm4
    SHANI_1X_BODY  96, %xmm6, %xmm7, %xmm5
    SHANI_1X_BODY 112, %xmm7, %xmm4, %xmm6

    SHANI_1X_BODY 128, %xmm4, %xmm5, %xmm7
    SHANI_1X_BODY 144, %xmm5, %xmm6, %xmm4
    SHANI_1X_BODY 160, %xmm6, %xmm7, %xmm5
    SHANI_1X_BODY 176, %xmm7, %xmm4, %xmm6
.endm

.macro SHANI_1X_ROUNDS_4_TO_47
    SHANI_1X_ROUNDS_4_TO_7
    SHANI_1X_ROUNDS_8_TO_47
.endm

.macro SHANI_1X_ROUNDS_48_TO_63
    SHANI_1X_BODY 192, %xmm4, %xmm5, %xmm7
    SHANI_1X_TAIL 208, %xmm5, %xmm6, %xmm4
    SHANI_1X_TAIL 224, %xmm6, %xmm7, %xmm5

    /* Rounds 60-63 */
    movdqa      %xmm7, %xmm0
    paddd       240(%r8), %xmm0
    sha256rnds2 %xmm1, %xmm2
    pshufd      $0x0e, %xmm0, %xmm0
    sha256rnds2 %xmm2, %xmm1
.endm

/* Interleave NEXT block's rounds 0..3 (st0_next=xmm13, st1_next=xmm14, WK_next=xmm12)
 * into the idle SHA-NI pipeline slots of current block's rounds 48..51! */
.macro SHANI_1X_ROUNDS_48_TO_63_WITH_NEXT_R4
    movdqa      %xmm7, %xmm8
    psrldq      $4, %xmm8
    paddd       %xmm8, %xmm5
    movdqa      %xmm4, %xmm8
    pslldq      $12, %xmm8
    sha256msg2  %xmm4, %xmm5
    paddd       %xmm8, %xmm5
    movdqa      %xmm4, %xmm0
    paddd       192(%r8), %xmm0
    sha256rnds2 %xmm1, %xmm2            /* cur r48-49 */
    movdqa      %xmm0, %xmm3            /* save cur WK48-51 */
    movdqa      %xmm12, %xmm0
    sha256rnds2 %xmm13, %xmm14          /* NEXT r0-1 in free SHA-NI slot! */
    pshufd      $0x0e, %xmm12, %xmm12   /* NEXT WK2-3 */
    pshufd      $0x0e, %xmm3, %xmm0
    sha256rnds2 %xmm2, %xmm1            /* cur r50-51 */
    movdqa      %xmm12, %xmm0
    sha256rnds2 %xmm14, %xmm13          /* NEXT r2-3 in free SHA-NI slot! */
    sha256msg1  %xmm4, %xmm7

    SHANI_1X_TAIL 208, %xmm5, %xmm6, %xmm4
    SHANI_1X_TAIL 224, %xmm6, %xmm7, %xmm5

    movdqa      %xmm7, %xmm0
    paddd       240(%r8), %xmm0
    sha256rnds2 %xmm1, %xmm2
    pshufd      $0x0e, %xmm0, %xmm0
    sha256rnds2 %xmm2, %xmm1
.endm

/* Execute rounds 4..63 on 1 stream (assumes st0=xmm1, st1=xmm2 already past rounds 0..3,
 * m0=W0..3, m1=W4..7, m2=W8..11, m3=W12..15, K=r8). */
.macro SHANI_1X_ROUNDS_4_TO_63
    SHANI_1X_ROUNDS_4_TO_47
    SHANI_1X_ROUNDS_48_TO_63
.endm

/* ============================================================================
 * Macros for 2-way INTERLEAVED SHA-NI rounds (ZERO spills in xmm0..xmm15!)
 *   Stream A: st0=xmm1, st1=xmm2,  m0..m3=xmm4..xmm7
 *   Stream B: st0=xmm9, st1=xmm10, m0..m3=xmm12..xmm15
 *   Temps:    xmm3 (saved WK2..3 A), xmm8 (saved WK2..3 B), xmm11 (palignr scratch)
 *   K table:  r8
 * ============================================================================ */

.macro SHANI_2X_BODY k_off, ma_cur, ma_next, ma_prev, mb_cur, mb_next, mb_prev
    movdqa      \ma_prev, %xmm11
    psrldq      $4, %xmm11
    paddd       %xmm11, \ma_next
    movdqa      \ma_cur, %xmm11
    pslldq      $12, %xmm11
    sha256msg2  \ma_cur, \ma_next
    paddd       %xmm11, \ma_next

    movdqa      \mb_prev, %xmm11
    psrldq      $4, %xmm11
    paddd       %xmm11, \mb_next
    movdqa      \mb_cur, %xmm11
    pslldq      $12, %xmm11
    sha256msg2  \mb_cur, \mb_next
    paddd       %xmm11, \mb_next

    movdqa      \k_off(%r8), %xmm11
    movdqa      \ma_cur, %xmm0
    paddd       %xmm11, %xmm0
    sha256rnds2 %xmm1, %xmm2
    pshufd      $0x0e, %xmm0, %xmm3

    movdqa      \mb_cur, %xmm0
    paddd       %xmm11, %xmm0
    sha256rnds2 %xmm9, %xmm10
    pshufd      $0x0e, %xmm0, %xmm8

    sha256msg1  \ma_cur, \ma_prev
    movdqa      %xmm3, %xmm0
    sha256rnds2 %xmm2, %xmm1

    sha256msg1  \mb_cur, \mb_prev
    movdqa      %xmm8, %xmm0
    sha256rnds2 %xmm10, %xmm9
.endm

.macro SHANI_2X_TAIL k_off, ma_cur, ma_next, ma_prev, mb_cur, mb_next, mb_prev
    movdqa      \ma_prev, %xmm11
    psrldq      $4, %xmm11
    paddd       %xmm11, \ma_next
    movdqa      \ma_cur, %xmm11
    pslldq      $12, %xmm11
    sha256msg2  \ma_cur, \ma_next
    paddd       %xmm11, \ma_next

    movdqa      \mb_prev, %xmm11
    psrldq      $4, %xmm11
    paddd       %xmm11, \mb_next
    movdqa      \mb_cur, %xmm11
    pslldq      $12, %xmm11
    sha256msg2  \mb_cur, \mb_next
    paddd       %xmm11, \mb_next

    movdqa      \k_off(%r8), %xmm11
    movdqa      \ma_cur, %xmm0
    paddd       %xmm11, %xmm0
    sha256rnds2 %xmm1, %xmm2
    pshufd      $0x0e, %xmm0, %xmm3

    movdqa      \mb_cur, %xmm0
    paddd       %xmm11, %xmm0
    sha256rnds2 %xmm9, %xmm10
    pshufd      $0x0e, %xmm0, %xmm8

    movdqa      %xmm3, %xmm0
    sha256rnds2 %xmm2, %xmm1

    movdqa      %xmm8, %xmm0
    sha256rnds2 %xmm10, %xmm9
.endm

/* Execute rounds 4..63 on 2 interleaved streams simultaneously */
.macro SHANI_2X_ROUNDS_4_TO_63
    /* Rounds 4-7 */
    movdqa      16(%r8), %xmm11
    movdqa      %xmm5, %xmm0
    paddd       %xmm11, %xmm0
    sha256rnds2 %xmm1, %xmm2
    pshufd      $0x0e, %xmm0, %xmm3

    movdqa      %xmm13, %xmm0
    paddd       %xmm11, %xmm0
    sha256rnds2 %xmm9, %xmm10
    pshufd      $0x0e, %xmm0, %xmm8

    sha256msg1  %xmm5, %xmm4
    movdqa      %xmm3, %xmm0
    sha256rnds2 %xmm2, %xmm1

    sha256msg1  %xmm13, %xmm12
    movdqa      %xmm8, %xmm0
    sha256rnds2 %xmm10, %xmm9

    /* Rounds 8-11 */
    movdqa      32(%r8), %xmm11
    movdqa      %xmm6, %xmm0
    paddd       %xmm11, %xmm0
    sha256rnds2 %xmm1, %xmm2
    pshufd      $0x0e, %xmm0, %xmm3

    movdqa      %xmm14, %xmm0
    paddd       %xmm11, %xmm0
    sha256rnds2 %xmm9, %xmm10
    pshufd      $0x0e, %xmm0, %xmm8

    sha256msg1  %xmm6, %xmm5
    movdqa      %xmm3, %xmm0
    sha256rnds2 %xmm2, %xmm1

    sha256msg1  %xmm14, %xmm13
    movdqa      %xmm8, %xmm0
    sha256rnds2 %xmm10, %xmm9

    /* Rounds 12-15 */
    SHANI_2X_BODY  48, %xmm7, %xmm4, %xmm6, %xmm15, %xmm12, %xmm14

    /* Rounds 16-51 */
    SHANI_2X_BODY  64, %xmm4, %xmm5, %xmm7, %xmm12, %xmm13, %xmm15
    SHANI_2X_BODY  80, %xmm5, %xmm6, %xmm4, %xmm13, %xmm14, %xmm12
    SHANI_2X_BODY  96, %xmm6, %xmm7, %xmm5, %xmm14, %xmm15, %xmm13
    SHANI_2X_BODY 112, %xmm7, %xmm4, %xmm6, %xmm15, %xmm12, %xmm14

    SHANI_2X_BODY 128, %xmm4, %xmm5, %xmm7, %xmm12, %xmm13, %xmm15
    SHANI_2X_BODY 144, %xmm5, %xmm6, %xmm4, %xmm13, %xmm14, %xmm12
    SHANI_2X_BODY 160, %xmm6, %xmm7, %xmm5, %xmm14, %xmm15, %xmm13
    SHANI_2X_BODY 176, %xmm7, %xmm4, %xmm6, %xmm15, %xmm12, %xmm14

    SHANI_2X_BODY 192, %xmm4, %xmm5, %xmm7, %xmm12, %xmm13, %xmm15
    SHANI_2X_TAIL 208, %xmm5, %xmm6, %xmm4, %xmm13, %xmm14, %xmm12
    SHANI_2X_TAIL 224, %xmm6, %xmm7, %xmm5, %xmm14, %xmm15, %xmm13

    /* Rounds 60-63 */
    movdqa      240(%r8), %xmm11
    movdqa      %xmm7, %xmm0
    paddd       %xmm11, %xmm0
    sha256rnds2 %xmm1, %xmm2
    pshufd      $0x0e, %xmm0, %xmm3

    movdqa      %xmm15, %xmm0
    paddd       %xmm11, %xmm0
    sha256rnds2 %xmm9, %xmm10
    pshufd      $0x0e, %xmm0, %xmm8

    movdqa      %xmm3, %xmm0
    sha256rnds2 %xmm2, %xmm1

    movdqa      %xmm8, %xmm0
    sha256rnds2 %xmm10, %xmm9
.endm

/* ============================================================================
 * Shared internal SHA-NI round helpers (shrinks sha256_shani.o by >16 KiB so
 * the entire hot verifier stays 100% resident in Zen 5's 32 KiB L1i + Op Cache!)
 * ============================================================================ */
.p2align 5
.Lshani_1x_r4_63:
    SHANI_1X_ROUNDS_4_TO_7
.Lshani_1x_r8_63:
    SHANI_1X_ROUNDS_8_TO_47
    SHANI_1X_ROUNDS_48_TO_63
    ret

.p2align 5
.Lshani_1x_r4_47:
    SHANI_1X_ROUNDS_4_TO_47
    ret

.p2align 5
.Lshani_1x_r48_63_next_r4:
    SHANI_1X_ROUNDS_48_TO_63_WITH_NEXT_R4
    ret

/* Overlap NEXT block's rounds 0..7 (st0_next=xmm13, st1_next=xmm14, m0_next=xmm12, m1_next=xmm15)
 * + sha256msg1(m1_next, m0_next) into the idle SHA-NI pipeline slots of rounds 48..55!
 * Clobbers xmm0, xmm3, xmm4..8, xmm11; updates xmm1,xmm2 (cur) and xmm12,xmm13,xmm14 (next). */
.p2align 5
.Lshani_1x_r48_63_next_r8:
    /* r48-51 (cur, algebraic-split sha256msg2) || r0-3 (next) */
    movdqa      %xmm7, %xmm8
    psrldq      $4, %xmm8
    paddd       %xmm8, %xmm5
    movdqa      %xmm4, %xmm8
    pslldq      $12, %xmm8
    sha256msg2  %xmm4, %xmm5
    paddd       %xmm8, %xmm5
    movdqa      %xmm4, %xmm0
    paddd       192(%r8), %xmm0
    sha256rnds2 %xmm1, %xmm2            /* cur r48-49 */
    movdqa      %xmm0, %xmm3
    movdqa      %xmm12, %xmm0
    paddd       0(%r8), %xmm0
    sha256rnds2 %xmm13, %xmm14          /* NEXT r0-1 */
    pshufd      $0x0e, %xmm0, %xmm11    /* NEXT WK2-3 */
    pshufd      $0x0e, %xmm3, %xmm0
    sha256rnds2 %xmm2, %xmm1            /* cur r50-51 */
    movdqa      %xmm11, %xmm0
    sha256rnds2 %xmm14, %xmm13          /* NEXT r2-3 */
    sha256msg1  %xmm4, %xmm7

    /* r52-55 (cur, algebraic-split sha256msg2) || r4-7 (next) + sha256msg1(m1_next, m0_next) */
    movdqa      %xmm4, %xmm8
    psrldq      $4, %xmm8
    paddd       %xmm8, %xmm6
    movdqa      %xmm5, %xmm8
    pslldq      $12, %xmm8
    sha256msg2  %xmm5, %xmm6
    paddd       %xmm8, %xmm6
    movdqa      %xmm5, %xmm0
    paddd       208(%r8), %xmm0
    sha256rnds2 %xmm1, %xmm2            /* cur r52-53 */
    movdqa      %xmm0, %xmm3
    movdqa      %xmm15, %xmm0
    paddd       16(%r8), %xmm0
    sha256rnds2 %xmm13, %xmm14          /* NEXT r4-5 */
    sha256msg1  %xmm15, %xmm12          /* NEXT msg1(m1, m0) */
    pshufd      $0x0e, %xmm0, %xmm11    /* NEXT WK6-7 */
    pshufd      $0x0e, %xmm3, %xmm0
    sha256rnds2 %xmm2, %xmm1            /* cur r54-55 */
    movdqa      %xmm11, %xmm0
    sha256rnds2 %xmm14, %xmm13          /* NEXT r6-7 */

    /* r56-63 (cur) */
    SHANI_1X_TAIL 224, %xmm6, %xmm7, %xmm5
    movdqa      %xmm7, %xmm0
    paddd       240(%r8), %xmm0
    sha256rnds2 %xmm1, %xmm2
    pshufd      $0x0e, %xmm0, %xmm0
    sha256rnds2 %xmm2, %xmm1
    ret

.p2align 5
.Lshani_2x_r4_63:
    SHANI_2X_ROUNDS_4_TO_63
    ret

/* ============================================================================
 * 1. void sha256_compress_shani(uint32_t state[8], const uint8_t *blocks, size_t nblocks)
 * ============================================================================ */
.globl sha256_compress_shani
.type sha256_compress_shani, @function
.p2align 5
sha256_compress_shani:
    testq       %rdx, %rdx
    jz          .Lcomp_ret

    leaq        .Lsha256_k(%rip), %r8
    movdqa      .Lshuf_be32(%rip), %xmm11

    movdqu      0(%rdi), %xmm3      /* [A, B, C, D] */
    movdqu      16(%rdi), %xmm4     /* [E, F, G, H] */
    pshufd      $0xb1, %xmm3, %xmm3 /* [B, A, D, C] */
    pshufd      $0x1b, %xmm4, %xmm2 /* [H, G, F, E] */
    movdqa      %xmm3, %xmm1
    palignr     $8, %xmm2, %xmm1    /* st0 = [F, E, B, A] */
    pblendw     $0xf0, %xmm3, %xmm2 /* st1 = [H, G, D, C] */

.p2align 4
.Lcomp_loop:
    movdqa      %xmm1, %xmm9
    movdqa      %xmm2, %xmm10

    movdqu      0(%rsi), %xmm4
    pshufb      %xmm11, %xmm4
    movdqu      16(%rsi), %xmm5
    pshufb      %xmm11, %xmm5
    movdqu      32(%rsi), %xmm6
    pshufb      %xmm11, %xmm6
    movdqu      48(%rsi), %xmm7
    pshufb      %xmm11, %xmm7

    /* Rounds 0-3 */
    movdqa      %xmm4, %xmm0
    paddd       0(%r8), %xmm0
    sha256rnds2 %xmm1, %xmm2
    pshufd      $0x0e, %xmm0, %xmm0
    sha256rnds2 %xmm2, %xmm1

    call        .Lshani_1x_r4_63

    paddd       %xmm9, %xmm1
    paddd       %xmm10, %xmm2

    addq        $64, %rsi
    decq        %rdx
    jnz         .Lcomp_loop

    /* Convert back to [A,B,C,D], [E,F,G,H] */
    pshufd      $0x1b, %xmm1, %xmm1 /* [A, B, E, F] */
    pshufd      $0xb1, %xmm2, %xmm2 /* [G, H, C, D] */
    movdqa      %xmm1, %xmm3
    pblendw     $0xf0, %xmm2, %xmm1 /* [A, B, C, D] */
    palignr     $8, %xmm3, %xmm2    /* [E, F, G, H] */
    movdqu      %xmm1, 0(%rdi)
    movdqu      %xmm2, 16(%rdi)
.Lcomp_ret:
    ret
.size sha256_compress_shani, .-sha256_compress_shani

/* ============================================================================
 * 2. void sha256_precomp_r4_shani(const uint32_t midstate[8],
 *                                 const uint8_t adrs16[16],
 *                                 uint32_t out_ctx[16])
 *
 * Output layout in out_ctx (64 bytes, 16-byte aligned):
 *   [0..15]  : mid_st0 = [F, E, B, A]  (midstate in SHA-NI layout)
 *   [16..31] : mid_st1 = [H, G, D, C]
 *   [32..47] : r4_st0  (SHA-NI st0 after rounds 0..3 with W0..W3)
 *   [48..63] : r4_st1  (SHA-NI st1 after rounds 0..3 with W0..W3)
 * Also writes W0..W3 (host endian) to out_ctx[64..79] -> so pass 80-byte buffer!
 * Wait: let's take out_ctx[20] (80 bytes):
 *   0..15  : mid_st0
 *   16..31 : mid_st1
 *   32..47 : r4_st0
 *   48..63 : r4_st1
 *   64..79 : W0..W3 (host u32)
 * ============================================================================ */
.globl sha256_precomp_r4_shani
.type sha256_precomp_r4_shani, @function
.p2align 5
sha256_precomp_r4_shani:
    leaq        .Lsha256_k(%rip), %r8

    movdqu      0(%rdi), %xmm3
    movdqu      16(%rdi), %xmm4
    pshufd      $0xb1, %xmm3, %xmm3
    pshufd      $0x1b, %xmm4, %xmm2
    movdqa      %xmm3, %xmm1
    palignr     $8, %xmm2, %xmm1    /* mid_st0 */
    pblendw     $0xf0, %xmm3, %xmm2 /* mid_st1 */

    movdqu      %xmm1, 0(%rdx)
    movdqu      %xmm2, 16(%rdx)

    movdqu      0(%rsi), %xmm4
    pshufb      .Lshuf_be32(%rip), %xmm4 /* W0..W3 host u32 */
    movdqu      %xmm4, 64(%rdx)

    /* Rounds 0-3 */
    movdqa      %xmm4, %xmm0
    paddd       0(%r8), %xmm0
    sha256rnds2 %xmm1, %xmm2
    pshufd      $0x0e, %xmm0, %xmm0
    sha256rnds2 %xmm2, %xmm1

    movdqu      %xmm1, 32(%rdx)
    movdqu      %xmm2, 48(%rdx)
    ret
.size sha256_precomp_r4_shani, .-sha256_precomp_r4_shani

/* Precompute r4_ctx[20] from ALREADY-CONVERTED mid_shani[8] (skips midstate conversion!) */
.globl sha256_precomp_r4_mid_shani
.type sha256_precomp_r4_mid_shani, @function
.p2align 5
sha256_precomp_r4_mid_shani:
    leaq        .Lsha256_k(%rip), %r8
    movdqu      0(%rdi), %xmm1
    movdqu      16(%rdi), %xmm2
    movdqu      %xmm1, 0(%rdx)
    movdqu      %xmm2, 16(%rdx)
    movdqu      0(%rsi), %xmm4
    pshufb      .Lshuf_be32(%rip), %xmm4
    movdqu      %xmm4, 64(%rdx)
    movdqa      %xmm4, %xmm0
    paddd       0(%r8), %xmm0
    sha256rnds2 %xmm1, %xmm2
    pshufd      $0x0e, %xmm0, %xmm0
    sha256rnds2 %xmm2, %xmm1
    movdqu      %xmm1, 32(%rdx)
    movdqu      %xmm2, 48(%rdx)
    ret
.size sha256_precomp_r4_mid_shani, .-sha256_precomp_r4_mid_shani

/* Fast pack of already-computed (mid[8], r4[8], w0_3[4]) from avx512_r4_ctx_t into r4_shani[20]
 * (ZERO SHA-256 rounds recomputed!)
 *   rdi = avx512_r4_ctx_t (0..31=mid[8], 32..63=r4[8], 64..79=w0_3[4])
 *   rsi = out_r4_shani[20]
 */
.globl sha256_pack_r4_shani
.type sha256_pack_r4_shani, @function
.p2align 5
sha256_pack_r4_shani:
    /* mid[8] -> mid_st0, mid_st1 */
    movdqu      0(%rdi), %xmm3
    movdqu      16(%rdi), %xmm4
    pshufd      $0xb1, %xmm3, %xmm3
    pshufd      $0x1b, %xmm4, %xmm2
    movdqa      %xmm3, %xmm1
    palignr     $8, %xmm2, %xmm1
    pblendw     $0xf0, %xmm3, %xmm2
    movdqu      %xmm1, 0(%rsi)
    movdqu      %xmm2, 16(%rsi)

    /* r4[8] -> r4_st0, r4_st1 */
    movdqu      32(%rdi), %xmm3
    movdqu      48(%rdi), %xmm4
    pshufd      $0xb1, %xmm3, %xmm3
    pshufd      $0x1b, %xmm4, %xmm2
    movdqa      %xmm3, %xmm1
    palignr     $8, %xmm2, %xmm1
    pblendw     $0xf0, %xmm3, %xmm2
    movdqu      %xmm1, 32(%rsi)
    movdqu      %xmm2, 48(%rsi)

    /* w0_3[4] */
    movdqu      64(%rdi), %xmm0
    movdqu      %xmm0, 64(%rsi)
    ret
.size sha256_pack_r4_shani, .-sha256_pack_r4_shani

/* ============================================================================
 * 3. void sha256_wots_chain1_shani(const uint32_t r4_ctx[20],
 *                                  uint32_t chain_idx,
 *                                  uint32_t start_step,
 *                                  uint32_t steps,
 *                                  uint8_t node[16])
 *   rdi = r4_ctx (80B: mid_st0, mid_st1, r4_st0, r4_st1, W0..W3)
 *   esi = chain_idx
 *   edx = start_step
 *   ecx = steps (must be >= 1)
 *   r8  = node[16] (in/out, big-endian bytes)
 * ============================================================================ */
.globl sha256_wots_chain1_shani
.type sha256_wots_chain1_shani, @function
.p2align 5
sha256_wots_chain1_shani:
    testl       %ecx, %ecx
    jz          .Lw1_ret

    movq        %r8, %r9                /* r9 = node ptr */
    leaq        .Lsha256_k(%rip), %r8   /* r8 = K table */

    /* Load initial node[16] -> abcd = xmm12 (host u32) */
    movdqu      0(%r9), %xmm12
    pshufb      .Lshuf_be32(%rip), %xmm12

    /* Build chain_hash_vec in xmm13 = [chain_idx<<16, start_step<<16, 0, 0] */
    shll        $16, %esi
    shll        $16, %edx
    movd        %esi, %xmm13
    movd        %edx, %xmm3
    punpckldq   %xmm3, %xmm13           /* [chain_idx<<16, start_step<<16, 0, 0] */

    movdqa      .Lshuf_abcd_to_msg1(%rip), %xmm14
    movdqa      .Lshuf_abcd_to_msg2(%rip), %xmm15
    movdqu      0(%rdi), %xmm9          /* mid_st0 */
    movdqu      16(%rdi), %xmm10        /* mid_st1 */
    movdqu      32(%rdi), %xmm11        /* r4_st0 -> keep r4_st1 & W0..3 in memory (L1) */

    /* Increment vector [0, 0x10000, 0, 0] on stack or via add */
    movl        $0x00010000, %eax
    movd        %eax, %xmm3
    pslldq      $4, %xmm3               /* xmm3 = [0, 0x00010000, 0, 0] */

.p2align 4
.Lw1_loop:
    movdqa      %xmm11, %xmm1           /* st0 = r4_st0 */
    movdqu      48(%rdi), %xmm2         /* st1 = r4_st1 */
    movdqu      64(%rdi), %xmm4         /* m0  = W0..W3 */

    /* Build MSG1 from abcd (xmm12) + chain_hash_vec (xmm13) */
    movdqa      %xmm12, %xmm5
    pshufb      %xmm14, %xmm5
    por         %xmm13, %xmm5

    /* Build MSG2 from abcd (xmm12) + pad 0x8000 */
    movdqa      %xmm12, %xmm6
    pshufb      %xmm15, %xmm6
    por         .Lf_pad_msg2(%rip), %xmm6

    /* MSG3 = [0, 0, 0, 816] */
    movdqa      .Lf_msg3(%rip), %xmm7

    call        .Lshani_1x_r4_63

    paddd       %xmm9, %xmm1            /* st0 += mid_st0 */
    paddd       %xmm10, %xmm2           /* st1 += mid_st1 */

    /* Extract new abcd = [A, B, C, D] into xmm12 */
    pshufd      $0x1b, %xmm1, %xmm12    /* [A, B, E, F] */
    pshufd      $0xb1, %xmm2, %xmm2     /* [G, H, C, D] */
    pblendw     $0xf0, %xmm2, %xmm12    /* [A, B, C, D] */

    paddd       %xmm3, %xmm13           /* hash_idx++ */
    decl        %ecx
    jnz         .Lw1_loop

    /* Store final node[16] in big-endian bytes */
    pshufb      .Lshuf_be32(%rip), %xmm12
    movdqu      %xmm12, 0(%r9)
.Lw1_ret:
    ret
.size sha256_wots_chain1_shani, .-sha256_wots_chain1_shani

/* ============================================================================
 * 4. void sha256_wots_chain2_shani(const uint32_t r4_ctx[20],
 *                                  uint32_t chain_idx_a, uint32_t start_a,
 *                                  uint32_t chain_idx_b, uint32_t start_b,
 *                                  uint32_t steps,
 *                                  uint8_t node_a[16], uint8_t node_b[16])
 *   rdi = r4_ctx
 *   esi = chain_idx_a
 *   edx = start_a
 *   ecx = chain_idx_b
 *   r8d = start_b
 *   r9d = steps (must be >= 1; both chains run `steps` iterations in lockstep!)
 *   [rsp+8]  = node_a
 *   [rsp+16] = node_b
 *
 * Uses ALL 16 XMM registers inside the compression with ZERO spills!
 * Saves node_a, node_b, chain_hash_a, chain_hash_b in a 64-byte stack frame.
 * ============================================================================ */
.globl sha256_wots_chain2_shani
.type sha256_wots_chain2_shani, @function
.p2align 5
sha256_wots_chain2_shani:
    testl       %r9d, %r9d
    jz          .Lw2_ret

    movq        8(%rsp), %r10           /* node_a */
    movq        16(%rsp), %r11          /* node_b */
    subq        $72, %rsp               /* 16-byte aligned frame: 0..15=chA, 16..31=chB, 32..47=abcdA, 48..63=abcdB */

    /* Build chA = [chain_idx_a<<16, start_a<<16, 0, 0] at 0(%rsp) */
    shll        $16, %esi
    shll        $16, %edx
    movl        %esi, 0(%rsp)
    movl        %edx, 4(%rsp)
    movq        $0, 8(%rsp)

    /* Build chB = [chain_idx_b<<16, start_b<<16, 0, 0] at 16(%rsp) */
    shll        $16, %ecx
    shll        $16, %r8d
    movl        %ecx, 16(%rsp)
    movl        %r8d, 20(%rsp)
    movq        $0, 24(%rsp)

    /* Load initial node_a, node_b as host u32 [A,B,C,D] */
    movdqa      .Lshuf_be32(%rip), %xmm0
    movdqu      0(%r10), %xmm1
    pshufb      %xmm0, %xmm1
    movdqa      %xmm1, 32(%rsp)
    movdqu      0(%r11), %xmm2
    pshufb      %xmm0, %xmm2
    movdqa      %xmm2, 48(%rsp)

    leaq        .Lsha256_k(%rip), %r8

.p2align 4
.Lw2_loop:
    /* Load precomputed round-4 states & W0..W3 for both streams */
    movdqu      32(%rdi), %xmm1         /* st0A = r4_st0 */
    movdqu      48(%rdi), %xmm2         /* st1A = r4_st1 */
    movdqa      %xmm1, %xmm9            /* st0B = r4_st0 */
    movdqa      %xmm2, %xmm10           /* st1B = r4_st1 */

    movdqu      64(%rdi), %xmm4         /* m0A = W0..W3 */
    movdqa      %xmm4, %xmm12           /* m0B = W0..W3 */

    /* Build m1A, m2A from abcdA */
    movdqa      32(%rsp), %xmm5
    movdqa      %xmm5, %xmm6
    pshufb      .Lshuf_abcd_to_msg1(%rip), %xmm5
    por         0(%rsp), %xmm5
    pshufb      .Lshuf_abcd_to_msg2(%rip), %xmm6
    por         .Lf_pad_msg2(%rip), %xmm6
    movdqa      .Lf_msg3(%rip), %xmm7

    /* Build m1B, m2B from abcdB */
    movdqa      48(%rsp), %xmm13
    movdqa      %xmm13, %xmm14
    pshufb      .Lshuf_abcd_to_msg1(%rip), %xmm13
    por         16(%rsp), %xmm13
    pshufb      .Lshuf_abcd_to_msg2(%rip), %xmm14
    por         .Lf_pad_msg2(%rip), %xmm14
    movdqa      %xmm7, %xmm15

    call        .Lshani_2x_r4_63

    /* Add midstate & extract [A,B,C,D] for both A and B */
    movdqu      0(%rdi), %xmm3          /* mid_st0 */
    movdqu      16(%rdi), %xmm8         /* mid_st1 */
    paddd       %xmm3, %xmm1
    paddd       %xmm8, %xmm2
    paddd       %xmm3, %xmm9
    paddd       %xmm8, %xmm10

    pshufd      $0x1b, %xmm1, %xmm1
    pshufd      $0xb1, %xmm2, %xmm2
    pblendw     $0xf0, %xmm2, %xmm1
    movdqa      %xmm1, 32(%rsp)

    pshufd      $0x1b, %xmm9, %xmm9
    pshufd      $0xb1, %xmm10, %xmm10
    pblendw     $0xf0, %xmm10, %xmm9
    movdqa      %xmm9, 48(%rsp)

    /* Increment hash_idx in chA and chB */
    addl        $0x00010000, 4(%rsp)
    addl        $0x00010000, 20(%rsp)

    decl        %r9d
    jnz         .Lw2_loop

    /* Store final node_a, node_b as big-endian bytes */
    movdqa      .Lshuf_be32(%rip), %xmm0
    movdqa      32(%rsp), %xmm1
    pshufb      %xmm0, %xmm1
    movdqu      %xmm1, 0(%r10)
    movdqa      48(%rsp), %xmm2
    pshufb      %xmm0, %xmm2
    movdqu      %xmm2, 0(%r11)

    addq        $72, %rsp
.Lw2_ret:
    ret
.size sha256_wots_chain2_shani, .-sha256_wots_chain2_shani

/* ============================================================================
 * 5. void sha256_h_1x_shani(const uint32_t midstate[8],
 *                           const uint8_t block64[64],
 *                           uint8_t out[16])
 *   Single-block compression from midstate, outputting first 16 bytes (BE).
 *   Works for H, F, H_grind — any 1-block midstate hash!
 * ============================================================================ */
.globl sha256_1blk_16_shani
.type sha256_1blk_16_shani, @function
.p2align 5
sha256_1blk_16_shani:
    leaq        .Lsha256_k(%rip), %r8
    movdqa      .Lshuf_be32(%rip), %xmm11

    movdqu      0(%rdi), %xmm3
    movdqu      16(%rdi), %xmm4
    pshufd      $0xb1, %xmm3, %xmm3
    pshufd      $0x1b, %xmm4, %xmm2
    movdqa      %xmm3, %xmm1
    palignr     $8, %xmm2, %xmm1
    pblendw     $0xf0, %xmm3, %xmm2

    movdqa      %xmm1, %xmm9
    movdqa      %xmm2, %xmm10

    movdqu      0(%rsi), %xmm4
    pshufb      %xmm11, %xmm4
    movdqu      16(%rsi), %xmm5
    pshufb      %xmm11, %xmm5
    movdqu      32(%rsi), %xmm6
    pshufb      %xmm11, %xmm6
    movdqu      48(%rsi), %xmm7
    pshufb      %xmm11, %xmm7

    movdqa      %xmm4, %xmm0
    paddd       0(%r8), %xmm0
    sha256rnds2 %xmm1, %xmm2
    pshufd      $0x0e, %xmm0, %xmm0
    sha256rnds2 %xmm2, %xmm1

    call        .Lshani_1x_r4_63

    paddd       %xmm9, %xmm1
    paddd       %xmm10, %xmm2

    pshufd      $0x1b, %xmm1, %xmm1
    pshufd      $0xb1, %xmm2, %xmm2
    pblendw     $0xf0, %xmm2, %xmm1
    pshufb      %xmm11, %xmm1
    movdqu      %xmm1, 0(%rdx)
    ret
.size sha256_1blk_16_shani, .-sha256_1blk_16_shani

/* ============================================================================
 * 6. void sha256_1blk_16_2x_r4_shani(const uint32_t r4_ctx[20],
 *                                    const uint8_t blk_a[64],
 *                                    const uint8_t blk_b[64],
 *                                    uint8_t out_a[16],
 *                                    uint8_t out_b[16])
 *   2-way interleaved 1-block compression skipping rounds 0..3 using r4_ctx!
 *   Used for FORS (all 10 trees share W0..W3 = layer, tree_addr, type, keypair!)
 *   rdi = r4_ctx
 *   rsi = blk_a (bytes 16..63 used; bytes 0..15 come from r4_ctx W0..W3)
 *   rdx = blk_b
 *   rcx = out_a
 *   r8  = out_b
 * ============================================================================ */
.globl sha256_1blk_16_2x_r4_shani
.type sha256_1blk_16_2x_r4_shani, @function
.p2align 5
sha256_1blk_16_2x_r4_shani:
    movq        %r8, %r9                /* r9 = out_b */
    leaq        .Lsha256_k(%rip), %r8
    movdqa      .Lshuf_be32(%rip), %xmm0

    movdqu      32(%rdi), %xmm1         /* st0A = r4_st0 */
    movdqu      48(%rdi), %xmm2         /* st1A = r4_st1 */
    movdqa      %xmm1, %xmm9            /* st0B */
    movdqa      %xmm2, %xmm10           /* st1B */

    movdqu      64(%rdi), %xmm4         /* m0A = W0..W3 */
    movdqa      %xmm4, %xmm12           /* m0B = W0..W3 */

    movdqu      16(%rsi), %xmm5
    pshufb      %xmm0, %xmm5
    movdqu      32(%rsi), %xmm6
    pshufb      %xmm0, %xmm6
    movdqu      48(%rsi), %xmm7
    pshufb      %xmm0, %xmm7

    movdqu      16(%rdx), %xmm13
    pshufb      %xmm0, %xmm13
    movdqu      32(%rdx), %xmm14
    pshufb      %xmm0, %xmm14
    movdqu      48(%rdx), %xmm15
    pshufb      %xmm0, %xmm15

    call        .Lshani_2x_r4_63

    movdqu      0(%rdi), %xmm3          /* mid_st0 */
    movdqu      16(%rdi), %xmm8         /* mid_st1 */
    movdqa      .Lshuf_be32(%rip), %xmm0

    paddd       %xmm3, %xmm1
    paddd       %xmm8, %xmm2
    pshufd      $0x1b, %xmm1, %xmm1
    pshufd      $0xb1, %xmm2, %xmm2
    pblendw     $0xf0, %xmm2, %xmm1
    pshufb      %xmm0, %xmm1
    movdqu      %xmm1, 0(%rcx)

    paddd       %xmm3, %xmm9
    paddd       %xmm8, %xmm10
    pshufd      $0x1b, %xmm9, %xmm9
    pshufd      $0xb1, %xmm10, %xmm10
    pblendw     $0xf0, %xmm10, %xmm9
    pshufb      %xmm0, %xmm9
    movdqu      %xmm9, 0(%r9)
    ret
.size sha256_1blk_16_2x_r4_shani, .-sha256_1blk_16_2x_r4_shani

/* ============================================================================
 * 7. void sha256_fxmss_path_shani(const uint32_t midstate[8],
 *                                 uint8_t leaf_height,
 *                                 uint64_t leaf_index,
 *                                 uint32_t leaf_depth,
 *                                 const uint8_t *auth_path,
 *                                 uint8_t node[16])
 *
 * Register-resident FXMSS Merkle path (1..255 levels) in pure SHA-NI assembly:
 *   - Converts midstate ONCE, keeps mid_st0/mid_st1 in xmm9/xmm10
 *   - Keeps current 16B BE node in xmm12 across all levels (zero stack buffers!)
 *   - Builds W0..W15 directly in XMM via pshufb
 *   rdi = midstate[8]
 *   esi = leaf_height (u8)
 *   rdx = leaf_index (u64)
 *   ecx = leaf_depth (u32, >= 1)
 *   r8  = auth_path
 *   r9  = node[16] (in/out)
 * ============================================================================ */
.globl sha256_fxmss_path_shani
.type sha256_fxmss_path_shani, @function
.p2align 5
sha256_fxmss_path_shani:
    testl       %ecx, %ecx
    jz          .Lfx_ret

    movq        %r8, %r10               /* r10 = auth_path */
    leaq        .Lsha256_k(%rip), %r8   /* r8  = K table */

    /* Convert midstate[8] -> xmm9 (mid_st0), xmm10 (mid_st1) ONCE */
    movdqu      0(%rdi), %xmm3
    movdqu      16(%rdi), %xmm4
    pshufd      $0xb1, %xmm3, %xmm3
    pshufd      $0x1b, %xmm4, %xmm10
    movdqa      %xmm3, %xmm9
    palignr     $8, %xmm10, %xmm9
    pblendw     $0xf0, %xmm3, %xmm10
    jmp         .Lfx_ready

.globl sha256_fxmss_path_mid_shani
.type sha256_fxmss_path_mid_shani, @function
.p2align 5
sha256_fxmss_path_mid_shani:
    testl       %ecx, %ecx
    jz          .Lfx_ret
    movq        %r8, %r10
    leaq        .Lsha256_k(%rip), %r8
    movdqu      0(%rdi), %xmm9
    movdqu      16(%rdi), %xmm10

.Lfx_ready:
    movdqa      .Lshuf_be32(%rip), %xmm11
    movdqu      0(%r9), %xmm12          /* load node -> host u32 [A,B,C,D] */
    pshufb      %xmm11, %xmm12

    /* Precompute Level 0 rounds 0..3 into (xmm13, xmm14, xmm15) */
    incl        %esi                    /* parent_height = leaf_height + 1 */
    movq        %rdx, %rdi
    shrq        $1, %rdi                /* parent_index = leaf_index >> 1 */
    movq        %rdi, %r11
    shrq        $40, %r11
    movl        %esi, %eax
    shll        $24, %eax
    orl         %r11d, %eax
    movq        %rdi, %r11
    shrq        $8, %r11
    movd        %eax, %xmm15
    pinsrd      $1, %r11d, %xmm15
    movl        %edi, %eax
    shll        $24, %eax
    orl         $0x00120000, %eax       /* ADRS_SF_FXMSS_TREE = 18 */
    pinsrd      $2, %eax, %xmm15
    movdqa      %xmm9, %xmm13
    movdqa      %xmm10, %xmm14
    movdqa      %xmm15, %xmm0
    paddd       0(%r8), %xmm0
    sha256rnds2 %xmm13, %xmm14
    pshufd      $0x0e, %xmm0, %xmm0
    sha256rnds2 %xmm14, %xmm13

    /* Pack initial [A,B,C,D] in xmm12 into (st0=xmm1, st1=xmm2) format for .Lfx_pipelined */
    pshufd      $0x1b, %xmm12, %xmm1    /* [D, C, B, A] -> A in lane3, B in lane2 */
    pshufd      $0xb1, %xmm12, %xmm2    /* [B, A, D, C] -> C in lane3, D in lane2 */

/* Super-pipelined FXMSS Merkle loop:
 *   - Enters with (xmm1, xmm2) = previous block's (st0+mid, st1+mid) directly!
 *   - (xmm13, xmm14) = current level's (r4_st0, r4_st1), xmm15 = current level's m0!
 *   - Overlaps NEXT level's rounds 0..3 inside rounds 48..51 of current level!
 *   - Uses direct st0/st1 -> MSG1/MSG2 shuffles (skips pshufd+pblendw!) */
.p2align 4
.Lfx_pipelined:
    movdqu      0(%r10), %xmm7          /* load sibling -> host u32 */
    addq        $16, %r10
    pshufb      %xmm11, %xmm7

    movl        %edx, %eax              /* anc low bit */
    shrq        $1, %rdx                /* rdx = anc_next */

    /* Build node_m1 (xmm5), node_m2 (xmm6) directly from st0=xmm1, st1=xmm2! */
    movdqa      %xmm1, %xmm5
    pshufb      .Lshuf_st0_to_m1(%rip), %xmm5
    movdqa      %xmm2, %xmm3
    pshufb      .Lshuf_st1_to_m1(%rip), %xmm3
    por         %xmm3, %xmm5            /* node_m1 */
    movdqa      %xmm2, %xmm6
    pshufb      .Lshuf_st1_to_m2l(%rip), %xmm6 /* node_m2 */

    /* Build sib_m1 (xmm3), sib_m2 (xmm7) */
    movdqa      %xmm7, %xmm3
    pshufb      .Lshuf_abcd_to_msg1(%rip), %xmm3
    pshufb      .Lshuf_abcd_to_msg2(%rip), %xmm7

    /* Branchless swap directly on (m1, m2) pairs! */
    andl        $1, %eax
    negl        %eax
    movd        %eax, %xmm0
    pshufd      $0x00, %xmm0, %xmm0
    movdqa      %xmm5, %xmm8
    pblendvb    %xmm3, %xmm5            /* MSG1 = L_m1 */
    pblendvb    %xmm8, %xmm3            /* R_m1 */
    movdqa      %xmm6, %xmm8
    pblendvb    %xmm7, %xmm6            /* L_m2 */
    pblendvb    %xmm8, %xmm7            /* R_m2 */
    por         %xmm3, %xmm6            /* MSG2 = L_m2 | R_m1 */
    por         .Lh_pad_msg3(%rip), %xmm7 /* MSG3 = R_m2 | pad */

    /* Start directly at round 4 using pre-overlapped (xmm13, xmm14, xmm15)! */
    movdqa      %xmm13, %xmm1
    movdqa      %xmm14, %xmm2
    movdqa      %xmm15, %xmm4

    call        .Lshani_1x_r4_47

    decl        %ecx
    jz          .Lfx_last_tail

    /* Build m0_next for level k+1 and overlap its rounds 0..3 into rounds 48..51! */
    incl        %esi
    movq        %rdx, %rdi
    shrq        $1, %rdi
    movq        %rdi, %r11
    shrq        $40, %r11
    movl        %esi, %eax
    shll        $24, %eax
    orl         %r11d, %eax
    movq        %rdi, %r11
    shrq        $8, %r11
    movd        %eax, %xmm15
    pinsrd      $1, %r11d, %xmm15
    movl        %edi, %eax
    shll        $24, %eax
    orl         $0x00120000, %eax
    pinsrd      $2, %eax, %xmm15

    movdqa      %xmm9, %xmm13
    movdqa      %xmm10, %xmm14
    movdqa      %xmm15, %xmm12
    paddd       0(%r8), %xmm12

    call        .Lshani_1x_r48_63_next_r4

    paddd       %xmm9, %xmm1
    paddd       %xmm10, %xmm2
    jmp         .Lfx_pipelined

.Lfx_last_tail:
    SHANI_1X_ROUNDS_48_TO_63
    paddd       %xmm9, %xmm1
    paddd       %xmm10, %xmm2

.Lfx_store_from_st:
    pshufd      $0x1b, %xmm1, %xmm12
    pshufd      $0xb1, %xmm2, %xmm2
    pblendw     $0xf0, %xmm2, %xmm12
    pshufb      %xmm11, %xmm12
    movdqu      %xmm12, 0(%r9)
.Lfx_ret:
    ret
.size sha256_fxmss_path_shani, .-sha256_fxmss_path_shani

/* ============================================================================
 * 8. void sha256_xmss_path_shani(const uint32_t r4_ctx[20],
 *                                uint32_t leaf_index,
 *                                const uint8_t *xmss_auth,
 *                                uint8_t node[16])
 *
 * 100% branchless, direct st0/st1 -> MSG1..3 9-level XMSS Merkle path
 * skipping rounds 0..3 on EVERY level!
 * ============================================================================ */
.globl sha256_xmss_path_shani
.type sha256_xmss_path_shani, @function
.p2align 5
sha256_xmss_path_shani:
    leaq        .Lsha256_k(%rip), %r8
    movdqu      0(%rdi), %xmm9          /* mid_st0 */
    movdqu      16(%rdi), %xmm10        /* mid_st1 */
    movdqa      .Lshuf_be32(%rip), %xmm11
    movdqu      0(%rcx), %xmm12         /* load node -> host u32 [A,B,C,D] */
    pshufb      %xmm11, %xmm12
    pshufd      $0x1b, %xmm12, %xmm1    /* A in lane3, B in lane2 */
    pshufd      $0xb1, %xmm12, %xmm2    /* C in lane3, D in lane2 */
.Lxm_loop_core_st:
    movdqa      .Lshuf_abcd_to_msg1(%rip), %xmm13
    movdqa      .Lshuf_abcd_to_msg2(%rip), %xmm14

    movl        $0x00010000, %r9d       /* h << 16 (1..9) */
    movl        $9, %r10d

.p2align 4
.Lxm_loop:
    movdqu      0(%rdx), %xmm15         /* load sibling early -> host u32 */
    addq        $16, %rdx
    pshufb      %xmm11, %xmm15

    movl        %esi, %eax
    shrl        $1, %esi                /* parent = anc >> 1 */

    /* Build node_m1 (xmm5), node_m2 (xmm6) directly from st0=xmm1, st1=xmm2! */
    movdqa      %xmm1, %xmm5
    pshufb      .Lshuf_st0_to_m1(%rip), %xmm5
    movdqa      %xmm2, %xmm3
    pshufb      .Lshuf_st1_to_m1(%rip), %xmm3
    por         %xmm3, %xmm5            /* node_m1 */
    movdqa      %xmm2, %xmm6
    pshufb      .Lshuf_st1_to_m2l(%rip), %xmm6 /* node_m2 */

    /* Build sib_m1 (xmm3), sib_m2 (xmm7) */
    movdqa      %xmm15, %xmm3
    pshufb      %xmm13, %xmm3
    movdqa      %xmm15, %xmm7
    pshufb      %xmm14, %xmm7

    /* Branchless swap directly on (m1, m2) pairs! */
    andl        $1, %eax
    negl        %eax
    movd        %eax, %xmm0
    pshufd      $0x00, %xmm0, %xmm0
    movdqa      %xmm5, %xmm8
    pblendvb    %xmm3, %xmm5            /* L_m1 */
    pblendvb    %xmm8, %xmm3            /* R_m1 */
    movdqa      %xmm6, %xmm8
    pblendvb    %xmm7, %xmm6            /* L_m2 */
    pblendvb    %xmm8, %xmm7            /* R_m2 */

    /* adrs_w45 = [h<<16, parent<<16, 0, 0] */
    movl        %esi, %r11d
    shll        $16, %r11d
    movd        %r9d, %xmm8
    pinsrd      $1, %r11d, %xmm8

    por         %xmm8, %xmm5            /* MSG1 */
    por         %xmm3, %xmm6            /* MSG2 */
    por         .Lh_pad_msg3(%rip), %xmm7 /* MSG3 */

    movdqu      32(%rdi), %xmm1         /* st0 = r4_st0 */
    movdqu      48(%rdi), %xmm2         /* st1 = r4_st1 */
    movdqu      64(%rdi), %xmm4         /* m0  = W0..W3 */

    call        .Lshani_1x_r4_63

    paddd       %xmm9, %xmm1
    paddd       %xmm10, %xmm2

    addl        $0x00010000, %r9d
    decl        %r10d
    jnz         .Lxm_loop

    pshufd      $0x1b, %xmm1, %xmm12
    pshufd      $0xb1, %xmm2, %xmm2
    pblendw     $0xf0, %xmm2, %xmm12
    pshufb      %xmm11, %xmm12
    movdqu      %xmm12, 0(%rcx)
    ret
.size sha256_xmss_path_shani, .-sha256_xmss_path_shani

/* ============================================================================
 * 10. void sha256_tweak_T_shani(const uint32_t midstate[8],
 *                               const uint8_t *blocks,
 *                               size_t nblocks,
 *                               uint8_t out16[16])
 *
 * Multi-block SHA-NI starting from midstate[8] and writing first 16 BE bytes
 * directly to out16 (skips E..H unshuffle & C bswap loop!).
 * ============================================================================ */
.globl sha256_tweak_T_shani
.type sha256_tweak_T_shani, @function
.p2align 5
sha256_tweak_T_shani:
    leaq        .Lsha256_k(%rip), %r8
    movdqa      .Lshuf_be32(%rip), %xmm11

    movdqu      0(%rdi), %xmm3
    movdqu      16(%rdi), %xmm4
    pshufd      $0xb1, %xmm3, %xmm3
    pshufd      $0x1b, %xmm4, %xmm2
    movdqa      %xmm3, %xmm1
    palignr     $8, %xmm2, %xmm1
    pblendw     $0xf0, %xmm3, %xmm2
    jmp         .Lt_loop

/* Fast entry taking pre-converted mid_shani[8] (mid_st0, mid_st1) directly! */
.globl sha256_tweak_T_mid_shani
.type sha256_tweak_T_mid_shani, @function
.p2align 5
sha256_tweak_T_mid_shani:
    leaq        .Lsha256_k(%rip), %r8
    movdqa      .Lshuf_be32(%rip), %xmm11
    movdqu      0(%rdi), %xmm1
    movdqu      16(%rdi), %xmm2

.p2align 4
.Lt_loop:
    movdqa      %xmm1, %xmm9
    movdqa      %xmm2, %xmm10

    movdqu      0(%rsi), %xmm4
    pshufb      %xmm11, %xmm4
    movdqu      16(%rsi), %xmm5
    pshufb      %xmm11, %xmm5
    movdqu      32(%rsi), %xmm6
    pshufb      %xmm11, %xmm6
    movdqu      48(%rsi), %xmm7
    pshufb      %xmm11, %xmm7

    movdqa      %xmm4, %xmm0
    paddd       0(%r8), %xmm0
    sha256rnds2 %xmm1, %xmm2
    pshufd      $0x0e, %xmm0, %xmm0
    sha256rnds2 %xmm2, %xmm1

    call        .Lshani_1x_r4_63

    paddd       %xmm9, %xmm1
    paddd       %xmm10, %xmm2

    addq        $64, %rsi
    decq        %rdx
    jnz         .Lt_loop

    pshufd      $0x1b, %xmm1, %xmm1
    pshufd      $0xb1, %xmm2, %xmm2
    pblendw     $0xf0, %xmm2, %xmm1
    pshufb      %xmm11, %xmm1
    movdqu      %xmm1, 0(%rcx)
    ret
.size sha256_tweak_T_shani, .-sha256_tweak_T_shani

/* ============================================================================
 * 9. void sha256_2x_iv_1blk_shani(const uint8_t blk_a[64],
 *                                 const uint8_t blk_b[64],
 *                                 uint32_t out_a[8],
 *                                 uint32_t out_b[8])
 *
 * Compresses two independent initial SHA-256 blocks from SHA256_IV simultaneously
 * using 2-way interleaved SHA-NI (used to overlap pk_seed midstate with H_msg block 0!).
 * ============================================================================ */
.globl sha256_2x_iv_1blk_shani
.type sha256_2x_iv_1blk_shani, @function
.p2align 5
sha256_2x_iv_1blk_shani:
    leaq        .Lsha256_k(%rip), %r8
    movdqa      .Lshuf_be32(%rip), %xmm0

    movdqa      .Lsha256_iv_st0(%rip), %xmm1
    movdqa      .Lsha256_iv_st1(%rip), %xmm2
    movdqa      %xmm1, %xmm9
    movdqa      %xmm2, %xmm10

    movdqu      0(%rdi), %xmm4
    pshufb      %xmm0, %xmm4
    movdqu      16(%rdi), %xmm5
    pshufb      %xmm0, %xmm5
    movdqu      32(%rdi), %xmm6
    pshufb      %xmm0, %xmm6
    movdqu      48(%rdi), %xmm7
    pshufb      %xmm0, %xmm7

    movdqu      0(%rsi), %xmm12
    pshufb      %xmm0, %xmm12
    movdqu      16(%rsi), %xmm13
    pshufb      %xmm0, %xmm13
    movdqu      32(%rsi), %xmm14
    pshufb      %xmm0, %xmm14
    movdqu      48(%rsi), %xmm15
    pshufb      %xmm0, %xmm15

    /* Rounds 0-3 interleaved */
    movdqa      0(%r8), %xmm11
    movdqa      %xmm4, %xmm0
    paddd       %xmm11, %xmm0
    sha256rnds2 %xmm1, %xmm2
    pshufd      $0x0e, %xmm0, %xmm3

    movdqa      %xmm12, %xmm0
    paddd       %xmm11, %xmm0
    sha256rnds2 %xmm9, %xmm10
    pshufd      $0x0e, %xmm0, %xmm8

    movdqa      %xmm3, %xmm0
    sha256rnds2 %xmm2, %xmm1

    movdqa      %xmm8, %xmm0
    sha256rnds2 %xmm10, %xmm9

    call        .Lshani_2x_r4_63

    movdqa      .Lsha256_iv_st0(%rip), %xmm3
    movdqa      .Lsha256_iv_st1(%rip), %xmm8

    paddd       %xmm3, %xmm1
    paddd       %xmm8, %xmm2
    pshufd      $0x1b, %xmm1, %xmm1
    pshufd      $0xb1, %xmm2, %xmm2
    movdqa      %xmm1, %xmm0
    pblendw     $0xf0, %xmm2, %xmm1
    palignr     $8, %xmm0, %xmm2
    movdqu      %xmm1, 0(%rdx)
    movdqu      %xmm2, 16(%rdx)

    paddd       %xmm3, %xmm9
    paddd       %xmm8, %xmm10
    pshufd      $0x1b, %xmm9, %xmm9
    pshufd      $0xb1, %xmm10, %xmm10
    movdqa      %xmm9, %xmm0
    pblendw     $0xf0, %xmm10, %xmm9
    palignr     $8, %xmm0, %xmm10
    movdqu      %xmm9, 0(%rcx)
    movdqu      %xmm10, 16(%rcx)
    ret
.size sha256_2x_iv_1blk_shani, .-sha256_2x_iv_1blk_shani

/* ============================================================================
 * 11. void sha256_sf_prologue_shani(
 *         const uint8_t pk_blk[64],      // rdi
 *         const uint8_t *inbuf,          // rsi (>= 2 blocks, padded)
 *         size_t in_nblocks,             // rdx (>= 2)
 *         uint64_t leaf_h_idx_cnt,       // rcx: leaf_index (u64)
 *         uint32_t height_and_cnt,       // r8d: (leaf_height) | (counter << 16)
 *         uint32_t out_mid[16],          // r9:  [0..7]=midstate[8], [8..15]=mid_shani[8]
 *         uint8_t out_hashed[16]         // [rsp+8]
 *     )
 *
 * Fully fused stateful prologue:
 *   1. 2-way interleaved SHA-NI: pk_seed midstate || H_msg_sf inner block 0
 *   2. Remaining blocks of H_msg_sf inner (zero state conversion!)
 *   3. H_msg_sf outer (2 blocks, inner stays in XMM host-u32 — zero stack/bswap!)
 *   4. H_grind (1 block, mid_st0/1 & outer digest stay in XMM — zero stack/bswap!)
 *   5. Writes midstate[8], mid_shani[8], and hashed[16] (BE)!
 * ============================================================================ */
.globl sha256_sf_prologue_shani
.type sha256_sf_prologue_shani, @function
.p2align 5
sha256_sf_prologue_shani:
    pushq       %rbx
    pushq       %r12
    pushq       %r13
    /* Args shifted by 24 bytes: out_hashed = 32(%rsp) */
    movq        32(%rsp), %r12          /* r12 = out_hashed */
    movq        %rcx, %r10              /* r10 = leaf_index */
    movl        %r8d, %r11d             /* r11d = height | (counter << 16) */
    movq        %rsi, %r13              /* r13 = inbuf (saves R||pk_seed at 0..31!) */
    movq        %rdx, %rbx              /* rbx = in_nblocks */

    leaq        .Lsha256_k(%rip), %r8
    movdqa      .Lshuf_be32(%rip), %xmm0

    /* Step 1: 2-way interleaved pk_seed (A) || inbuf block 0 (B) */
    movdqa      .Lsha256_iv_st0(%rip), %xmm1
    movdqa      .Lsha256_iv_st1(%rip), %xmm2
    movdqa      %xmm1, %xmm9
    movdqa      %xmm2, %xmm10

    movdqu      0(%rdi), %xmm4
    pshufb      %xmm0, %xmm4
    pxor        %xmm5, %xmm5            /* pk_blk[16..63] == 0! */
    pxor        %xmm6, %xmm6
    pxor        %xmm7, %xmm7

    movdqu      0(%rsi), %xmm12
    pshufb      %xmm0, %xmm12
    movdqu      16(%rsi), %xmm13
    pshufb      %xmm0, %xmm13
    movdqu      32(%rsi), %xmm14
    pshufb      %xmm0, %xmm14
    movdqu      48(%rsi), %xmm15
    pshufb      %xmm0, %xmm15

    movdqa      0(%r8), %xmm11
    movdqa      %xmm4, %xmm0
    paddd       %xmm11, %xmm0
    sha256rnds2 %xmm1, %xmm2
    pshufd      $0x0e, %xmm0, %xmm3

    movdqa      %xmm12, %xmm0
    paddd       %xmm11, %xmm0
    sha256rnds2 %xmm9, %xmm10
    pshufd      $0x0e, %xmm0, %xmm8

    movdqa      %xmm3, %xmm0
    sha256rnds2 %xmm2, %xmm1

    movdqa      %xmm8, %xmm0
    sha256rnds2 %xmm10, %xmm9

    call        .Lshani_2x_r4_63

    movdqa      .Lsha256_iv_st0(%rip), %xmm3
    movdqa      .Lsha256_iv_st1(%rip), %xmm8
    paddd       %xmm3, %xmm1            /* xmm1 = mid_st0 */
    paddd       %xmm8, %xmm2            /* xmm2 = mid_st1 */
    paddd       %xmm3, %xmm9            /* xmm9 = inner_st0 */
    paddd       %xmm8, %xmm10           /* xmm10 = inner_st1 */

    /* Save mid_shani[8] at 32..63(%r9) and midstate[8] at 0..31(%r9) */
    movdqu      %xmm1, 32(%r9)
    movdqu      %xmm2, 48(%r9)
    pshufd      $0x1b, %xmm1, %xmm3
    pshufd      $0xb1, %xmm2, %xmm4
    movdqa      %xmm3, %xmm0
    pblendw     $0xf0, %xmm4, %xmm3
    palignr     $8, %xmm0, %xmm4
    movdqu      %xmm3, 0(%r9)
    movdqu      %xmm4, 16(%r9)

    /* Move inner_st0/1 into xmm1/xmm2 for Step 2 (mid_st0/1 saved in 32(%r9)/48(%r9)!) */
    movdqa      %xmm9, %xmm1
    movdqa      %xmm10, %xmm2
    movdqa      .Lshuf_be32(%rip), %xmm11
    addq        $64, %rsi
    decq        %rbx                    /* remaining blocks >= 1 */
    cmpq        $1, %rbx
    je          .Lsfp_in_last

.p2align 4
.Lsfp_in_loop:
    movdqa      %xmm1, %xmm9
    movdqa      %xmm2, %xmm10

    movdqu      0(%rsi), %xmm4
    pshufb      %xmm11, %xmm4
    movdqu      16(%rsi), %xmm5
    pshufb      %xmm11, %xmm5
    movdqu      32(%rsi), %xmm6
    pshufb      %xmm11, %xmm6
    movdqu      48(%rsi), %xmm7
    pshufb      %xmm11, %xmm7

    movdqa      %xmm4, %xmm0
    paddd       0(%r8), %xmm0
    sha256rnds2 %xmm1, %xmm2
    pshufd      $0x0e, %xmm0, %xmm0
    sha256rnds2 %xmm2, %xmm1

    call        .Lshani_1x_r4_63

    paddd       %xmm9, %xmm1
    paddd       %xmm10, %xmm2
    addq        $64, %rsi
    decq        %rbx
    cmpq        $1, %rbx
    jne         .Lsfp_in_loop

.Lsfp_in_last:
    /* Last block of inner: OVERLAP outer block 0 rounds 0..7 (R || pk_seed) into rounds 48..55! */
    movdqa      %xmm1, %xmm9
    movdqa      %xmm2, %xmm10

    movdqu      0(%rsi), %xmm4
    pshufb      %xmm11, %xmm4
    movdqu      16(%rsi), %xmm5
    pshufb      %xmm11, %xmm5
    movdqu      32(%rsi), %xmm6
    pshufb      %xmm11, %xmm6
    movdqu      48(%rsi), %xmm7
    pshufb      %xmm11, %xmm7

    movdqa      %xmm4, %xmm0
    paddd       0(%r8), %xmm0
    sha256rnds2 %xmm1, %xmm2
    pshufd      $0x0e, %xmm0, %xmm0
    sha256rnds2 %xmm2, %xmm1

    call        .Lshani_1x_r4_47

    /* Load R (xmm12), pk_seed (xmm15) and IV (xmm13, xmm14) for overlapped outer block 0 r0..7! */
    movdqu      0(%r13), %xmm12
    pshufb      %xmm11, %xmm12
    movdqu      16(%r13), %xmm15
    pshufb      %xmm11, %xmm15
    movdqa      .Lsha256_iv_st0(%rip), %xmm13
    movdqa      .Lsha256_iv_st1(%rip), %xmm14

    call        .Lshani_1x_r48_63_next_r8

    paddd       %xmm9, %xmm1
    paddd       %xmm10, %xmm2

    /* Convert inner (xmm1, xmm2) -> host u32 MSG2=inner_abcd (xmm6), MSG3=inner_efgh (xmm7)! */
    pshufd      $0x1b, %xmm1, %xmm6
    pshufd      $0xb1, %xmm2, %xmm7
    movdqa      %xmm6, %xmm0
    pblendw     $0xf0, %xmm7, %xmm6     /* MSG2 = inner[0..3] */
    palignr     $8, %xmm0, %xmm7        /* MSG3 = inner[4..7] */

    /* Step 3: Outer H_msg_sf Block 0 starting directly at ROUND 8! */
    movdqa      %xmm13, %xmm1
    movdqa      %xmm14, %xmm2
    movdqa      %xmm12, %xmm4           /* already has sha256msg1(pk_seed, R)! */
    movdqa      %xmm15, %xmm5           /* pk_seed */
    movdqa      .Lsha256_iv_st0(%rip), %xmm9
    movdqa      .Lsha256_iv_st1(%rip), %xmm10

    call        .Lshani_1x_r8_63
    paddd       %xmm9, %xmm1
    paddd       %xmm10, %xmm2

    /* Reload mid_st0/mid_st1 into xmm14/xmm15 and shuf_be32 into xmm11 */
    movdqu      32(%r9), %xmm14
    movdqu      48(%r9), %xmm15
    movdqa      .Lshuf_be32(%rip), %xmm11

    /* Outer Block 1: leaf(9B) || 0x80 || 0..0 || 584
     * Precompute leaf_w0 (eax), leaf_w1 (edx), leaf_w2_hi (ecx = (idx&0xff)<<24) */
    movq        %r10, %rax
    shrq        $40, %rax
    movzbl      %r11b, %ecx             /* leaf_height */
    shll        $24, %ecx
    orl         %ecx, %eax              /* eax = W0 */
    movq        %r10, %rdx
    shrq        $8, %rdx                /* edx = W1 */
    movl        %r10d, %ecx
    shll        $24, %ecx               /* ecx = (idx & 0xff) << 24 */

    movd        %eax, %xmm4
    pinsrd      $1, %edx, %xmm4
    movl        %ecx, %esi
    orl         $0x00800000, %esi
    pinsrd      $2, %esi, %xmm4         /* MSG0 = [W0, W1, (idx<<24)|0x800000, 0] */
    pxor        %xmm5, %xmm5
    pxor        %xmm6, %xmm6
    movdqa      .Lsf_outer_msg3(%rip), %xmm7

    movdqa      %xmm1, %xmm9
    movdqa      %xmm2, %xmm10
    movdqa      %xmm4, %xmm0
    paddd       0(%r8), %xmm0
    sha256rnds2 %xmm1, %xmm2
    pshufd      $0x0e, %xmm0, %xmm0
    sha256rnds2 %xmm2, %xmm1
    call        .Lshani_1x_r4_63
    paddd       %xmm9, %xmm1
    paddd       %xmm10, %xmm2

    /* Convert outer digest (xmm1, xmm2) -> host u32 D0..D3 (xmm12), D4..D7 (xmm13)! */
    pshufd      $0x1b, %xmm1, %xmm12
    pshufd      $0xb1, %xmm2, %xmm13
    movdqa      %xmm12, %xmm0
    pblendw     $0xf0, %xmm13, %xmm12   /* D0..D3 */
    palignr     $8, %xmm0, %xmm13       /* D4..D7 */

    /* Step 4: H_grind (1 block from mid_st0=xmm14, mid_st1=xmm15) */
    movdqa      .Lshuf_g_m0(%rip), %xmm3
    movdqa      .Lshuf_g_m1a(%rip), %xmm8

    /* MSG0 = [W0, W1, (idx<<24)|(22<<16)|(D0>>16), (D0<<16)|(D1>>16)] */
    movd        %eax, %xmm4
    pinsrd      $1, %edx, %xmm4
    orl         $0x00160000, %ecx       /* ADRS_SF_WOTS_C_GRIND = 22 = 0x16 */
    pinsrd      $2, %ecx, %xmm4
    movdqa      %xmm12, %xmm0
    pshufb      %xmm3, %xmm0
    por         %xmm0, %xmm4            /* MSG0 */

    /* MSG1 = [(D1<<16)|(D2>>16), (D2<<16)|(D3>>16), (D3<<16)|(D4>>16), (D4<<16)|(D5>>16)] */
    movdqa      %xmm12, %xmm5
    pshufb      %xmm8, %xmm5
    movdqa      %xmm13, %xmm0
    pshufb      %xmm3, %xmm0
    por         %xmm0, %xmm5            /* MSG1 */

    /* MSG2 = [(D5<<16)|(D6>>16), (D6<<16)|(D7>>16), D7<<16, 0] */
    movdqa      %xmm13, %xmm6
    pshufb      %xmm8, %xmm6            /* MSG2 */

    /* MSG3 = [counter, 0x80000000, 0, 928] */
    shrl        $16, %r11d              /* counter */
    movd        %r11d, %xmm7
    por         .Lg_pad_msg3(%rip), %xmm7 /* MSG3 */

    movdqa      %xmm14, %xmm1           /* mid_st0 */
    movdqa      %xmm15, %xmm2           /* mid_st1 */
    movdqa      %xmm4, %xmm0
    paddd       0(%r8), %xmm0
    sha256rnds2 %xmm1, %xmm2
    pshufd      $0x0e, %xmm0, %xmm0
    sha256rnds2 %xmm2, %xmm1
    call        .Lshani_1x_r4_63
    paddd       %xmm14, %xmm1
    paddd       %xmm15, %xmm2

    /* Output hashed[16] (BE) to r12 */
    pshufd      $0x1b, %xmm1, %xmm1
    pshufd      $0xb1, %xmm2, %xmm2
    pblendw     $0xf0, %xmm2, %xmm1
    pshufb      %xmm11, %xmm1
    movdqu      %xmm1, 0(%r12)

    popq        %r13
    popq        %r12
    popq        %rbx
    ret
.size sha256_sf_prologue_shani, .-sha256_sf_prologue_shani

/* ============================================================================
 * 12. void sha256_sl_prologue_shani(
 *         const uint8_t pk_blk[64],      // rdi
 *         const uint8_t *inbuf,          // rsi (>= 2 blocks, padded)
 *         size_t in_nblocks,             // rdx (>= 2)
 *         uint32_t out_mid[16],          // rcx: [0..7]=midstate[8], [8..15]=mid_shani[8]
 *         uint8_t out_digest[32]         // r8
 *     )
 *
 * Fully fused stateless prologue (pk_seed midstate || H_msg_sl inner + outer).
 * ============================================================================ */
.globl sha256_sl_prologue_shani
.type sha256_sl_prologue_shani, @function
.p2align 5
sha256_sl_prologue_shani:
    pushq       %rbx
    pushq       %r12
    pushq       %r13
    movq        %rcx, %r9               /* r9  = out_mid */
    movq        %r8,  %r12              /* r12 = out_digest */
    movq        %rsi, %r13              /* r13 = inbuf */
    movq        %rdx, %rbx              /* rbx = in_nblocks */

    leaq        .Lsha256_k(%rip), %r8
    movdqa      .Lshuf_be32(%rip), %xmm0

    movdqa      .Lsha256_iv_st0(%rip), %xmm1
    movdqa      .Lsha256_iv_st1(%rip), %xmm2
    movdqa      %xmm1, %xmm9
    movdqa      %xmm2, %xmm10

    movdqu      0(%rdi), %xmm4
    pshufb      %xmm0, %xmm4
    pxor        %xmm5, %xmm5
    pxor        %xmm6, %xmm6
    pxor        %xmm7, %xmm7

    movdqu      0(%rsi), %xmm12
    pshufb      %xmm0, %xmm12
    movdqu      16(%rsi), %xmm13
    pshufb      %xmm0, %xmm13
    movdqu      32(%rsi), %xmm14
    pshufb      %xmm0, %xmm14
    movdqu      48(%rsi), %xmm15
    pshufb      %xmm0, %xmm15

    movdqa      0(%r8), %xmm11
    movdqa      %xmm4, %xmm0
    paddd       %xmm11, %xmm0
    sha256rnds2 %xmm1, %xmm2
    pshufd      $0x0e, %xmm0, %xmm3

    movdqa      %xmm12, %xmm0
    paddd       %xmm11, %xmm0
    sha256rnds2 %xmm9, %xmm10
    pshufd      $0x0e, %xmm0, %xmm8

    movdqa      %xmm3, %xmm0
    sha256rnds2 %xmm2, %xmm1
    movdqa      %xmm8, %xmm0
    sha256rnds2 %xmm10, %xmm9

    call        .Lshani_2x_r4_63

    movdqa      .Lsha256_iv_st0(%rip), %xmm3
    movdqa      .Lsha256_iv_st1(%rip), %xmm8
    paddd       %xmm3, %xmm1
    paddd       %xmm8, %xmm2
    paddd       %xmm3, %xmm9
    paddd       %xmm8, %xmm10

    /* Store mid_shani[8] and midstate[8] */
    movdqu      %xmm1, 32(%r9)
    movdqu      %xmm2, 48(%r9)
    pshufd      $0x1b, %xmm1, %xmm3
    pshufd      $0xb1, %xmm2, %xmm4
    movdqa      %xmm3, %xmm0
    pblendw     $0xf0, %xmm4, %xmm3
    palignr     $8, %xmm0, %xmm4
    movdqu      %xmm3, 0(%r9)
    movdqu      %xmm4, 16(%r9)

    movdqa      %xmm9, %xmm1
    movdqa      %xmm10, %xmm2
    movdqa      .Lshuf_be32(%rip), %xmm11
    addq        $64, %rsi
    decq        %rbx
    cmpq        $1, %rbx
    je          .Lslp_in_last

.p2align 4
.Lslp_in_loop:
    movdqa      %xmm1, %xmm9
    movdqa      %xmm2, %xmm10
    movdqu      0(%rsi), %xmm4
    pshufb      %xmm11, %xmm4
    movdqu      16(%rsi), %xmm5
    pshufb      %xmm11, %xmm5
    movdqu      32(%rsi), %xmm6
    pshufb      %xmm11, %xmm6
    movdqu      48(%rsi), %xmm7
    pshufb      %xmm11, %xmm7

    movdqa      %xmm4, %xmm0
    paddd       0(%r8), %xmm0
    sha256rnds2 %xmm1, %xmm2
    pshufd      $0x0e, %xmm0, %xmm0
    sha256rnds2 %xmm2, %xmm1
    call        .Lshani_1x_r4_63
    paddd       %xmm9, %xmm1
    paddd       %xmm10, %xmm2
    addq        $64, %rsi
    decq        %rbx
    cmpq        $1, %rbx
    jne         .Lslp_in_loop

.Lslp_in_last:
    /* Last block of inner: OVERLAP outer block 0 rounds 0..7 (R || pk_seed) into rounds 48..55! */
    movdqa      %xmm1, %xmm9
    movdqa      %xmm2, %xmm10
    movdqu      0(%rsi), %xmm4
    pshufb      %xmm11, %xmm4
    movdqu      16(%rsi), %xmm5
    pshufb      %xmm11, %xmm5
    movdqu      32(%rsi), %xmm6
    pshufb      %xmm11, %xmm6
    movdqu      48(%rsi), %xmm7
    pshufb      %xmm11, %xmm7

    movdqa      %xmm4, %xmm0
    paddd       0(%r8), %xmm0
    sha256rnds2 %xmm1, %xmm2
    pshufd      $0x0e, %xmm0, %xmm0
    sha256rnds2 %xmm2, %xmm1
    call        .Lshani_1x_r4_47

    movdqu      0(%r13), %xmm12
    pshufb      %xmm11, %xmm12
    movdqu      16(%r13), %xmm15
    pshufb      %xmm11, %xmm15
    movdqa      .Lsha256_iv_st0(%rip), %xmm13
    movdqa      .Lsha256_iv_st1(%rip), %xmm14
    call        .Lshani_1x_r48_63_next_r8

    paddd       %xmm9, %xmm1
    paddd       %xmm10, %xmm2

    /* Outer Block 0 starting directly at ROUND 8! */
    pshufd      $0x1b, %xmm1, %xmm6
    pshufd      $0xb1, %xmm2, %xmm7
    movdqa      %xmm6, %xmm0
    pblendw     $0xf0, %xmm7, %xmm6
    palignr     $8, %xmm0, %xmm7

    movdqa      %xmm13, %xmm1
    movdqa      %xmm14, %xmm2
    movdqa      %xmm12, %xmm4
    movdqa      %xmm15, %xmm5
    movdqa      .Lsha256_iv_st0(%rip), %xmm9
    movdqa      .Lsha256_iv_st1(%rip), %xmm10
    call        .Lshani_1x_r8_63
    paddd       %xmm9, %xmm1
    paddd       %xmm10, %xmm2
    movdqa      .Lshuf_be32(%rip), %xmm11

    /* Outer Block 1: 0x00000000 || 0x80 || zeros || 544 */
    movdqa      .Lsl_outer_msg0(%rip), %xmm4
    pxor        %xmm5, %xmm5
    pxor        %xmm6, %xmm6
    movdqa      .Lsl_outer_msg3(%rip), %xmm7

    movdqa      %xmm1, %xmm9
    movdqa      %xmm2, %xmm10
    movdqa      %xmm4, %xmm0
    paddd       0(%r8), %xmm0
    sha256rnds2 %xmm1, %xmm2
    pshufd      $0x0e, %xmm0, %xmm0
    sha256rnds2 %xmm2, %xmm1
    call        .Lshani_1x_r4_63
    paddd       %xmm9, %xmm1
    paddd       %xmm10, %xmm2

    /* Output digest[32] (BE) to r12 */
    pshufd      $0x1b, %xmm1, %xmm1
    pshufd      $0xb1, %xmm2, %xmm2
    movdqa      %xmm1, %xmm0
    pblendw     $0xf0, %xmm2, %xmm1
    palignr     $8, %xmm0, %xmm2
    pshufb      %xmm11, %xmm1
    pshufb      %xmm11, %xmm2
    movdqu      %xmm1, 0(%r12)
    movdqu      %xmm2, 16(%r12)

    popq        %r13
    popq        %r12
    popq        %rbx
    ret
.size sha256_sl_prologue_shani, .-sha256_sl_prologue_shani

/* ============================================================================
 * 13. void sha256_precomp_r4_both_shani(const uint32_t mid_pair[16],
 *                                       uint64_t w01,
 *                                       uint64_t w23,
 *                                       void *ctx512,
 *                                       uint32_t *r4_shani_or_null)
 *
 * Zero-STLF register-argument precomp: takes host-u32 (w0|w1<<32, w2|w3<<32)
 * directly in %rsi/%rdx (zero adrs16 stack buffer, zero bswap/pshufb!).
 * Overlaps 2x sha256rnds2 in parallel with GPR c16..c17_h computation!
 * ============================================================================ */
.globl sha256_precomp_r4_both_shani
.type sha256_precomp_r4_both_shani, @function
.p2align 5
sha256_precomp_r4_both_shani:
    /* Copy mid[0..7] -> ctx512->mid[0..7] */
    movdqu      0(%rdi), %xmm0
    movdqu      16(%rdi), %xmm3
    movdqu      %xmm0, 0(%rcx)
    movdqu      %xmm3, 16(%rcx)

    /* Load mid_st0, mid_st1 and assemble W0..W3 directly from %rsi, %rdx */
    movdqu      32(%rdi), %xmm1
    movdqu      48(%rdi), %xmm2
    movq        %rsi, %xmm4
    pinsrq      $1, %rdx, %xmm4
    movdqu      %xmm4, 64(%rcx)

    testq       %r8, %r8
    jz          .Lprb_no_shani_pre
    movdqu      %xmm1, 0(%r8)
    movdqu      %xmm2, 16(%r8)
    movdqu      %xmm4, 64(%r8)
.Lprb_no_shani_pre:

    /* Kick off 2x sha256rnds2 immediately so they run in parallel with GPRs */
    leaq        .Lsha256_k(%rip), %r10
    movdqa      %xmm4, %xmm0
    paddd       0(%r10), %xmm0
    sha256rnds2 %xmm1, %xmm2
    pshufd      $0x0e, %xmm0, %xmm0
    sha256rnds2 %xmm2, %xmm1

    /* Extract host-u32 w0..w3 from %rsi, %rdx (zero memory loads, zero bswap!) */
    movl        %esi, %eax              /* w0 */
    shrq        $32, %rsi               /* esi = w1 */
    movl        %edx, %r9d              /* w2 */
    shrq        $32, %rdx               /* edx = w3 */

    /* c16 = w0 + sha_s0(w1) */
    movl        %esi, %r11d
    rorl        $7, %r11d
    movl        %esi, %edi
    rorl        $18, %edi
    xorl        %edi, %r11d
    movl        %esi, %edi
    shrl        $3, %edi
    xorl        %edi, %r11d
    addl        %eax, %r11d
    movl        %r11d, 80(%rcx)

    /* t = w1 + sha_s0(w2); sha_s1(816)=0x01fe0000; sha_s1(944)=0x01ae0000 */
    movl        %r9d, %r11d
    rorl        $7, %r11d
    movl        %r9d, %edi
    rorl        $18, %edi
    xorl        %edi, %r11d
    movl        %r9d, %edi
    shrl        $3, %edi
    xorl        %edi, %r11d
    addl        %esi, %r11d
    leal        0x01fe0000(%r11), %eax  /* c17_f */
    leal        0x01ae0000(%r11), %edi  /* c17_h */
    movl        %eax, 84(%rcx)
    movl        %edi, 100(%rcx)
    movl        %eax, %r11d
    addl        $0xefbe4786, %r11d      /* k17_c17_f */
    movl        %r11d, 96(%rcx)

    /* c18 = w2 + sha_s0(w3) */
    movl        %edx, %r11d
    rorl        $7, %r11d
    movl        %edx, %edi
    rorl        $18, %edi
    xorl        %edi, %r11d
    movl        %edx, %edi
    shrl        $3, %edi
    xorl        %edi, %r11d
    addl        %r9d, %r11d
    movl        %r11d, 88(%rcx)

    /* c19_f = w3 + sha_s1(c17_f) */
    movl        %eax, %r11d
    rorl        $17, %r11d
    movl        %eax, %edi
    rorl        $19, %edi
    xorl        %edi, %r11d
    shrl        $10, %eax
    xorl        %eax, %r11d
    addl        %edx, %r11d
    movl        %r11d, 92(%rcx)

    testq       %r8, %r8
    jz          .Lprb_no_shani_post
    movdqu      %xmm1, 32(%r8)
    movdqu      %xmm2, 48(%r8)
.Lprb_no_shani_post:

    /* Unpack r4_st0 (xmm1), r4_st1 (xmm2) -> ctx512->r4[0..7] */
    pshufd      $0x1b, %xmm1, %xmm3
    pshufd      $0xb1, %xmm2, %xmm4
    movdqa      %xmm3, %xmm5
    pblendw     $0xf0, %xmm4, %xmm3
    palignr     $8, %xmm5, %xmm4
    movdqu      %xmm3, 32(%rcx)
    movdqu      %xmm4, 48(%rcx)
    ret
.size sha256_precomp_r4_both_shani, .-sha256_precomp_r4_both_shani

/* ============================================================================
 * 14. Fused T_sf (remaining blocks) + FXMSS Merkle path (with optional pre-hashed
 *     T_sf prefix from 2-way T||WOTS tail overlap!)
 * ============================================================================ */
.globl sha256_tweak_T_rem_and_fxmss_mid_shani
.type sha256_tweak_T_rem_and_fxmss_mid_shani, @function
.p2align 5
sha256_tweak_T_rem_and_fxmss_mid_shani:
    /* rdi=mid_shani, rsi=cur_t_st, rdx=t_blocks_cur, ecx=h|(d<<8)|(n_rem<<24),
     * r8=leaf_index, r9=auth_path, 8(%rsp)=out_root */
    movq        %r9, %r10               /* auth_path */
    movq        %r8, %r11               /* leaf_index */
    movq        8(%rsp), %r9            /* out_root */
    leaq        .Lsha256_k(%rip), %r8
    movdqa      .Lshuf_be32(%rip), %xmm11
    movdqu      0(%rdi), %xmm14         /* mid_st0 (for FXMSS) */
    movdqu      16(%rdi), %xmm15        /* mid_st1 (for FXMSS) */
    movdqu      0(%rsi), %xmm1          /* cur T st0 */
    movdqu      16(%rsi), %xmm2         /* cur T st1 */
    movq        %rdx, %rsi              /* t_blocks_cur */
    movl        %ecx, %eax
    shrl        $24, %eax
    decl        %eax                    /* n_rem - 1 blocks before final block */
    andl        $0x00ffffff, %ecx
    movl        %ecx, %edi              /* height | (depth << 8) */
    testl       %eax, %eax
    jz          .Ltfx_final_blk
    jmp         .Ltfx_t_loop
.size sha256_tweak_T_rem_and_fxmss_mid_shani, .-sha256_tweak_T_rem_and_fxmss_mid_shani

.globl sha256_tweak_T_and_fxmss_mid_shani
.type sha256_tweak_T_and_fxmss_mid_shani, @function
.p2align 5
sha256_tweak_T_and_fxmss_mid_shani:
    movq        %r8, %r10               /* auth_path */
    movq        %rcx, %r11              /* leaf_index */
    leaq        .Lsha256_k(%rip), %r8
    movdqa      .Lshuf_be32(%rip), %xmm11
    movdqu      0(%rdi), %xmm1          /* mid_st0 */
    movdqu      16(%rdi), %xmm2         /* mid_st1 */
    movdqa      %xmm1, %xmm14
    movdqa      %xmm2, %xmm15
    movl        %edx, %edi              /* height | (depth << 8) */
    movl        $8, %eax                /* first 8 blocks of 9-block T_sf */

.p2align 4
.Ltfx_t_loop:
    movdqa      %xmm1, %xmm9
    movdqa      %xmm2, %xmm10

    movdqu      0(%rsi), %xmm4
    pshufb      %xmm11, %xmm4
    movdqu      16(%rsi), %xmm5
    pshufb      %xmm11, %xmm5
    movdqu      32(%rsi), %xmm6
    pshufb      %xmm11, %xmm6
    movdqu      48(%rsi), %xmm7
    pshufb      %xmm11, %xmm7

    movdqa      %xmm4, %xmm0
    paddd       0(%r8), %xmm0
    sha256rnds2 %xmm1, %xmm2
    pshufd      $0x0e, %xmm0, %xmm0
    sha256rnds2 %xmm2, %xmm1

    call        .Lshani_1x_r4_63

    paddd       %xmm9, %xmm1
    paddd       %xmm10, %xmm2

    addq        $64, %rsi
    decl        %eax
    jnz         .Ltfx_t_loop

.Ltfx_final_blk:
    /* 9th (final) block of T_sf: save block-8 state in 16B-aligned SysV red zone
     * (-40(%rsp) and -24(%rsp) are 16B-aligned since entry %rsp == 8 mod 16!) */
    movdqa      %xmm1, -40(%rsp)
    movdqa      %xmm2, -24(%rsp)
    movdqa      %xmm14, %xmm9           /* mid_st0 */
    movdqa      %xmm15, %xmm10          /* mid_st1 */

    movdqu      0(%rsi), %xmm4
    pshufb      %xmm11, %xmm4
    movdqu      16(%rsi), %xmm5
    pshufb      %xmm11, %xmm5
    movdqu      32(%rsi), %xmm6
    pshufb      %xmm11, %xmm6
    movdqu      48(%rsi), %xmm7
    pshufb      %xmm11, %xmm7

    movdqa      %xmm4, %xmm0
    paddd       0(%r8), %xmm0
    sha256rnds2 %xmm1, %xmm2
    pshufd      $0x0e, %xmm0, %xmm0
    sha256rnds2 %xmm2, %xmm1

    call        .Lshani_1x_r4_47

    /* Unpack leaf_height -> esi, leaf_depth -> ecx, leaf_index -> rdx */
    movzbl      %dil, %esi
    movl        %edi, %ecx
    shrl        $8, %ecx
    movq        %r11, %rdx
    testl       %ecx, %ecx
    jz          .Ltfx_no_path

    /* Build FXMSS Level 0 m0_next (xmm15) and overlap rounds 0..3 into rounds 48..51! */
    incl        %esi                    /* parent_height = leaf_height + 1 */
    movq        %rdx, %rdi
    shrq        $1, %rdi                /* parent_index = leaf_index >> 1 */
    movq        %rdi, %r11
    shrq        $40, %r11
    movl        %esi, %eax
    shll        $24, %eax
    orl         %r11d, %eax
    movq        %rdi, %r11
    shrq        $8, %r11
    movd        %eax, %xmm15
    pinsrd      $1, %r11d, %xmm15
    movl        %edi, %eax
    shll        $24, %eax
    orl         $0x00120000, %eax
    pinsrd      $2, %eax, %xmm15

    movdqa      %xmm9, %xmm13           /* st0_next = mid_st0 */
    movdqa      %xmm10, %xmm14          /* st1_next = mid_st1 */
    movdqa      %xmm15, %xmm12
    paddd       0(%r8), %xmm12          /* WK0..3 for Level 0 */

    call        .Lshani_1x_r48_63_next_r4

    paddd       -40(%rsp), %xmm1
    paddd       -24(%rsp), %xmm2
    jmp         .Lfx_pipelined

.Ltfx_no_path:
    SHANI_1X_ROUNDS_48_TO_63
    paddd       -40(%rsp), %xmm1
    paddd       -24(%rsp), %xmm2
    jmp         .Lfx_store_from_st
.size sha256_tweak_T_and_fxmss_mid_shani, .-sha256_tweak_T_and_fxmss_mid_shani

/* ============================================================================
 * 15. Fused T_sl (remaining blocks) + XMSS r4 precomp + 9-level XMSS path!
 * ============================================================================ */
.globl sha256_tweak_T_rem_and_xmss_mid_shani
.type sha256_tweak_T_rem_and_xmss_mid_shani, @function
.p2align 5
sha256_tweak_T_rem_and_xmss_mid_shani:
    /* rdi=mid_shani, rsi=cur_t_st, rdx=tsl_buf (base), ecx=leaf_index|(t_pos<<16),
     * r8=xmss_auth, r9=out_root */
    subq        $88, %rsp
    movq        %r9, %r10               /* out_root */
    movq        %r8, %r11               /* xmss_auth */
    leaq        .Lsha256_k(%rip), %r8
    movdqa      .Lshuf_be32(%rip), %xmm11

    movdqu      0(%rdi), %xmm14         /* mid_st0 */
    movdqu      16(%rdi), %xmm15        /* mid_st1 */
    movdqu      0(%rsi), %xmm1          /* cur T st0 */
    movdqu      16(%rsi), %xmm2         /* cur T st1 */

    /* Derive W0..W3 for ADRS_SL_XMSS_TREE directly from tsl_buf[0..8] */
    movdqu      0(%rdx), %xmm13
    pand        .Lmask_adrs9(%rip), %xmm13
    por         .Ladrs_xmss_type(%rip), %xmm13
    pshufb      %xmm11, %xmm13
    movdqa      %xmm13, 64(%rsp)

    movl        %ecx, %eax
    shrl        $16, %eax               /* t_pos (0..8) */
    movl        %eax, %esi
    shll        $6, %esi
    addq        %rdx, %rsi              /* tsl_buf + t_pos * 64 */
    movl        $9, %edx
    subl        %eax, %edx
    movl        %edx, %eax              /* 9 - t_pos blocks before final block (always >= 1!) */
    movzwl      %cx, %edi               /* leaf_index */
    jmp         .Ltxm_t_loop
.size sha256_tweak_T_rem_and_xmss_mid_shani, .-sha256_tweak_T_rem_and_xmss_mid_shani

.globl sha256_tweak_T_and_xmss_mid_shani
.type sha256_tweak_T_and_xmss_mid_shani, @function
.p2align 5
sha256_tweak_T_and_xmss_mid_shani:
    subq        $88, %rsp               /* 0(%rsp)=save_st0, 16(%rsp)=save_st1, 32=r4_st0, 48=r4_st1, 64=W0..3 */
    movq        %r8, %r10               /* out_root */
    movq        %rcx, %r11              /* xmss_auth */
    leaq        .Lsha256_k(%rip), %r8
    movdqa      .Lshuf_be32(%rip), %xmm11

    movdqu      0(%rdi), %xmm1          /* mid_st0 */
    movdqu      16(%rdi), %xmm2         /* mid_st1 */
    movdqa      %xmm1, %xmm14
    movdqa      %xmm2, %xmm15

    /* Derive W0..W3 for ADRS_SL_XMSS_TREE directly from tsl_blocks[0..8] and save at 64(%rsp)! */
    movdqu      0(%rsi), %xmm13
    pand        .Lmask_adrs9(%rip), %xmm13
    por         .Ladrs_xmss_type(%rip), %xmm13
    pshufb      %xmm11, %xmm13
    movdqa      %xmm13, 64(%rsp)

    movl        %edx, %edi              /* leaf_index */
    movl        $9, %eax                /* first 9 blocks of 10-block T_sl */

.p2align 4
.Ltxm_t_loop:
    movdqa      %xmm1, %xmm9
    movdqa      %xmm2, %xmm10

    movdqu      0(%rsi), %xmm4
    pshufb      %xmm11, %xmm4
    movdqu      16(%rsi), %xmm5
    pshufb      %xmm11, %xmm5
    movdqu      32(%rsi), %xmm6
    pshufb      %xmm11, %xmm6
    movdqu      48(%rsi), %xmm7
    pshufb      %xmm11, %xmm7

    movdqa      %xmm4, %xmm0
    paddd       0(%r8), %xmm0
    sha256rnds2 %xmm1, %xmm2
    pshufd      $0x0e, %xmm0, %xmm0
    sha256rnds2 %xmm2, %xmm1

    call        .Lshani_1x_r4_63

    paddd       %xmm9, %xmm1
    paddd       %xmm10, %xmm2

    addq        $64, %rsi
    decl        %eax
    jnz         .Ltxm_t_loop

    /* 10th (final) block of T_sl: OVERLAP XMSS r4 precomp (rounds 0..3) into rounds 48..51! */
    movdqa      %xmm1, 0(%rsp)
    movdqa      %xmm2, 16(%rsp)
    movdqa      %xmm14, %xmm9           /* mid_st0 */
    movdqa      %xmm15, %xmm10          /* mid_st1 */

    movdqu      0(%rsi), %xmm4
    pshufb      %xmm11, %xmm4
    movdqu      16(%rsi), %xmm5
    pshufb      %xmm11, %xmm5
    movdqu      32(%rsi), %xmm6
    pshufb      %xmm11, %xmm6
    movdqu      48(%rsi), %xmm7
    pshufb      %xmm11, %xmm7

    movdqa      %xmm4, %xmm0
    paddd       0(%r8), %xmm0
    sha256rnds2 %xmm1, %xmm2
    pshufd      $0x0e, %xmm0, %xmm0
    sha256rnds2 %xmm2, %xmm1

    call        .Lshani_1x_r4_47

    movdqa      %xmm9, %xmm13           /* st0_next = mid_st0 */
    movdqa      %xmm10, %xmm14          /* st1_next = mid_st1 */
    movdqa      64(%rsp), %xmm12
    paddd       0(%r8), %xmm12          /* WK0..3 for ADRS_SL_XMSS_TREE */

    call        .Lshani_1x_r48_63_next_r4

    paddd       0(%rsp), %xmm1
    paddd       16(%rsp), %xmm2
    movdqa      %xmm13, 32(%rsp)        /* r4_st0 */
    movdqa      %xmm14, 48(%rsp)        /* r4_st1 */

    movl        %edi, %esi              /* leaf_index */
    movq        %rsp, %rdi              /* r4_ctx ptr */
    movq        %r11, %rdx              /* xmss_auth */
    movq        %r10, %rcx              /* out_root */
    call        .Lxm_loop_core_st

    addq        $88, %rsp
    ret
.size sha256_tweak_T_and_xmss_mid_shani, .-sha256_tweak_T_and_xmss_mid_shani

/* ============================================================================
 * 16. Fused WOTS tail (2-way T||WOTS, 2-way WOTS, 1-way WOTS) + T_rem + XMSS/FXMSS!
 *
 * Keeps t_st LIVE in (xmm1, xmm2) across ALL tail chains straight into T_rem + XMSS/FXMSS!
 * Eliminates memcpy(t_st), per-chain call overhead, and intermediate t_st store/reloads!
 *
 * Internal helper .Ltail_and_t_core:
 *   Inputs:
 *     xmm1, xmm2 = mid_st0, mid_st1 (live t_st!)
 *     r8  = .Lsha256_k (preserved!)
 *     r12 = t_buf (wots_pk = t_buf + 22) (preserved!)
 *     r13 = tail_sorted (n_tail x 4B [cid, step, rem, 0], sorted cid ASC, writable) (preserved!)
 *     r14 = r4_shani[20] (0/16=mid, 32/48=r4, 64=W0..3) (preserved!)
 *     ebx = n_tail (>= 1) (preserved!)
 *   Outputs:
 *     eax = t_pos (0..8)
 *     xmm1, xmm2 = updated t_st0, t_st1 (LIVE!)
 *   Clobbers: rax, rcx, rdx, rsi, rdi, r9, r10, r11, xmm0, xmm3..xmm15
 * ============================================================================ */
.p2align 5
.Ltail_and_t_core:
    subq        $88, %rsp               /* 0..15: chB, 16..31: chA, 32..47: sv_t0, 48..63: sv_t1, 64: ptrA, 72: ptrB */
    xorl        %ecx, %ecx              /* ecx = t_pos = 0 */
    xorl        %esi, %esi              /* esi = head = 0 */
    movl        %ebx, %edi              /* edi = live = n_tail */

.p2align 4
.Ltat_while:
    testl       %edi, %edi
    jz          .Ltat_done

.Ltat_skip_zero:
    movzbl      2(%r13, %rsi, 4), %eax  /* rem[head] */
    testl       %eax, %eax
    jnz         .Ltat_have_head
    incl        %esi
    jmp         .Ltat_skip_zero

.Ltat_have_head:
    movzbl      0(%r13, %rsi, 4), %r10d /* c0 = cid[head] */
    movl        %r10d, %r9d
    shll        $4, %r9d
    addl        $22, %r9d
    shrl        $6, %r9d                /* r9d = ready_t = (22 + 16*c0) >> 6 */
    cmpl        %r9d, %ecx
    jae         .Ltat_no_t

    /* === HOT PATH: 2-way T_blk[t_pos..t_pos+st-1] || WOTS(c0, step0, st) === */
    subl        %ecx, %r9d              /* avail = ready_t - t_pos */
    movl        %eax, %edx              /* edx = rem[head] */
    cmpl        %r9d, %edx
    cmoval      %r9d, %edx              /* edx = st = min(rem[head], avail) (>= 1) */

    movzbl      1(%r13, %rsi, 4), %r9d  /* r9d = start_step */
    subl        %edx, %eax
    movb        %al, 2(%r13, %rsi, 4)   /* rem[head] -= st */
    jnz         .Ltat_tw_alive
    decl        %edi                    /* live-- */
.Ltat_tw_alive:
    leal        (%r9, %rdx, 1), %eax
    movb        %al, 1(%r13, %rsi, 4)   /* step[head] += st */

    /* Build t_blk ptr in r11 = t_buf + (t_pos << 6), advance t_pos += st */
    movl        %ecx, %r11d
    shll        $6, %r11d
    addq        %r12, %r11
    addl        %edx, %ecx

    /* Build chB = [c0<<16, start_step<<16, 0, 0] at 0(%rsp) and node_ptr in r10 */
    movl        %r10d, %eax
    shll        $16, %eax
    movl        %eax, 0(%rsp)
    shll        $16, %r9d
    movl        %r9d, 4(%rsp)
    movq        $0, 8(%rsp)

    shll        $4, %r10d
    leaq        22(%r12, %r10, 1), %r10 /* node_ptr = t_buf + 22 + c0*16 */

    /* Load node (BE) -> host-u32 -> initial m1B, m2B, m3B */
    movdqu      0(%r10), %xmm9
    pshufb      .Lshuf_be32(%rip), %xmm9
    movdqa      %xmm9, %xmm13
    pshufb      .Lshuf_abcd_to_msg1(%rip), %xmm13
    por         0(%rsp), %xmm13
    movdqa      %xmm9, %xmm14
    pshufb      .Lshuf_abcd_to_msg2(%rip), %xmm14
    por         .Lf_pad_msg2(%rip), %xmm14
    movdqa      .Lf_msg3(%rip), %xmm15

.p2align 4
.Ltat_tw2_loop:
    movdqa      %xmm1, 32(%rsp)         /* save T st0 */
    movdqa      %xmm2, 48(%rsp)         /* save T st1 */

    movdqa      .Lshuf_be32(%rip), %xmm3
    movdqu      0(%r11), %xmm4
    pshufb      %xmm3, %xmm4
    movdqu      16(%r11), %xmm5
    pshufb      %xmm3, %xmm5
    movdqu      32(%r11), %xmm6
    pshufb      %xmm3, %xmm6
    movdqu      48(%r11), %xmm7
    pshufb      %xmm3, %xmm7
    addq        $64, %r11

    /* Overlap Stream A (T) rounds 0..3 with loading Stream B (WOTS) r4 state! */
    movdqa      %xmm4, %xmm0
    paddd       0(%r8), %xmm0
    sha256rnds2 %xmm1, %xmm2            /* A r0..1 */
    movdqu      32(%r14), %xmm9         /* st0B = r4_st0 */
    movdqu      48(%r14), %xmm10        /* st1B = r4_st1 */
    movdqu      64(%r14), %xmm12        /* m0B  = W0..W3 */
    pshufd      $0x0e, %xmm0, %xmm0
    sha256rnds2 %xmm2, %xmm1            /* A r2..3 */

    call        .Lshani_2x_r4_63

    /* Finalize Stream A (T) -> xmm1, xmm2 stay LIVE! */
    paddd       32(%rsp), %xmm1
    paddd       48(%rsp), %xmm2

    /* Finalize Stream B (WOTS) */
    movdqu      0(%r14), %xmm3
    movdqu      16(%r14), %xmm8
    paddd       %xmm3, %xmm9
    paddd       %xmm8, %xmm10

    decl        %edx
    jz          .Ltat_tw2_done

    /* Direct st0B/st1B -> m1B/m2B for next step (zero pshufd+pblendw+store+reload!) */
    addl        $0x00010000, 4(%rsp)
    movdqa      %xmm9, %xmm13
    pshufb      .Lshuf_st0_to_m1(%rip), %xmm13
    movdqa      %xmm10, %xmm0
    pshufb      .Lshuf_st1_to_m1(%rip), %xmm0
    por         %xmm0, %xmm13
    por         0(%rsp), %xmm13
    movdqa      %xmm10, %xmm14
    pshufb      .Lshuf_st1_to_m2l(%rip), %xmm14
    por         .Lf_pad_msg2(%rip), %xmm14
    movdqa      .Lf_msg3(%rip), %xmm15
    jmp         .Ltat_tw2_loop

.Ltat_tw2_done:
    pshufd      $0x1b, %xmm9, %xmm9
    pshufd      $0xb1, %xmm10, %xmm10
    pblendw     $0xf0, %xmm10, %xmm9
    pshufb      .Lshuf_be32(%rip), %xmm9
    movdqu      %xmm9, 0(%r10)
    jmp         .Ltat_while

.p2align 4
.Ltat_no_t:
    /* t_pos >= ready_t: save live T st0/st1 to 32/48(%rsp) while running WOTS 2x or 1x */
    movdqa      %xmm1, 32(%rsp)
    movdqa      %xmm2, 48(%rsp)
    cmpl        $2, %edi
    jb          .Ltat_1x

    /* === 2-way WOTS: pair head (c0) with highest-rem other live chain (best) === */
    leal        1(%rsi), %r9d           /* k = head + 1 */
    xorl        %r11d, %r11d            /* max_rem = 0 */
    xorl        %edx, %edx              /* best_idx = 0 */
.Ltat_find_best:
    cmpl        %ebx, %r9d
    jae         .Ltat_best_found
    movzbl      2(%r13, %r9, 4), %eax
    cmpl        %r11d, %eax
    jbe         .Ltat_next_k
    movl        %eax, %r11d
    movl        %r9d, %edx
.Ltat_next_k:
    incl        %r9d
    jmp         .Ltat_find_best

.Ltat_best_found:
    /* edx = best_idx, r11d = rem[best], r10d = c0 */
    movzbl      2(%r13, %rsi, 4), %eax  /* rem[head] */
    movl        %eax, %r9d
    cmpl        %r11d, %r9d
    cmoval      %r11d, %r9d             /* r9d = st = min(rem[head], rem[best]) */

    /* Update head */
    subl        %r9d, %eax
    movb        %al, 2(%r13, %rsi, 4)
    jnz         .Ltat_2x_ha
    decl        %edi
.Ltat_2x_ha:
    movzbl      1(%r13, %rsi, 4), %eax  /* start_a */
    movl        %r10d, %r11d
    shll        $16, %r11d
    movl        %r11d, 16(%rsp)         /* chA.cid */
    movl        %eax, %r11d
    addl        %r9d, %r11d
    movb        %r11b, 1(%r13, %rsi, 4)
    shll        $16, %eax
    movl        %eax, 20(%rsp)          /* chA.step */
    movq        $0, 24(%rsp)
    shll        $4, %r10d
    leaq        22(%r12, %r10, 1), %r10
    movq        %r10, 64(%rsp)          /* ptrA */

    /* Update best */
    movzbl      2(%r13, %rdx, 4), %eax
    subl        %r9d, %eax
    movb        %al, 2(%r13, %rdx, 4)
    jnz         .Ltat_2x_ba
    decl        %edi
.Ltat_2x_ba:
    movzbl      0(%r13, %rdx, 4), %r10d /* cB */
    movzbl      1(%r13, %rdx, 4), %eax  /* start_b */
    movl        %r10d, %r11d
    shll        $16, %r11d
    movl        %r11d, 0(%rsp)          /* chB.cid */
    movl        %eax, %r11d
    addl        %r9d, %r11d
    movb        %r11b, 1(%r13, %rdx, 4)
    shll        $16, %eax
    movl        %eax, 4(%rsp)           /* chB.step */
    movq        $0, 8(%rsp)
    shll        $4, %r10d
    leaq        22(%r12, %r10, 1), %r10
    movq        %r10, 72(%rsp)          /* ptrB */

    /* Note: restore t_pos? Oops, we didn't clobber %ecx after removing leal .., %ecx! */
    movq        64(%rsp), %r11
    movdqu      0(%r11), %xmm1
    pshufb      .Lshuf_be32(%rip), %xmm1
    movdqa      %xmm1, %xmm5; pshufb .Lshuf_abcd_to_msg1(%rip), %xmm5; por 16(%rsp), %xmm5
    movdqa      %xmm1, %xmm6; pshufb .Lshuf_abcd_to_msg2(%rip), %xmm6; por .Lf_pad_msg2(%rip), %xmm6
    movdqa      .Lf_msg3(%rip), %xmm7

    movdqu      0(%r10), %xmm9
    pshufb      .Lshuf_be32(%rip), %xmm9
    movdqa      %xmm9, %xmm13; pshufb .Lshuf_abcd_to_msg1(%rip), %xmm13; por 0(%rsp), %xmm13
    movdqa      %xmm9, %xmm14; pshufb .Lshuf_abcd_to_msg2(%rip), %xmm14; por .Lf_pad_msg2(%rip), %xmm14
    movdqa      .Lf_msg3(%rip), %xmm15

.p2align 4
.Ltat_w2_loop:
    movdqu      32(%r14), %xmm1;  movdqu 48(%r14), %xmm2;  movdqu 64(%r14), %xmm4
    movdqu      32(%r14), %xmm9;  movdqu 48(%r14), %xmm10; movdqu 64(%r14), %xmm12
    call        .Lshani_2x_r4_63
    movdqu      0(%r14), %xmm3;   movdqu 16(%r14), %xmm8
    paddd       %xmm3, %xmm1;     paddd %xmm8, %xmm2
    paddd       %xmm3, %xmm9;     paddd %xmm8, %xmm10
    decl        %r9d
    jz          .Ltat_w2_done
    addl        $0x00010000, 20(%rsp)
    addl        $0x00010000, 4(%rsp)
    movdqa      %xmm1, %xmm5;  pshufb .Lshuf_st0_to_m1(%rip), %xmm5
    movdqa      %xmm2, %xmm0;  pshufb .Lshuf_st1_to_m1(%rip), %xmm0
    por         %xmm0, %xmm5;  por 16(%rsp), %xmm5
    movdqa      %xmm2, %xmm6;  pshufb .Lshuf_st1_to_m2l(%rip), %xmm6; por .Lf_pad_msg2(%rip), %xmm6
    movdqa      .Lf_msg3(%rip), %xmm7
    movdqa      %xmm9, %xmm13; pshufb .Lshuf_st0_to_m1(%rip), %xmm13
    movdqa      %xmm10, %xmm0; pshufb .Lshuf_st1_to_m1(%rip), %xmm0
    por         %xmm0, %xmm13; por 0(%rsp), %xmm13
    movdqa      %xmm10, %xmm14; pshufb .Lshuf_st1_to_m2l(%rip), %xmm14; por .Lf_pad_msg2(%rip), %xmm14
    movdqa      .Lf_msg3(%rip), %xmm15
    jmp         .Ltat_w2_loop

.Ltat_w2_done:
    movdqa      .Lshuf_be32(%rip), %xmm3
    pshufd      $0x1b, %xmm1, %xmm1; pshufd $0xb1, %xmm2, %xmm2; pblendw $0xf0, %xmm2, %xmm1
    pshufb      %xmm3, %xmm1; movdqu %xmm1, 0(%r11)
    pshufd      $0x1b, %xmm9, %xmm9; pshufd $0xb1, %xmm10, %xmm10; pblendw $0xf0, %xmm10, %xmm9
    pshufb      %xmm3, %xmm9; movdqu %xmm9, 0(%r10)
    movdqa      32(%rsp), %xmm1
    movdqa      48(%rsp), %xmm2
    jmp         .Ltat_while

.p2align 4
.Ltat_1x:
    /* === 1-way WOTS for final remaining chain c0 === */
    movzbl      2(%r13, %rsi, 4), %r9d  /* st = rem[head] */
    movzbl      1(%r13, %rsi, 4), %eax  /* start_step */
    movl        %r10d, %r11d
    shll        $16, %r11d
    movl        %r11d, 0(%rsp)
    shll        $16, %eax
    movl        %eax, 4(%rsp)
    movq        $0, 8(%rsp)
    shll        $4, %r10d
    leaq        22(%r12, %r10, 1), %r10

    movdqu      0(%r10), %xmm1
    pshufb      .Lshuf_be32(%rip), %xmm1
    movdqa      %xmm1, %xmm5; pshufb .Lshuf_abcd_to_msg1(%rip), %xmm5; por 0(%rsp), %xmm5
    movdqa      %xmm1, %xmm6; pshufb .Lshuf_abcd_to_msg2(%rip), %xmm6; por .Lf_pad_msg2(%rip), %xmm6
    movdqa      .Lf_msg3(%rip), %xmm7
    movdqu      0(%r14), %xmm9
    movdqu      16(%r14), %xmm10
    movdqu      32(%r14), %xmm11
    movdqu      48(%r14), %xmm12
    movdqu      64(%r14), %xmm13

.p2align 4
.Ltat_w1_loop:
    movdqa      %xmm11, %xmm1
    movdqa      %xmm12, %xmm2
    movdqa      %xmm13, %xmm4
    call        .Lshani_1x_r4_63
    paddd       %xmm9, %xmm1
    paddd       %xmm10, %xmm2
    decl        %r9d
    jz          .Ltat_w1_done
    addl        $0x00010000, 4(%rsp)
    movdqa      %xmm1, %xmm5; pshufb .Lshuf_st0_to_m1(%rip), %xmm5
    movdqa      %xmm2, %xmm0; pshufb .Lshuf_st1_to_m1(%rip), %xmm0
    por         %xmm0, %xmm5; por 0(%rsp), %xmm5
    movdqa      %xmm2, %xmm6; pshufb .Lshuf_st1_to_m2l(%rip), %xmm6; por .Lf_pad_msg2(%rip), %xmm6
    movdqa      .Lf_msg3(%rip), %xmm7
    jmp         .Ltat_w1_loop

.Ltat_w1_done:
    pshufd      $0x1b, %xmm1, %xmm1
    pshufd      $0xb1, %xmm2, %xmm2
    pblendw     $0xf0, %xmm2, %xmm1
    pshufb      .Lshuf_be32(%rip), %xmm1
    movdqu      %xmm1, 0(%r10)
    movdqa      32(%rsp), %xmm1
    movdqa      48(%rsp), %xmm2

.Ltat_done:
    movl        %ecx, %eax              /* return t_pos */
    addq        $88, %rsp
    ret

/* ============================================================================
 * 17. Fused WOTS tail + T_sl + XMSS in ONE uninterrupted SHA-NI call!
 *     void sha256_tail_T_and_xmss_shani(const uint32_t r4_shani[20],  // rdi
 *                                       uint8_t *tsl_buf,             // rsi
 *                                       uint8_t *tail_sorted,         // rdx
 *                                       uint32_t li_and_ntail,        // ecx
 *                                       const uint8_t *xmss_auth,     // r8
 *                                       uint8_t out_root[16])         // r9
 * ============================================================================ */
.globl sha256_tail_T_and_xmss_shani
.type sha256_tail_T_and_xmss_shani, @function
.p2align 5
sha256_tail_T_and_xmss_shani:
    movl        %ecx, %eax
    shrl        $16, %eax               /* n_tail */
    testl       %eax, %eax
    jz          .Lttx_no_tail

    pushq       %rbx
    pushq       %r12
    pushq       %r13
    pushq       %r14
    subq        $40, %rsp               /* 0: xmss_auth, 8: out_root, 16: leaf_index */
    movq        %r8, 0(%rsp)
    movq        %r9, 8(%rsp)
    movzwl      %cx, %r9d
    movl        %r9d, 16(%rsp)

    movl        %eax, %ebx              /* n_tail */
    movq        %rsi, %r12              /* tsl_buf */
    movq        %rdx, %r13              /* tail_sorted */
    movq        %rdi, %r14              /* r4_shani */
    leaq        .Lsha256_k(%rip), %r8
    movdqu      0(%r14), %xmm1          /* t_st0 = mid_st0 */
    movdqu      16(%r14), %xmm2         /* t_st1 = mid_st1 */

    call        .Ltail_and_t_core       /* returns eax = t_pos, xmm1/xmm2 LIVE! */

    /* Prepare exact state for .Ltxm_t_loop */
    movdqu      0(%r14), %xmm14         /* mid_st0 */
    movdqu      16(%r14), %xmm15        /* mid_st1 */
    movdqa      .Lshuf_be32(%rip), %xmm11
    movdqu      0(%r12), %xmm13
    pand        .Lmask_adrs9(%rip), %xmm13
    por         .Ladrs_xmss_type(%rip), %xmm13
    pshufb      %xmm11, %xmm13          /* W0..3 for ADRS_SL_XMSS_TREE */

    movl        %eax, %esi
    shll        $6, %esi
    addq        %r12, %rsi              /* tsl_buf + t_pos*64 */
    movl        $9, %edx
    subl        %eax, %edx
    movl        %edx, %eax              /* 9 - t_pos blocks before final block (always >= 1!) */

    movq        0(%rsp), %r11           /* xmss_auth */
    movq        8(%rsp), %r10           /* out_root */
    movl        16(%rsp), %edi          /* leaf_index */

    addq        $40, %rsp
    popq        %r14
    popq        %r13
    popq        %r12
    popq        %rbx

    subq        $88, %rsp
    movdqa      %xmm13, 64(%rsp)
    jmp         .Ltxm_t_loop

.p2align 4
.Lttx_no_tail:
    /* Fast path: n_tail == 0 -> directly into T_sl (all 10 blocks) + XMSS! */
    subq        $88, %rsp
    movq        %r9, %r10               /* out_root */
    movq        %r8, %r11               /* xmss_auth */
    leaq        .Lsha256_k(%rip), %r8
    movdqa      .Lshuf_be32(%rip), %xmm11
    movdqu      0(%rdi), %xmm1
    movdqu      16(%rdi), %xmm2
    movdqa      %xmm1, %xmm14
    movdqa      %xmm2, %xmm15
    movdqu      0(%rsi), %xmm13
    pand        .Lmask_adrs9(%rip), %xmm13
    por         .Ladrs_xmss_type(%rip), %xmm13
    pshufb      %xmm11, %xmm13
    movdqa      %xmm13, 64(%rsp)
    movzwl      %cx, %edi               /* leaf_index */
    movl        $9, %eax
    jmp         .Ltxm_t_loop
.size sha256_tail_T_and_xmss_shani, .-sha256_tail_T_and_xmss_shani

/* ============================================================================
 * 18. Fused WOTS tail + T_sf + FXMSS in ONE uninterrupted SHA-NI call!
 *     void sha256_tail_T_and_fxmss_shani(const uint32_t r4_shani[20], // rdi
 *                                        uint8_t *t_buf,              // rsi
 *                                        uint8_t *tail_sorted,        // rdx
 *                                        uint32_t h_d_ntail,          // ecx
 *                                        uint64_t leaf_index,         // r8
 *                                        const uint8_t *auth_path,    // r9
 *                                        uint8_t out_root[16])        // [rsp+8]
 * ============================================================================ */
.globl sha256_tail_T_and_fxmss_shani
.type sha256_tail_T_and_fxmss_shani, @function
.p2align 5
sha256_tail_T_and_fxmss_shani:
    movl        %ecx, %eax
    shrl        $24, %eax               /* n_tail */
    testl       %eax, %eax
    jz          .Lttf_no_tail

    movq        8(%rsp), %r10           /* out_root (save before pushes!) */
    pushq       %rbx
    pushq       %r12
    pushq       %r13
    pushq       %r14
    subq        $40, %rsp               /* 0: auth_path, 8: leaf_index, 16: out_root, 24: h_d */
    movq        %r9, 0(%rsp)
    movq        %r8, 8(%rsp)
    movq        %r10, 16(%rsp)
    andl        $0x00ffffff, %ecx
    movl        %ecx, 24(%rsp)

    movl        %eax, %ebx              /* n_tail */
    movq        %rsi, %r12              /* t_buf */
    movq        %rdx, %r13              /* tail_sorted */
    movq        %rdi, %r14              /* r4_shani */
    leaq        .Lsha256_k(%rip), %r8
    movdqu      0(%r14), %xmm1          /* t_st0 = mid_st0 */
    movdqu      16(%r14), %xmm2         /* t_st1 = mid_st1 */

    call        .Ltail_and_t_core       /* returns eax = t_pos, xmm1/xmm2 LIVE! */

    movdqu      0(%r14), %xmm14         /* mid_st0 */
    movdqu      16(%r14), %xmm15        /* mid_st1 */
    movdqa      .Lshuf_be32(%rip), %xmm11

    movl        %eax, %esi
    shll        $6, %esi
    addq        %r12, %rsi              /* t_buf + t_pos*64 */
    movl        $8, %edx
    subl        %eax, %edx
    movl        %edx, %eax              /* 8 - t_pos blocks before final block (0..8!) */

    movq        0(%rsp), %r10           /* auth_path */
    movq        8(%rsp), %r11           /* leaf_index */
    movq        16(%rsp), %r9           /* out_root */
    movl        24(%rsp), %edi          /* height | (depth << 8) */

    addq        $40, %rsp
    popq        %r14
    popq        %r13
    popq        %r12
    popq        %rbx

    testl       %eax, %eax
    jz          .Ltfx_final_blk
    jmp         .Ltfx_t_loop

.p2align 4
.Lttf_no_tail:
    movq        %r9, %r10               /* auth_path */
    movq        %r8, %r11               /* leaf_index */
    movq        8(%rsp), %r9            /* out_root */
    leaq        .Lsha256_k(%rip), %r8
    movdqa      .Lshuf_be32(%rip), %xmm11
    movdqu      0(%rdi), %xmm1
    movdqu      16(%rdi), %xmm2
    movdqa      %xmm1, %xmm14
    movdqa      %xmm2, %xmm15
    andl        $0x00ffffff, %ecx
    movl        %ecx, %edi
    movl        $8, %eax
    jmp         .Ltfx_t_loop
.size sha256_tail_T_and_fxmss_shani, .-sha256_tail_T_and_fxmss_shani

.section .note.GNU-stack,"",@progbits
