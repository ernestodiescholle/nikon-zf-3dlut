/* SPDX-License-Identifier: GPL-3.0-only */
/* Callee-saved AArch64 NEON full-res y1d[256] (v16..v31 tbl/tbx) + pre-baked 17^3
 * residual Delta-YUV 8x2 (32x2 unrolled, 32B AXI WC stp q,q burst) LiveView NV12
 * grading kernel for Nikon Zf.
 * Saves and restores ALL touched NEON registers (q0..q31) and x19..x30 once per frame.
 * Never touches x18. Uses proven V6.4.15 prfm #64 distance. */
    .section .text.zf_lv_neon,"ax",@progbits
    .balign 4
    .global zf_nv12_grade_frame_neon
    .hidden zf_nv12_grade_frame_neon
    .type   zf_nv12_grade_frame_neon,%function

.macro LOOKUP17 off, dreg
    ldrb w1,  [x27, #\off]          /* center y of 8x2 tile */
    ldrh w2,  [x29, #\off]          /* center cb | (cr << 8), even offset */
    add  w3,  w1,  #8
    lsr  w3,  w3,  #4               /* yi = (y + 8) >> 4 in 0..16 */
    and  w4,  w2,  #0xff
    add  w4,  w4,  #8
    lsr  w4,  w4,  #4               /* ui = (cb + 8) >> 4 in 0..16 */
    lsr  w5,  w2,  #8
    add  w5,  w5,  #8
    lsr  w5,  w5,  #4               /* vi = (cr + 8) >> 4 in 0..16 */
    add  w5,  w5,  w5, lsl #4       /* vi * 17 */
    add  w5,  w5,  w4               /* vi * 17 + ui */
    add  w5,  w5,  w5, lsl #4       /* (vi * 17 + ui) * 17 */
    add  w5,  w5,  w3               /* idx in 0..4912 */
    ldr  \dreg, [x20, w5, uxtw #3]  /* pre-baked L1 hit directly into d4/d5 */
.endm

.macro GRADE16_8X2 qy0, vy0, qy1, vy1, qc, vc
    LOOKUP17 4, d4
    LOOKUP17 12, d5
    ldr  q0,  [x27], #16            /* 16B sy0, post-inc +16 */
    ldr  q1,  [x28], #16            /* 16B sy1, post-inc +16 */
    ldr  \qc, [x29], #16            /* 16B sc,  post-inc +16 */

    /* Full-resolution 1D neutral luma curve via v16..v31 */
    tbl  \vy0\().16b, {v16.16b, v17.16b, v18.16b, v19.16b}, v0.16b
    tbl  \vy1\().16b, {v16.16b, v17.16b, v18.16b, v19.16b}, v1.16b
    sub  v0.16b, v0.16b, v15.16b
    sub  v1.16b, v1.16b, v15.16b
    tbx  \vy0\().16b, {v20.16b, v21.16b, v22.16b, v23.16b}, v0.16b
    tbx  \vy1\().16b, {v20.16b, v21.16b, v22.16b, v23.16b}, v1.16b
    sub  v0.16b, v0.16b, v15.16b
    sub  v1.16b, v1.16b, v15.16b
    tbx  \vy0\().16b, {v24.16b, v25.16b, v26.16b, v27.16b}, v0.16b
    tbx  \vy1\().16b, {v24.16b, v25.16b, v26.16b, v27.16b}, v1.16b
    sub  v0.16b, v0.16b, v15.16b
    sub  v1.16b, v1.16b, v15.16b
    tbx  \vy0\().16b, {v28.16b, v29.16b, v30.16b, v31.16b}, v0.16b
    tbx  \vy1\().16b, {v28.16b, v29.16b, v30.16b, v31.16b}, v1.16b

    /* Combine left (d4) and right (d5) 8x2 residual deltas */
    dup  v0.8b,  v4.b[0]
    dup  v12.8b, v5.b[0]
    ins  v0.d[1], v12.d[0]          /* v0 = [8x pos_y L | 8x pos_y R] */
    dup  v1.8b,  v4.b[1]
    dup  v13.8b, v5.b[1]
    ins  v1.d[1], v13.d[0]          /* v1 = [8x neg_y L | 8x neg_y R] */
    dup  v2.4h,  v4.h[1]
    dup  v14.4h, v5.h[1]
    ins  v2.d[1], v14.d[0]          /* v2 = [4x (pos_cb,pos_cr) L | 4x R] */
    dup  v3.4h,  v4.h[2]
    dup  v12.4h, v5.h[2]
    ins  v3.d[1], v12.d[0]          /* v3 = [4x (neg_cb,neg_cr) L | 4x R] */

    uqadd \vy0\().16b, \vy0\().16b, v0.16b
    uqadd \vy1\().16b, \vy1\().16b, v0.16b
    uqadd \vc\().16b,  \vc\().16b,  v2.16b
    uqsub \vy0\().16b, \vy0\().16b, v1.16b
    uqsub \vy1\().16b, \vy1\().16b, v1.16b
    uqsub \vc\().16b,  \vc\().16b,  v3.16b
.endm

zf_nv12_grade_frame_neon:
    sub  sp, sp, #624
    stp  x19, x20, [sp, #16]
    stp  x21, x22, [sp, #32]
    stp  x23, x24, [sp, #48]
    stp  x25, x26, [sp, #64]
    stp  x27, x28, [sp, #80]
    stp  x29, x30, [sp, #96]
    stp  q0,  q1,  [sp, #112]
    stp  q2,  q3,  [sp, #144]
    stp  q4,  q5,  [sp, #176]
    stp  q6,  q7,  [sp, #208]
    stp  q8,  q9,  [sp, #240]
    stp  q10, q11, [sp, #272]
    stp  q12, q13, [sp, #304]
    stp  q14, q15, [sp, #336]
    stp  q16, q17, [sp, #368]
    stp  q18, q19, [sp, #400]
    stp  q20, q21, [sp, #432]
    stp  q22, q23, [sp, #464]
    stp  q24, q25, [sp, #496]
    stp  q26, q27, [sp, #528]
    stp  q28, q29, [sp, #560]
    stp  q30, q31, [sp, #592]

    ldp  x19, x20, [x0, #0x00]      /* x19 = y1d[256], x20 = lv_lut[4913] */
    ldp  x21, x22, [x0, #0x10]      /* x21 = sy,       x22 = sc */
    ldp  x23, x24, [x0, #0x20]      /* x23 = dy,       x24 = dc */
    ldp  w8,  w25, [x0, #0x30]      /* w8 = width,     w25 = height */
    ldp  w9,  w10, [x0, #0x38]      /* w9 = ys,        w10 = cs */

    and  w8, w8, #0xffffffe0        /* width_aligned = width & ~31 */
    lsr  w25, w25, #1               /* rows_left = height >> 1 */
    cbz  w8,  .Ldone
    cbz  w25, .Ldone

    stp  w9,  w10, [sp, #0]         /* [sp+0]=ys, [sp+4]=cs */
    str  w8,       [sp, #8]         /* [sp+8]=width_aligned */

    /* Preload full 256-byte neutral 1D luma table into v16..v31 */
    ldp  q16, q17, [x19, #0]
    ldp  q18, q19, [x19, #32]
    ldp  q20, q21, [x19, #64]
    ldp  q22, q23, [x19, #96]
    ldp  q24, q25, [x19, #128]
    ldp  q26, q27, [x19, #160]
    ldp  q28, q29, [x19, #192]
    ldp  q30, q31, [x19, #224]
    movi v15.16b, #64

.Lrow_loop:
    mov  x26, #0                    /* x = 0 */

.Lchunk32_loop:
    ldr  w12, [sp, #0]              /* w12 = ys */
    add  x27, x21, x26              /* sy0_cur = sy + x */
    add  x28, x27, w12, uxtw        /* sy1_cur = sy + x + ys */
    add  x29, x22, x26              /* sc_cur  = sc + x */
    prfm pldl1strm, [x27, #64]
    prfm pldl1strm, [x28, #64]
    prfm pldl1strm, [x29, #64]

    /* Grade 2 x 16x2 (4 x 8x2) tiles into q6..q7 (dy0), q8..q9 (dy1), q10..q11 (dc) */
    GRADE16_8X2 q6, v6, q8, v8, q10, v10
    GRADE16_8X2 q7, v7, q9, v9, q11, v11

    /* Flush 3 contiguous 32-byte write-combining bursts to NC dy0, dy1, dc */
    ldr  w12, [sp, #0]              /* w12 = ys */
    add  x8,  x23, x26              /* dy0 + x */
    add  x9,  x8,  w12, uxtw        /* dy1 + x */
    add  x10, x24, x26              /* dc  + x */
    stp  q6,  q7,  [x8,  #0]
    stp  q8,  q9,  [x9,  #0]
    stp  q10, q11, [x10, #0]

    add  x26, x26, #32
    ldr  w8,  [sp, #8]              /* width_aligned */
    cmp  w26, w8
    b.lo .Lchunk32_loop

    /* Advance pointers by 2 luma rows (2*ys) and 1 chroma row (cs) */
    ldp  w12, w13, [sp, #0]         /* w12 = ys, w13 = cs */
    add  x21, x21, w12, uxtw #1
    add  x23, x23, w12, uxtw #1
    add  x22, x22, w13, uxtw
    add  x24, x24, w13, uxtw
    subs w25, w25, #1
    b.ne .Lrow_loop

.Ldone:
    ldp  q30, q31, [sp, #592]
    ldp  q28, q29, [sp, #560]
    ldp  q26, q27, [sp, #528]
    ldp  q24, q25, [sp, #496]
    ldp  q22, q23, [sp, #464]
    ldp  q20, q21, [sp, #432]
    ldp  q18, q19, [sp, #400]
    ldp  q16, q17, [sp, #368]
    ldp  q14, q15, [sp, #336]
    ldp  q12, q13, [sp, #304]
    ldp  q10, q11, [sp, #272]
    ldp  q8,  q9,  [sp, #240]
    ldp  q6,  q7,  [sp, #208]
    ldp  q4,  q5,  [sp, #176]
    ldp  q2,  q3,  [sp, #144]
    ldp  q0,  q1,  [sp, #112]
    ldp  x29, x30, [sp, #96]
    ldp  x27, x28, [sp, #80]
    ldp  x25, x26, [sp, #64]
    ldp  x23, x24, [sp, #48]
    ldp  x21, x22, [sp, #32]
    ldp  x19, x20, [sp, #16]
    add  sp, sp, #624
    ret
    .size zf_nv12_grade_frame_neon, .-zf_nv12_grade_frame_neon
