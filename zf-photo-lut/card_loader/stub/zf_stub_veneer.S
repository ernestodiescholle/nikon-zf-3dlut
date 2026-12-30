/* SPDX-License-Identifier: GPL-3.0-only */
/* Permanent AArch64 EL1 veneers for Nikon Zf (C3.01) Card-Loader Stub V8.0 (ABI v3).
 * Hosts 9 EXPEED 7 MIPU_LV / MIPU Still BL veneers (slots 0..8) plus 9 Z52-aligned
 * PNG/JPEG/LiveView/HUD-Assist/Aux-MIPU veneers (slots 9..17) on top of the existing
 * 151, JPEG, StrLookup (0x6400..0x67FF = 1024 IDs), and RawMCU hooks.
 * When plugin_ready == 0, every veneer performs an immediate zero-overhead stock passthrough
 * (slot 4 LV_S2 triggers bounded boot probing once while load_attempted == 0). */
    .section .text.veneer,"ax",@progbits
    .balign 4

/* 1) 0x40ca39bc: replaces BL 0x40c0de2c (engine151 still start) */
    .global zf_stub_veneer_151
    .type zf_stub_veneer_151,%function
zf_stub_veneer_151:
    stp x29, x30, [sp, #-80]!
    stp x0,  x1,  [sp, #16]
    stp x2,  x3,  [sp, #32]
    stp x4,  x5,  [sp, #48]
    stp x6,  x7,  [sp, #64]
    bl  zf_stub_on_151_start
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
    .size zf_stub_veneer_151, .-zf_stub_veneer_151

/* 2) 0x40c9cd64: replaces BL 0x40c0d300 (engine15e2 JPEG encode config) */
    .balign 4
    .global zf_stub_veneer_jpeg
    .type zf_stub_veneer_jpeg,%function
zf_stub_veneer_jpeg:
    stp x29, x30, [sp, #-80]!
    stp x0,  x1,  [sp, #16]
    stp x2,  x3,  [sp, #32]
    stp x4,  x5,  [sp, #48]
    stp x6,  x7,  [sp, #64]
    mov x0,  x1
    bl  zf_stub_on_jpeg_encode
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
    .size zf_stub_veneer_jpeg, .-zf_stub_veneer_jpeg

/* 3) 0x40338ee8: replaces `movz x9, #0xf6a8` (Stock) or `b 0x40918800` (zf-mods 28-localization). */
    .balign 4
    .global zf_stub_veneer_str
    .type zf_stub_veneer_str,%function
zf_stub_veneer_str:
    mov  w8, #0x6400
    sub  w8, w1, w8
    cmp  w8, #0x400
    b.hs 1f
    b    zf_stub_on_str_lookup
1:
    movz x16, #0x6400
    movk x16, #0x0281, lsl #16
    movk x16, #0x000a, lsl #32
    ldr  w8, [x16, #0x0c]
    cbnz w8, 2f
    stp  x29, x30, [sp, #-64]!
    stp  x0,  x1,  [sp, #16]
    stp  x2,  x3,  [sp, #32]
    stp  x4,  x5,  [sp, #48]
    bl   zf_stub_on_str_boot_probe
    ldp  x4,  x5,  [sp, #48]
    ldp  x2,  x3,  [sp, #32]
    ldp  x0,  x1,  [sp, #16]
    ldp  x29, x30, [sp], #64
    movz x16, #0x6400
    movk x16, #0x0281, lsl #16
    movk x16, #0x000a, lsl #32
2:
    ldr  x16, [x16, #0x138]
    cbz  x16, 3f
    br   x16
3:
    movz x9, #0xf6a8
    movz x16, #0x8eec
    movk x16, #0x4033, lsl #16
    br   x16
    .size zf_stub_veneer_str, .-zf_stub_veneer_str

/* 4) 0x40d2a7dc: replaces `stp x19, x30, [sp, #-16]!` at root 52B raw MCU input submission. */
    .balign 4
    .global zf_stub_veneer_mcu
    .type zf_stub_veneer_mcu,%function
zf_stub_veneer_mcu:
    sub sp, sp, #96
    stp x29, x30, [sp, #0]
    add x1, sp, #16
    bl  zf_stub_on_raw_mcu
    adr x30, 1f
    stp x19, x30, [sp, #-16]!
    movz x16, #0xa7e0
    movk x16, #0x40d2, lsl #16
    br  x16
1:
    ldp x29, x30, [sp, #0]
    add sp, sp, #96
    ret
    .size zf_stub_veneer_mcu, .-zf_stub_veneer_mcu

/* 5) EXPEED 7 MIPU + Z52 PNG/JPEG/LiveView hook veneers (slots 0..14) */
.macro MIPU_VENEER idx, tlo, thi
    .balign 4
    .global zf_stub_mipu_\idx
    .type zf_stub_mipu_\idx,%function
zf_stub_mipu_\idx:
    movz x10, #\tlo
    movk x10, #\thi, lsl #16
    mov  w9, #\idx
    b    zf_stub_mipu_common
    .size zf_stub_mipu_\idx, .-zf_stub_mipu_\idx
.endm

MIPU_VENEER  0, 0xd2b0, 0x4101  /* pc_lv_stage0:       0x40e574ac -> bl 0x4101d2b0 */
MIPU_VENEER  1, 0xe000, 0x4101  /* pc_still_fe_stage0: 0x40e596a0 -> bl 0x4101e000 */
MIPU_VENEER  2, 0xe000, 0x4101  /* pc_still_be_stage0: 0x40e6c20c -> bl 0x4101e000 */
MIPU_VENEER  3, 0xd73c, 0x4101  /* mipu_lv_s1:         0x40e578d4 -> bl 0x4101d73c */
MIPU_VENEER  4, 0xd980, 0x4101  /* mipu_lv_s2:         0x40e57a14 -> bl 0x4101d980 */
MIPU_VENEER  5, 0xe670, 0x4101  /* mipu_still_fe_s1:   0x40e5981c -> bl 0x4101e670 */
MIPU_VENEER  6, 0xe924, 0x4101  /* mipu_still_fe_s2:   0x40e599bc -> bl 0x4101e924 */
MIPU_VENEER  7, 0xe670, 0x4101  /* mipu_still_be_s1:   0x40e6c474 -> bl 0x4101e670 */
MIPU_VENEER  8, 0xe924, 0x4101  /* mipu_still_be_s2:   0x40e6c62c -> bl 0x4101e924 */
MIPU_VENEER  9, 0x8a1c, 0x4033  /* png_asset_get_0:    0x40335c3c -> bl 0x40338a1c */
MIPU_VENEER 10, 0x8a1c, 0x4033  /* png_asset_get_1:    0x40335dc4 -> bl 0x40338a1c */
MIPU_VENEER 11, 0xd5c0, 0x40c0  /* jpeg_kick_0:        0x40c9cd7c -> bl 0x40c0d5c0 */
MIPU_VENEER 12, 0xd5c0, 0x40c0  /* jpeg_kick_1:        0x40c9cdc4 -> bl 0x40c0d5c0 */
MIPU_VENEER 13, 0x6394, 0x402d  /* lv_disp_task_sub:   0x402bf56c -> b  0x402d6394 */
MIPU_VENEER 14, 0x9930, 0x402d  /* lv_disp_submit:     0x402d6644 -> bl 0x402d9930 */
MIPU_VENEER 15, 0x7a24, 0x4041  /* hud_assist_vis_set: 6x sites   -> bl 0x40417a24 */
MIPU_VENEER 16, 0x674c, 0x4043  /* hud_assist_commit:  0x40444bd4 -> bl 0x4043674c */
MIPU_VENEER 17, 0xd870, 0x4101  /* mipu_lv_aux:        0x40e57c10 -> bl 0x4101d870 */

    .balign 4
    .global zf_stub_mipu_common
    .type zf_stub_mipu_common,%function
zf_stub_mipu_common:
    movz x16, #0x6400
    movk x16, #0x0281, lsl #16
    movk x16, #0x000a, lsl #32
    ldr  w11, [x16, #0x0c]          /* plugin_ready */
    cbnz w11, .Lmipu_active
    cmp  w9, #4                     /* slot 4 = LV S2: bounded boot probe */
    b.ne .Lmipu_pass
    ldr  w11, [x16, #0x10]          /* load_attempted */
    cbz  w11, .Lmipu_probe
    ldr  w11, [x16, #0x14]          /* load_rc */
    cmn  w11, #1                    /* retry bounded probes only while load_rc == -1 */
    b.ne .Lmipu_pass
    ldr  w11, [x16, #0x70]          /* hits_lv_calls */
    cmp  w11, #905
    b.hs .Lmipu_pass
.Lmipu_probe:
    stp  x29, x30, [sp, #-96]!
    stp  x19, x20, [sp, #16]
    stp  x0,  x1,  [sp, #32]
    stp  x2,  x3,  [sp, #48]
    stp  x4,  x5,  [sp, #64]
    stp  x6,  x7,  [sp, #80]
    mov  w19, w9
    mov  x20, x10
    bl   zf_stub_on_mipu_boot_probe
    movz x16, #0x6400
    movk x16, #0x0281, lsl #16
    movk x16, #0x000a, lsl #32
    ldr  w11, [x16, #0x0c]          /* check if plugin became ready during probe */
    cbnz w11, .Lmipu_run_loaded
    ldp  x6,  x7,  [sp, #80]
    ldp  x4,  x5,  [sp, #64]
    ldp  x2,  x3,  [sp, #48]
    ldp  x0,  x1,  [sp, #32]
    mov  x10, x20
    ldp  x19, x20, [sp, #16]
    ldp  x29, x30, [sp], #96
.Lmipu_pass:
    br   x10

.Lmipu_active:
    stp  x29, x30, [sp, #-96]!
    stp  x19, x20, [sp, #16]
    stp  x0,  x1,  [sp, #32]
    stp  x2,  x3,  [sp, #48]
    stp  x4,  x5,  [sp, #64]
    stp  x6,  x7,  [sp, #80]
    mov  w19, w9
    mov  x20, x10
.Lmipu_run_loaded:
    mov  w0,  w19
    add  x1,  sp, #32
    bl   zf_stub_on_mipu_before
    ldp  x6,  x7,  [sp, #80]
    ldp  x4,  x5,  [sp, #64]
    ldp  x2,  x3,  [sp, #48]
    ldp  x0,  x1,  [sp, #32]
    blr  x20
    stp  x0,  x1,  [sp, #32]
    mov  w0,  w19
    add  x1,  sp, #32
    bl   zf_stub_on_mipu_after
    ldp  x0,  x1,  [sp, #32]
    ldp  x19, x20, [sp, #16]
    ldp  x29, x30, [sp], #96
    ret
    .size zf_stub_mipu_common, .-zf_stub_mipu_common
