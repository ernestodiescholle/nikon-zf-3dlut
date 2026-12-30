/* SPDX-License-Identifier: GPL-3.0-only */
/* AArch64 EL1 veneers for Nikon Zf C3.01:
 *  1) 0x40ca39bc: replaces BL 0x40c0de2c (engine151 start -> still epoch bump)
 *  2) 0x40c9cd64: replaces BL 0x40c0d300 (engine15e2 JPEG encode config -> NV16 3D LUT)
 *  3) 0x40338ee8: replaces movz x9, #0xf6a8 (UI UTF-16LE string lookup, IDs 0x6400..0x643f)
 *
 * All veneers preserve caller-expected registers across C calls (C code is compiled
 * with -mgeneral-regs-only -ffixed-x18 so no FP/NEON or x18 state is touched).
 */
    .section .text.veneer,"ax",@progbits
    .balign 4

    .global zf_lut_veneer_151
    .type zf_lut_veneer_151,%function
zf_lut_veneer_151:
    stp x29, x30, [sp, #-80]!
    stp x0,  x1,  [sp, #16]
    stp x2,  x3,  [sp, #32]
    stp x4,  x5,  [sp, #48]
    stp x6,  x7,  [sp, #64]
    bl  zf_lut_on_151_start
    ldp x6,  x7,  [sp, #64]
    ldp x4,  x5,  [sp, #48]
    ldp x2,  x3,  [sp, #32]
    ldp x0,  x1,  [sp, #16]
    ldp x29, x30, [sp], #80
    movz x16, #0xde2c
    movk x16, #0x40c0, lsl #16
    movz x30, #0x39c0
    movk x30, #0x40ca, lsl #16
    br  x16
    .size zf_lut_veneer_151, .-zf_lut_veneer_151

    .balign 4
    .global zf_lut_veneer_jpeg
    .type zf_lut_veneer_jpeg,%function
zf_lut_veneer_jpeg:
    stp x29, x30, [sp, #-80]!
    stp x0,  x1,  [sp, #16]
    stp x2,  x3,  [sp, #32]
    stp x4,  x5,  [sp, #48]
    stp x6,  x7,  [sp, #64]
    mov x0,  x1
    bl  zf_lut_on_jpeg_encode
    ldp x6,  x7,  [sp, #64]
    ldp x4,  x5,  [sp, #48]
    ldp x2,  x3,  [sp, #32]
    ldp x0,  x1,  [sp, #16]
    ldp x29, x30, [sp], #80
    movz x16, #0xd300
    movk x16, #0x40c0, lsl #16
    movz x30, #0xcd68
    movk x30, #0x40c9, lsl #16
    br  x16
    .size zf_lut_veneer_jpeg, .-zf_lut_veneer_jpeg

/* 3) 0x40338ee8: replaces `movz x9, #0xf6a8` at entry of UI UTF-16LE string lookup
 *    void lookup_str(uint32_t lang_id, uint32_t str_id, const uint16_t **out_ptr, uint32_t *out_len)
 *    Intercepts custom IDs 0x6400..0x643f (64 IDs); all stock IDs fall through cleanly.
 */
    .balign 4
    .global zf_lut_veneer_str
    .type zf_lut_veneer_str,%function
zf_lut_veneer_str:
    mov  w8, #0x6400
    sub  w8, w1, w8
    cmp  w8, #64
    b.hs 1f
    b    zf_lut_str_lookup_c
1:
    movz x9, #0xf6a8
    movz x16, #0x8eec
    movk x16, #0x4033, lsl #16
    br   x16
    .size zf_lut_veneer_str, .-zf_lut_veneer_str

/* 4) 0x40d2a7dc: replaces `stp x19, x30, [sp, #-16]!` at entry of raw 52-byte MCU hardware
 *    input submission (`void mcu_submit_raw_52B(const void *raw_52b)` -> copies to 0xa0334d6ac
 *    before broadcasting to BOTH Shooting/WB/Exposure/REC AND UI/Menu subscribers).
 *    Filters a stack-local 52-byte copy so consumed Fn/Dial/REC/AE-L events in LiveView are
 *    cleanly masked before ANY stock subsystem sees them, while all other buttons pass through.
 */
    .balign 4
    .global zf_lut_veneer_input
    .type zf_lut_veneer_input,%function
zf_lut_veneer_input:
    sub sp, sp, #96
    stp x29, x30, [sp, #0]
    add x1, sp, #16
    bl  zf_lut_on_raw_mcu
    adr x30, 1f
    stp x19, x30, [sp, #-16]!
    movz x16, #0xa7e0
    movk x16, #0x40d2, lsl #16
    br  x16
1:
    ldp x29, x30, [sp, #0]
    add sp, sp, #96
    ret
    .size zf_lut_veneer_input, .-zf_lut_veneer_input
