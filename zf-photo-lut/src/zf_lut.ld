/* SPDX-License-Identifier: GPL-3.0-only */
/* Linker script for Nikon Zf C3.01 in-camera 3D LUT + LiveView + Menu runtime.
 * RX code cave: 0x401f0000..0x401fc000 (48 KiB inside 64 KiB identity-mapped XIP
 *               window VA==PA, verified 100% zero in stock EG, zero overlap with zf-mods).
 */
MEMORY
{
    CODE_CAVE (rx)  : ORIGIN = 0x401f0000, LENGTH = 0xc000
}

SECTIONS
{
    .text 0x401f0000 : {
        *(.text.veneer)
        *(.text .text.*)
        *(.rodata .rodata.*)
        *(.data.rel.ro .data.rel.ro.*)
        . = ALIGN(4);
    } > CODE_CAVE

    /DISCARD/ : {
        *(.comment)
        *(.eh_frame*)
        *(.ARM.attributes)
        *(.note*)
    }
}

ASSERT(SIZEOF(.text) <= 0xa000, "Code+rodata exceeds 40 KiB (0x401fa000..0x401fc000 reserved for spliced menu tables)")
