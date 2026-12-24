    .nodelay
    .section .text.entry,"ax",@progbits
    .global _start,apx_spi_entry
    .type _start,@function
_start:
    l.addi r7,r0,0
    l.j 2f
    l.nop
    .type apx_spi_entry,@function
apx_spi_entry:
    l.movhi r7,0x5350
    l.ori r7,r7,0x4942
2:
    /* Before anything else, the state of whoever started us is put away. A launch from the stock firmware (USB, 0xDA, the BootROM
     * loader) leaves both caches on: the instruction cache still holds lines of the stock code at addresses this image now occupies, and
     * the CPU runs them in its place. apx_caches_enable() cannot help, it leaves a cache that is on alone. Seen on the vision-211646:
     * a build that hung at most starts from stock and at none with this. r3..r6 and r8 are free here (r7 is the boot marker).
     * The instruction cache first: off, then emptied through 0x2008 (off and on alone keeps the lines). */
    l.ori r3,r0,0x2000
    l.mfspr r4,r3,0
    l.addi r5,r0,-2
    l.and r4,r4,r5
    l.mtspr r3,r4,0
    l.ori r3,r0,0x2008
    l.mtspr r3,r0,0
    /* every interrupt line masked (stock leaves 16, 23 and 26 on) */
    l.ori r3,r0,0x4800
    l.mtspr r3,r0,0
    /* the data cache, if it is on: written back, then dropped, 4 KB at a time, and off */
    l.ori r3,r0,0x1800
    l.mfspr r4,r3,0
    l.andi r5,r4,1
    l.sfeqi r5,0
    l.bf 4f
    l.nop
    l.movhi r5,0x0200
    l.movhi r6,0x0240
    l.addi r8,r0,255
3:  l.mtspr r0,r8,0x181c
    l.mtspr r0,r5,0x180c
    l.mtspr r0,r8,0x181c
    l.mtspr r0,r5,0x1814
    l.addi r5,r5,2048
    l.addi r5,r5,2048
    l.sfne r5,r6
    l.bf 3b
    l.nop
    l.addi r5,r0,-2
    l.and r4,r4,r5
    l.mtspr r3,r4,0
4:
    l.movhi r10,hi(apx_boot_context)
    l.ori r10,r10,lo(apx_boot_context)
    l.sw 0(r10),r1
    l.sw 4(r10),r2
    l.sw 8(r10),r9
    l.ori r4,r0,0x18
    l.mfspr r5,r4,0
    l.sw 12(r10),r5
    l.sw 16(r10),r7
    /* Interrupts off (bits 1 and 2) and the BootROM's vectors (bit 14); the other status bits stay. */
    l.addi r6,r0,-0x4007
    l.and r5,r5,r6
    l.mtspr r4,r5,0
    l.movhi r1,hi(__stack_top)
    l.ori r1,r1,lo(__stack_top)
    l.jal apx_runtime_init
    l.nop
#ifdef APX_RUN_CONSTRUCTORS
    /* C++ images (startup_cxx.o): static constructors after .data/.bss and the heap are ready. */
    l.jal apx_run_constructors
    l.nop
#endif
    l.jal main
    l.nop
1:  l.jal apx_debug_poll
    l.nop
    l.j 1b
    l.nop
    .size _start,.-_start
