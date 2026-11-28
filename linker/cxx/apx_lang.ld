/* C++ images (included from the main linker script, before .text). The script defines the APX_CXX_LIB region.
 * The C++ runtime and what it pulls from the C runtime (iostream/locale need wide printf, strftime, strtod; exceptions need libgcc's
 * unwinder): code and read-only tables of libstdc++, libsupc++, libc and libgcc go there, out of the main code window. It is all DDR, so
 * placement costs no speed. Their .data/.bss stay with everything else. */
.cxx_code : ALIGN(4) {
    *libstdc++.a:*(.text .text.*) *libsupc++.a:*(.text .text.*) *libc.a:*(.text .text.*) *libgcc.a:*(.text .text.*)
} > APX_CXX_LIB
.cxx_tables : ALIGN(4) {
    *libstdc++.a:*(.rodata .rodata.* .gcc_except_table .gcc_except_table.*) *libsupc++.a:*(.rodata .rodata.* .gcc_except_table .gcc_except_table.*)
    *libc.a:*(.rodata .rodata.*) *libgcc.a:*(.rodata .rodata.*)
} > APX_CXX_LIB
/* Unwind tables for exceptions. crtbegin.o's __EH_FRAME_BEGIN__ must come first and crtend.o's zero terminator last, whatever the
 * command-line order: frame_dummy (crtbegin.o, run from .init_array) registers the table from that label. */
.eh_frame : ALIGN(4) {
    KEEP(*crtbegin.o(.eh_frame)) KEEP(*(EXCLUDE_FILE(*crtbegin.o *crtend.o) .eh_frame)) KEEP(*crtend.o(.eh_frame))
} > APX_CXX_LIB
/DISCARD/ : { *(.eh_frame_hdr) }
