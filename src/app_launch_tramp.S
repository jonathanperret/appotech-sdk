/* Final step of apx_app_launch (src/app_launch.c), copied to and run from 0x0207f000, outside every window it writes.
 * Position independent: only PC-relative branches, no stack, no calls. Arguments: r3 = job table, r4 = stack for the new image,
 * r5 = its entry. Job table: u32 zero_count, {u32 dst, u32 len} x zero_count, u32 copy_count, {u32 dst, u32 src, u32 len} x copy_count.
 * Byte loops: the jobs only cover what overlapped the caller (a few hundred KiB at most).
 * Then the hand-off of apx_jump_to_rom (src/runtime.c): write back and drop every data-cache line of DDR, switch both caches off (the new
 * image enables its own from a clean state, as after the loader) and jump with the loader's stack, as a USB launch would. */
    .nodelay
    .section .text.apx_app_trampoline,"ax",@progbits
    .global apx_app_trampoline_start,apx_app_trampoline_end
    .type apx_app_trampoline_start,@function
apx_app_trampoline_start:
    l.lwz r6,0(r3)              /* zero jobs */
    l.addi r3,r3,4
1:  l.sfeqi r6,0
    l.bf 4f
    l.nop
    l.lwz r7,0(r3)              /* dst */
    l.lwz r8,4(r3)              /* len */
    l.addi r3,r3,8
2:  l.sfeqi r8,0
    l.bf 3f
    l.nop
    l.sb 0(r7),r0
    l.addi r7,r7,1
    l.addi r8,r8,-1
    l.j 2b
    l.nop
3:  l.addi r6,r6,-1
    l.j 1b
    l.nop
4:  l.lwz r6,0(r3)              /* copy jobs */
    l.addi r3,r3,4
5:  l.sfeqi r6,0
    l.bf 8f
    l.nop
    l.lwz r7,0(r3)              /* dst */
    l.lwz r10,4(r3)             /* src */
    l.lwz r8,8(r3)              /* len */
    l.addi r3,r3,12
6:  l.sfeqi r8,0
    l.bf 7f
    l.nop
    l.lbz r11,0(r10)
    l.sb 0(r7),r11
    l.addi r7,r7,1
    l.addi r10,r10,1
    l.addi r8,r8,-1
    l.j 6b
    l.nop
7:  l.addi r6,r6,-1
    l.j 5b
    l.nop
8:  l.movhi r3,0x0200           /* DDR start 0x02000000 */
    l.movhi r6,0x0240           /* DDR end   0x02400000 */
    l.addi r8,r0,255            /* 256 lines of 16 bytes = 4096 bytes */
9:  l.mtspr r0,r8,0x181c
    l.mtspr r0,r3,0x180c        /* write back this block */
    l.mtspr r0,r8,0x181c
    l.mtspr r0,r3,0x1814        /* then drop it */
    l.addi r3,r3,2048
    l.addi r3,r3,2048
    l.sfne r3,r6
    l.bf 9b
    l.nop
    l.addi r6,r0,6144           /* data-cache control, SPR 0x1800 */
    l.mfspr r7,r6,0
    l.andi r8,r7,0xfffe
    l.mtspr r6,r8,0             /* off */
    l.addi r6,r0,8192           /* instruction-cache control, SPR 0x2000 */
    l.mfspr r7,r6,0
    l.andi r8,r7,0xfffe
    l.mtspr r6,r8,0             /* off: discards every line */
    l.ori r1,r4,0
    l.jr r5
    l.nop
apx_app_trampoline_end:
    .size apx_app_trampoline_start,apx_app_trampoline_end-apx_app_trampoline_start
