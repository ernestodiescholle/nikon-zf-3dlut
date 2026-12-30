/* SPDX-License-Identifier: GPL-3.0-only */
/* Linker script for the permanent minimal EG Card-Loader Stub (0x401f0000, < 8 KiB). */
ENTRY(zf_stub_veneer_151)

SECTIONS {
    . = 0x401f0000;
    .text : {
        *(.text.veneer)
        *(.text*)
        . = ALIGN(8);
        *(.rodata*)
        . = ALIGN(8);
    }
    /DISCARD/ : {
        *(.comment)
        *(.note*)
        *(.eh_frame*)
        *(.ARM*)
        *(.bss*)
        *(.data*)
    }
}
