/* C images (included from the main linker script): no unwinder, so libgcc's unwind tables are dropped. */
/DISCARD/ : { *(.eh_frame*) }
