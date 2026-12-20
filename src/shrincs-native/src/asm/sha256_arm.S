#ifdef __APPLE__
#define SYM(x) _##x
#else
#define SYM(x) x
#endif
.text

// Leaf routines. v0-v3 hold 16 rolling schedule words, v4-v5 the two
// halves of SHA-256 state, v8 the feed-forward ABCD and v16-v31 the K table.
// AAPCS64 and Darwin require preserving the low halves of v8-v15.
.macro save_vec
    stp d8, d9, [sp, #-64]!
    stp d10, d11, [sp, #16]
    stp d12, d13, [sp, #32]
    stp d14, d15, [sp, #48]
.endm

.macro restore_vec
    ldp d14, d15, [sp, #48]
    ldp d12, d13, [sp, #32]
    ldp d10, d11, [sp, #16]
    ldp d8, d9, [sp], #64
    ret
.endm

.macro load_k ptr
    ldp q16, q17, [\ptr]
    ldp q18, q19, [\ptr, #32]
    ldp q20, q21, [\ptr, #64]
    ldp q22, q23, [\ptr, #96]
    ldp q24, q25, [\ptr, #128]
    ldp q26, q27, [\ptr, #160]
    ldp q28, q29, [\ptr, #192]
    ldp q30, q31, [\ptr, #224]
.endm

.macro round4 msg, k
    add v7.4s, \msg\().4s, \k\().4s
    mov v6.16b, v4.16b
    sha256h q4, q5, v7.4s
    sha256h2 q5, q6, v7.4s
.endm

.macro expand a, b, c, d
    sha256su0 \a\().4s, \b\().4s
    sha256su1 \a\().4s, \c\().4s, \d\().4s
.endm

// Finish rounds 4..63. SHRINCS keeps just the first 16 digest bytes,
// so the last four rounds need no update to the second state half.
.macro finish
    round4 v1, v17
    round4 v2, v18
    round4 v3, v19
    expand v0, v1, v2, v3
    round4 v0, v20
    expand v1, v2, v3, v0
    round4 v1, v21
    expand v2, v3, v0, v1
    round4 v2, v22
    expand v3, v0, v1, v2
    round4 v3, v23
    expand v0, v1, v2, v3
    round4 v0, v24
    expand v1, v2, v3, v0
    round4 v1, v25
    expand v2, v3, v0, v1
    round4 v2, v26
    expand v3, v0, v1, v2
    round4 v3, v27
    expand v0, v1, v2, v3
    round4 v0, v28
    expand v1, v2, v3, v0
    round4 v1, v29
    expand v2, v3, v0, v1
    round4 v2, v30
    expand v3, v0, v1, v2
    add v7.4s, v3.4s, v31.4s
    sha256h q4, q5, v7.4s
    add v4.4s, v4.4s, v8.4s
    rev32 v4.16b, v4.16b
.endm

// x0 midstate, x1 address, x2 indexes, w3 count (32 or 35), x4 nodes, x5 K
.p2align 5
.globl SYM(shrincs_arm_wots)
#ifdef __ELF__
.hidden shrincs_arm_wots
.type shrincs_arm_wots, %function
#endif
SYM(shrincs_arm_wots):
    save_vec
    load_k x5
    ldp q8, q10, [x0]
    // Address bytes 0..15 are constant across a WOTS key. Do rounds
    // 0..3 once and start every chain step with the state in v9-v10.
    ldr q11, [x1]
    rev32 v11.16b, v11.16b
    add v7.4s, v11.4s, v16.4s
    mov v9.16b, v8.16b
    sha256h q9, q10, v7.4s
    sha256h2 q10, q8, v7.4s
    mov w10, #816              // (64 + 22 + 16) * 8 bits
    movi v12.4s, #0
    ins v12.s[3], w10
    movi v13.4s, #0
    mov w10, #128
    ins v13.b[0], w10
    mov w6, #0
1:  mov x7, #0
    movi v14.4s, #0
    ins v14.b[15], w6
2:  ldrb w8, [x2, x7]
    cmp w8, w6
    b.hi 3f
    ldr q15, [x4, x7, lsl #4]
    // Last six address bytes are 00 ii 00 00 00 jj. Splice them
    // with the 16-byte chain node and the leading padding byte.
    ins v14.b[11], w7
    ext v1.16b, v14.16b, v15.16b, #10
    ext v2.16b, v15.16b, v13.16b, #10
    rev32 v1.16b, v1.16b
    rev32 v2.16b, v2.16b
    mov v0.16b, v11.16b
    mov v3.16b, v12.16b
    mov v4.16b, v9.16b
    mov v5.16b, v10.16b
    finish
    str q4, [x4, x7, lsl #4]
3:  add x7, x7, #1
    cmp w7, w3
    b.lo 2b
    add w6, w6, #1
    cmp w6, #15
    b.lo 1b
    restore_vec
#ifdef __ELF__
.size shrincs_arm_wots, .-shrincs_arm_wots
#endif

// x0 midstate, x1 node (in/out), x2 auth, w3 depth, w4 height, x5 leaf index, x6 K
.p2align 5
.globl SYM(shrincs_arm_fxmss)
#ifdef __ELF__
.hidden shrincs_arm_fxmss
.type shrincs_arm_fxmss, %function
#endif
SYM(shrincs_arm_fxmss):
    cbz w3, 4f
    save_vec
    load_k x6
    ldp q8, q9, [x0]
    ldr q4, [x1]
    movi v13.4s, #0
    mov w10, #128
    ins v13.b[0], w10
    mov w10, #0xb003           // big-endian (64 + 22 + 32) * 8 bits
    ins v13.h[4], w10
    movi v14.4s, #0
    mov w11, #18               // ADRS_SF_FXMSS_TREE
1:  ldr q12, [x2], #16
    // Keep the low bit for sibling order and advance to the parent.
    // Repeated single shifts also handle depths greater than 64.
    mov x7, x5
    lsr x5, x5, #1
    add w4, w4, #1
    // Form W0..W3 in host order from height || be64(index) || type || zeros.
    lsr x8, x5, #40
    orr w8, w8, w4, lsl #24
    fmov s0, w8
    lsr x8, x5, #8
    ins v0.s[1], w8
    lsl w8, w5, #24
    orr w8, w8, w11, lsl #16
    ins v0.s[2], w8
    mov v5.16b, v9.16b
    mov v10.16b, v4.16b
    mov v4.16b, v8.16b
    round4 v0, v16
    tbz x7, #0, 2f
    mov v15.16b, v10.16b
    mov v10.16b, v12.16b
    mov v12.16b, v15.16b
2:  ext v1.16b, v14.16b, v10.16b, #10
    ext v2.16b, v10.16b, v12.16b, #10
    ext v3.16b, v12.16b, v13.16b, #10
    rev32 v1.16b, v1.16b
    rev32 v2.16b, v2.16b
    rev32 v3.16b, v3.16b
    finish
    subs w3, w3, #1
    b.ne 1b
    str q4, [x1]
    restore_vec
4:  ret
#ifdef __ELF__
.size shrincs_arm_fxmss, .-shrincs_arm_fxmss
#endif

#ifdef __ELF__
.section .note.GNU-stack,"",%progbits
#endif
