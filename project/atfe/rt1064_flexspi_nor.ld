/*
 * Linker script for the MIMXRT1064 (Teensy 4.1 / Seekfree RT1064 board)
 * using Arm Toolchain for Embedded (ATfE: clang + lld + picolibc).
 *
 * This is the GNU ld equivalent of project/mdk/scf/MIMXRT1064xxxxx_flexspi_nor.scf.
 *
 * Memory layout (same as the AC6 scatter file):
 *   0x70000000  FlexSPI NOR  boot header / IVT + DCD / vector table /
 *                           startup code / flash load image of SDRAM text
 *   0x80000000  SDRAM        vector table copy (filled by SystemInit)
 *   0x80000400  SDRAM        application code + rodata (copied from flash
 *                           by Reset_Handler before entering _start)
 *   0x20000000  DTCM         .data / .bss / workspace
 *   0x2006E000  DTCM         stack (8 KiB, grows down from 0x20070000)
 */

ENTRY(Reset_Handler)

MEMORY
{
    FLASH     (rx)  : ORIGIN = 0x70000000, LENGTH = 0x00400000
    DTCM      (rwx) : ORIGIN = 0x20000000, LENGTH = 0x00070000
    OCRAM     (rwx) : ORIGIN = 0x20200000, LENGTH = 0x00080000
    ITCM      (rwx) : ORIGIN = 0x00000000, LENGTH = 0x00010000
    SDRAM     (rwx) : ORIGIN = 0x80000000, LENGTH = 0x01E00000
    SDRAM_NC  (rwx) : ORIGIN = 0x81E00000, LENGTH = 0x00200000
}

/* Stack lives at the top of DTCM, matching ARM_LIB_STACK in the scatter file. */
__StackTop   = ORIGIN(DTCM) + LENGTH(DTCM);
__StackLimit = __StackTop - 0x2000;
__stack      = __StackTop;

