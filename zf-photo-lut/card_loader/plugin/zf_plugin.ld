/* SPDX-License-Identifier: GPL-3.0-only */
/* PIE linker script for SD-card-loaded ZFLUT.BIN (base VA 0x0, hardware W^X split).
 * Everything before __plugin_exec_end (4 KiB aligned) is locked EL1 RO+X after relocation;
 * .data and .bss remain RW+XN (never executable). */
ENTRY(zf_plugin_init)

SECTIONS {
    . = 0x0;

    .text : {
        KEEP(*(.text.entry))
        *(.text*)
        . = ALIGN(4096);
    }
    __plugin_exec_end = .;

    .rodata : {
        *(.rodata*)
        . = ALIGN(8);
    }

    /* Relocated read-only tables (vtbls, menu evgs, GOT if any): relocated while RW, non-exec! */
    .data.rel.ro : {
        *(.data.rel.ro*)
        *(.got*)
        . = ALIGN(8);
    }

    .data : {
        *(.data*)
        . = ALIGN(8);
    }
    __plugin_image_end = .;

    .bss (NOLOAD) : {
        *(.bss*)
        *(COMMON)
        . = ALIGN(8);
    }
    __plugin_bss_end = .;

    /* Keep ELF dynamic metadata AFTER __plugin_bss_end so it consumes 0 exec/BSS bytes */
    .rela.dyn : { *(.rela.dyn*) }
    .rela.plt : { *(.rela.plt*) }
    .dynsym   : { *(.dynsym*) }
    .dynstr   : { *(.dynstr*) }
    .hash     : { *(.hash*) }
    .dynamic  : { *(.dynamic*) }

    /DISCARD/ : {
        *(.comment)
        *(.note*)
        *(.eh_frame*)
        *(.ARM*)
        *(.interp)
    }
}
