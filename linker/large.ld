/* Large-application layout (make LAYOUT=large): one contiguous window of 3.5 MiB, 0x02080000..0x023fffff, for images that do not fit the
 * standard split layout (linker/ram.ld) — C++ programs, SDL, ported software. Code, data, every buffer, the stack and then the heap share it;
 * the heap takes whatever is left (HEAP_SIZE is only a minimum, checked below).
 *
 * The window covers every SDK reservation above the loader's own scratch (0x02000000..0x0207ffff) plus the gap 0x02100000..0x0217ffff that
 * the split layout never used. That gap holds stock-firmware data when launching from stock, and research/large-layout.md records that the
 * stock loader keeps working with it cleared. Launch with apxtool sdk launch --reclaim-large. The image cannot be an SPI boot image (the
 * BootROM loads one contiguous block to 0x02180000); it is launched over USB or from the SD card by examples/sd-boot. */
ENTRY(_start)
MEMORY { APP (rwx) : ORIGIN = 0x02080000, LENGTH = 0x380000 }
REGION_ALIAS("APX_CXX_LIB", APP);
__heap_size = DEFINED(APX_HEAP_SIZE) ? APX_HEAP_SIZE : 16K;
__app_window_start = ORIGIN(APP);
__app_window_end = ORIGIN(APP) + LENGTH(APP);
SECTIONS {
 /* Language support (linker/c or linker/cxx apx_lang.ld, chosen by the Makefile with -L); before .text so its archive patterns win. */
 INCLUDE apx_lang.ld
 .text : ALIGN(4) { FILL(0x00000015) KEEP(*(.text.entry)) *(.text .text.*) } > APP
 .rodata : ALIGN(4) { *(.rodata .rodata.*) *(.gcc_except_table .gcc_except_table.*) } > APP
 .init_array : ALIGN(4) {
    __preinit_array_start = .; KEEP(*(.preinit_array)) __preinit_array_end = .;
    __init_array_start = .; KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*) SORT_BY_INIT_PRIORITY(.ctors.*))) KEEP(*(.init_array .ctors)) __init_array_end = .;
    __fini_array_start = .; KEEP(*(SORT_BY_INIT_PRIORITY(.fini_array.*) SORT_BY_INIT_PRIORITY(.dtors.*))) KEEP(*(.fini_array .dtors)) __fini_array_end = .;
 } > APP
 .data : ALIGN(4) { __data_start = .; *(.data .data.* .sdata .sdata.*) __data_end = .; } > APP
 __data_source = LOADADDR(.data);
 /* Everything after this point is NOLOAD: zero at launch (the window is cleared by the launcher), .bss cleared again by apx_runtime_init. */
 .bss (NOLOAD) : ALIGN(8) { __bss_start = .; *(.bss .bss.* .sbss .sbss.* COMMON) __bss_end = .; } > APP
 .extra_bss (NOLOAD) : ALIGN(32) { __extra_bss_start = .; *(.extra_bss .extra_bss.*) __extra_bss_end = .; } > APP
 .noinit (NOLOAD) : ALIGN(8) { *(.noinit .noinit.*) } > APP
 .large_buffer (NOLOAD) : ALIGN(32) { __large_buffer_start = .; *(.large_buffer) __large_buffer_end = .; } > APP
 .jpeg_buffer (NOLOAD) : ALIGN(32) { __jpeg_buffer_start = .; *(.jpeg_buffer) __jpeg_buffer_end = .; } > APP
 .display_dma (NOLOAD) : ALIGN(32) { __display_dma_start = .; *(.display_dma) __display_dma_end = .; } > APP
 .stack (NOLOAD) : ALIGN(16) { __stack_bottom = .; . += 64K; __stack_top = .; } > APP
 .heap (NOLOAD) : ALIGN(8) { __heap_start = .; . = ORIGIN(APP) + LENGTH(APP); __heap_end = .; } > APP
 /* No separate extra-RAM bank in this layout: the debug link reports the whole window instead (src/debug.c). */
 __extra_ram_start = 0; __extra_ram_end = 0;
 /DISCARD/ : { *(.comment) *(.note*) }
}
ASSERT(__heap_end - __heap_start >= __heap_size, "large layout: heap smaller than HEAP_SIZE")