SECTIONS
{
    /* ---- FlexSPI NOR boot header -------------------------------------- */

    .boot_hdr.conf 0x70000000 : {
        KEEP(*(.boot_hdr.conf))
    } > FLASH

    .boot_hdr.ivt 0x70001000 : {
        KEEP(*(.boot_hdr.ivt))
        KEEP(*(.boot_hdr.boot_data))
        KEEP(*(.boot_hdr.dcd_data))
    } > FLASH

    /* ---- Vector table in flash ---------------------------------------- */

    .isr_vector 0x70002000 : {
        KEEP(*(.isr_vector))
    } > FLASH

    __VECTOR_TABLE     = ADDR(.isr_vector);
    __interrupt_vector = ADDR(.isr_vector);

    /* ---- Code that must execute from flash before SDRAM is populated --
     * Reset_Handler copies the flash load image of .sdram_text to SDRAM,
     * then calls SystemInit and _start (picolibc crt0), so these objects
     * stay resident in flash.
     */
    .flash_text 0x70002400 : {
        *startup_MIMXRT1064.o(.text .text.*)
        *system_MIMXRT1064.o(.text .text.*)
        *crt0.o(.text .text.*)
        *(.flash_text .flash_text.*)
        *startup_MIMXRT1064.o(.rodata .rodata.*)
        *system_MIMXRT1064.o(.rodata .rodata.*)
        *crt0.o(.rodata .rodata.*)
        . = ALIGN(4);
    } > FLASH

    /* ---- Application code + read-only data in SDRAM ------------------- */

    .sdram_text 0x80000400 : {
        *(.text .text.* .gnu.linkonce.t.*)
        *(.glue_7 .glue_7t .vfp11_veneer .v4_bx)
        *(.fini .fini.*)
        KEEP(*(.init))

        . = ALIGN(4);
        *(.rodata .rodata.* .gnu.linkonce.r.*)
        *(.rdata .rdata.*)
        *(.srodata .srodata.*)
        *(.data.rel.ro .data.rel.ro.*)
        *(.got .got.*)
        *(.toc .toc.*)
        *(.jcr)

        . = ALIGN(4);
        PROVIDE_HIDDEN(__preinit_array_start = .);
        KEEP(*(.preinit_array))
        PROVIDE_HIDDEN(__preinit_array_end = .);
        PROVIDE_HIDDEN(__init_array_start = .);
        KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*) SORT_BY_INIT_PRIORITY(.ctors.*)))
        KEEP(*(.init_array .ctors))
        PROVIDE_HIDDEN(__init_array_end = .);
        PROVIDE_HIDDEN(__fini_array_start = .);
        KEEP(*(SORT_BY_INIT_PRIORITY(.fini_array.*) SORT_BY_INIT_PRIORITY(.dtors.*)))
        KEEP(*(.fini_array .dtors))
        PROVIDE_HIDDEN(__fini_array_end = .);

        . = ALIGN(4);
    } > SDRAM AT> FLASH

    __sdram_text_start = ADDR(.sdram_text);
    __sdram_text_end   = ADDR(.sdram_text) + SIZEOF(.sdram_text);
    __sdram_text_load  = LOADADDR(.sdram_text);

    /* ---- Initialised data in DTCM ------------------------------------- */

    .data ORIGIN(DTCM) : {
        *(.data .data.* .gnu.linkonce.d.*)
        *(.sdata .sdata.* .sdata2 .sdata2.*)
        *(.lit .lit.*)
        /* Seekfree non-cacheable / DMA sections: keep them in DTCM. */
        *(NonCacheable.init)
        *(.NonCacheable.init)
        *(m_usb_dma_init_data)
        *(.m_usb_dma_init_data)
        *(.OCRAM_CACHE.init)
        *(.SDRAM_CACHE.init)
        *(.SDRAM_NonCacheable.init)
        *(.ITCM_NonCacheable.init)
        . = ALIGN(4);
    } > DTCM AT> FLASH

    __data_start  = ADDR(.data);
    __data_source = LOADADDR(.data);
    __data_size   = SIZEOF(.data);
    __data_end    = ADDR(.data) + SIZEOF(.data);
    __edata       = __data_end;
    _edata        = __data_end;
    edata         = __data_end;

    /* ---- Zero-initialised data in DTCM -------------------------------- */

    .bss (NOLOAD) : {
        *(.bss .bss.* .gnu.linkonce.b.*)
        *(.sbss .sbss.* .scommon)
        *(COMMON)
        *(NonCacheable)
        *(.NonCacheable)
        *(m_usb_dma_noninit_data)
        *(.m_usb_dma_noninit_data)
        . = ALIGN(8);
        __bss_end = .;
    } > DTCM

    __bss_start = ADDR(.bss);
    __bss_size  = __bss_end - __bss_start;
    _end        = __bss_end;
    end         = __bss_end;
    __end       = __bss_end;

    /* picolibc heap grows up from the end of .bss to the stack bottom. */
    __heap_start = __bss_end;
    __heap_end   = __StackLimit;
    __heap_size  = __heap_end - __heap_start;

    /* picolibc TLS / crt0 bookkeeping (no TLS variables are used). */
    __tls_align            = 8;
    __tls_base             = ADDR(.bss);
    __arm32_tls_tcb_offset = 8;

    /* picolibc crt0 keeps a pointer to the application vector table. */
    PROVIDE(__weak_interrupt_vector = ADDR(.isr_vector));

    /* Note: the Seekfree AT_*_SECTION macros (OCRAM/ITCM/SDRAM_CACHE/
       SDRAM_NonCacheable) are mapped into DTCM's .data/.bss by the wildcards
       above.  The benchmark does not use those regions; OCRAM, ITCM and
       SDRAM_NC are declared in MEMORY only to document the hardware map. */

    /DISCARD/ : {
        *(.note .note.*)
        *(.comment)
        *(.eh_frame .eh_frame.*)
        *(.ARM.exidx* .ARM.extab* .gnu.linkonce.armextab.*)
    }
}

ASSERT(__bss_end <= __StackLimit,
       "ERROR: DTCM .data/.bss overflows into the 8 KiB stack region");
