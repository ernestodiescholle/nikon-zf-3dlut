/* SPDX-License-Identifier: GPL-3.0-only */
/* Callee-saved FP/NEON context trampoline around zf_mipu_fit_from_cube_fp.
 * Saves x19..x30, q0..q31, fpcr, and fpsr on stack so scalar-only plugin/firmware callers
 * never observe any FP/SIMD register clobber. Never touches x18. */
    .section .text.zf_fp_tramp,"ax",@progbits
    .balign 4
    .global zf_mipu_fit_tramp
    .hidden zf_mipu_fit_tramp
    .type   zf_mipu_fit_tramp,%function
zf_mipu_fit_tramp:
    sub  sp, sp, #640
    stp  x19, x20, [sp, #0]
    stp  x21, x22, [sp, #16]
    stp  x23, x24, [sp, #32]
    stp  x25, x26, [sp, #48]
    stp  x27, x28, [sp, #64]
    stp  x29, x30, [sp, #80]
    mrs  x9,  fpcr
    mrs  x10, fpsr
    stp  x9,  x10, [sp, #96]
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

    bl   zf_mipu_fit_from_cube_fp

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
    ldp  x9,  x10, [sp, #96]
    msr  fpcr, x9
    msr  fpsr, x10
    ldp  x29, x30, [sp, #80]
    ldp  x27, x28, [sp, #64]
    ldp  x25, x26, [sp, #48]
    ldp  x23, x24, [sp, #32]
    ldp  x21, x22, [sp, #16]
    ldp  x19, x20, [sp, #0]
    add  sp, sp, #640
    ret
    .size zf_mipu_fit_tramp, .-zf_mipu_fit_tramp

/* Callee-saved FP/NEON context trampoline around zf_photo_fx_apply_y_plane_shift. */
    .balign 4
    .global zf_photo_fx_apply_tramp
    .hidden zf_photo_fx_apply_tramp
    .type   zf_photo_fx_apply_tramp,%function
zf_photo_fx_apply_tramp:
    sub  sp, sp, #640
    stp  x19, x20, [sp, #0]
    stp  x21, x22, [sp, #16]
    stp  x23, x24, [sp, #32]
    stp  x25, x26, [sp, #48]
    stp  x27, x28, [sp, #64]
    stp  x29, x30, [sp, #80]
    mrs  x9,  fpcr
    mrs  x10, fpsr
    stp  x9,  x10, [sp, #96]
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

    bl   zf_photo_fx_apply_y_plane_shift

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
    ldp  x9,  x10, [sp, #96]
    msr  fpcr, x9
    msr  fpsr, x10
    ldp  x29, x30, [sp, #80]
    ldp  x27, x28, [sp, #64]
    ldp  x25, x26, [sp, #48]
    ldp  x23, x24, [sp, #32]
    ldp  x21, x22, [sp, #16]
    ldp  x19, x20, [sp, #0]
    add  sp, sp, #640
    ret
    .size zf_photo_fx_apply_tramp, .-zf_photo_fx_apply_tramp

/* Callee-saved FP/NEON context trampoline around zf_photo_fx_apply_lv_frame. */
    .balign 4
    .global zf_photo_fx_lv_apply_tramp
    .hidden zf_photo_fx_lv_apply_tramp
    .type   zf_photo_fx_lv_apply_tramp,%function
zf_photo_fx_lv_apply_tramp:
    sub  sp, sp, #640
    stp  x19, x20, [sp, #0]
    stp  x21, x22, [sp, #16]
    stp  x23, x24, [sp, #32]
    stp  x25, x26, [sp, #48]
    stp  x27, x28, [sp, #64]
    stp  x29, x30, [sp, #80]
    mrs  x9,  fpcr
    mrs  x10, fpsr
    stp  x9,  x10, [sp, #96]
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

    bl   zf_photo_fx_apply_lv_frame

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
    ldp  x9,  x10, [sp, #96]
    msr  fpcr, x9
    msr  fpsr, x10
    ldp  x29, x30, [sp, #80]
    ldp  x27, x28, [sp, #64]
    ldp  x25, x26, [sp, #48]
    ldp  x23, x24, [sp, #32]
    ldp  x21, x22, [sp, #16]
    ldp  x19, x20, [sp, #0]
    add  sp, sp, #640
    ret
    .size zf_photo_fx_lv_apply_tramp, .-zf_photo_fx_lv_apply_tramp

/* Callee-saved FP/NEON context trampoline around zf_photo_fx_apply_still_frame. */
    .balign 4
    .global zf_photo_fx_still_apply_tramp
    .hidden zf_photo_fx_still_apply_tramp
    .type   zf_photo_fx_still_apply_tramp,%function
zf_photo_fx_still_apply_tramp:
    sub  sp, sp, #640
    stp  x19, x20, [sp, #0]
    stp  x21, x22, [sp, #16]
    stp  x23, x24, [sp, #32]
    stp  x25, x26, [sp, #48]
    stp  x27, x28, [sp, #64]
    stp  x29, x30, [sp, #80]
    mrs  x9,  fpcr
    mrs  x10, fpsr
    stp  x9,  x10, [sp, #96]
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

    bl   zf_photo_fx_apply_still_frame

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
    ldp  x9,  x10, [sp, #96]
    msr  fpcr, x9
    msr  fpsr, x10
    ldp  x29, x30, [sp, #80]
    ldp  x27, x28, [sp, #64]
    ldp  x25, x26, [sp, #48]
    ldp  x23, x24, [sp, #32]
    ldp  x21, x22, [sp, #16]
    ldp  x19, x20, [sp, #0]
    add  sp, sp, #640
    ret
    .size zf_photo_fx_still_apply_tramp, .-zf_photo_fx_still_apply_tramp

/* Callee-saved FP/NEON context trampoline around zf_photo_fx_apply_still_lv3d. */
    .balign 4
    .global zf_photo_fx_still_lv3d_tramp
    .hidden zf_photo_fx_still_lv3d_tramp
    .type   zf_photo_fx_still_lv3d_tramp,%function
zf_photo_fx_still_lv3d_tramp:
    sub  sp, sp, #640
    stp  x19, x20, [sp, #0]
    stp  x21, x22, [sp, #16]
    stp  x23, x24, [sp, #32]
    stp  x25, x26, [sp, #48]
    stp  x27, x28, [sp, #64]
    stp  x29, x30, [sp, #80]
    mrs  x9,  fpcr
    mrs  x10, fpsr
    stp  x9,  x10, [sp, #96]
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

    bl   zf_photo_fx_apply_still_lv3d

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
    ldp  x9,  x10, [sp, #96]
    msr  fpcr, x9
    msr  fpsr, x10
    ldp  x29, x30, [sp, #80]
    ldp  x27, x28, [sp, #64]
    ldp  x25, x26, [sp, #48]
    ldp  x23, x24, [sp, #32]
    ldp  x21, x22, [sp, #16]
    ldp  x19, x20, [sp, #0]
    add  sp, sp, #640
    ret
    .size zf_photo_fx_still_lv3d_tramp, .-zf_photo_fx_still_lv3d_tramp

/* Callee-saved FP/NEON context trampoline for invoking stock firmware functions
 * (e.g. ZF_PROP_GET / ZF_PROP_SET / Cloud PC restore) safely from any scalar hook. */
    .balign 4
    .global zf_fw_call2_tramp
    .hidden zf_fw_call2_tramp
    .type   zf_fw_call2_tramp,%function
zf_fw_call2_tramp:
    sub  sp, sp, #640
    stp  x19, x20, [sp, #0]
    stp  x21, x22, [sp, #16]
    stp  x23, x24, [sp, #32]
    stp  x25, x26, [sp, #48]
    stp  x27, x28, [sp, #64]
    stp  x29, x30, [sp, #80]
    mrs  x9,  fpcr
    mrs  x10, fpsr
    stp  x9,  x10, [sp, #96]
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

    mov  x9, x0
    mov  x0, x1
    mov  x1, x2
    blr  x9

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
    ldp  x9,  x10, [sp, #96]
    msr  fpcr, x9
    msr  fpsr, x10
    ldp  x29, x30, [sp, #80]
    ldp  x27, x28, [sp, #64]
    ldp  x25, x26, [sp, #48]
    ldp  x23, x24, [sp, #32]
    ldp  x21, x22, [sp, #16]
    ldp  x19, x20, [sp, #0]
    add  sp, sp, #640
    ret
    .size zf_fw_call2_tramp, .-zf_fw_call2_tramp
