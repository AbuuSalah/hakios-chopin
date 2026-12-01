/*
 * mtkloader entry. LK starts this as a Linux arm64 Image: at 0x40080000, MMU and caches off,
 * x0 = LK's device tree. All memory is device memory until XNU turns its MMU on, so the C code
 * is built without SIMD and with strict alignment (build.sh).
 */
.global _start
.global jump_to_kernel
.global chain_stub
.global chain_stub_end
.global xnu_return_stub
.global psci_system_reset
.global psci_cpu_on
.global watcher_entry
.global mmu_on
.global dcache_clean_range
.global irq_wait
.section .text.boot

_start:
    /* Linux ARM64 Image header (64 bytes); chainboot.py fills image_size and two reserved words */
    b       primary_entry       /* code0 */
    .word   0                   /* code1 */
    .quad   0x80000             /* text_offset */
    .quad   0x02000000          /* image_size */
    .quad   0x0a                /* flags: little-endian, 4K pages, anywhere */
    .quad   0                   /* res2: unused */
    .quad   0                   /* res3: custom loader metadata: Android Image byte length */
    .quad   0                   /* res4: custom loader metadata: XNUP offset from _start */
    .ascii  "ARM\x64"
    .word   0

primary_entry:
    msr     daifset, #0xf
    mov     x19, x0

    mrs     x1, CurrentEL
    lsr     x1, x1, #2
    adrp    x2, mtk_vectors
    add     x2, x2, :lo12:mtk_vectors
    cmp     x1, #2
    b.ne    10f
    msr     vbar_el2, x2
    b       20f
10: msr     vbar_el1, x2
20:
    /* Chopin layout: stack [0x40068000,0x40070000), below the chain stub. */
    adr     x0, _start
    sub     x0, x0, #0x10000
    mov     sp, x0
    ldr     x0, =__bss_start
    ldr     x1, =__bss_end
1:  cmp     x0, x1
    b.ge    2f
    str     xzr, [x0], #8
    b       1b
2:
    mov     x0, x19
    bl      mtkloader_main
3:  wfe
    b       3b

/* jump_to_kernel(entry_pa, boot_args_pa): enter XNU at EL1h, MMU and caches off */
jump_to_kernel:
    msr     daifset, #0xf
    mov     x16, x0
    mov     x17, x1
    /* Make all loader writes visible before changing translation/cache state. */
    bl      dcache_clean_all
    mov     x0, x17             /* XNU boot_args in x0; reserved x1-x3 are zero */
    mov     x1, xzr
    mov     x2, xzr
    mov     x3, xzr
    mrs     x4, CurrentEL
    lsr     x4, x4, #2
    cmp     x4, #2
    b.ne    1f
    mrs     x5, sctlr_el2
    bic     x5, x5, #0x1
    bic     x5, x5, #0x4
    bic     x5, x5, #0x1000
    msr     sctlr_el2, x5
    dsb     sy
    isb
    tlbi    alle2
    dsb     sy
    isb
    mov     x5, #(1 << 31)      /* HCR_EL2.RW: EL1 is AArch64, stage 2 off */
    msr     hcr_el2, x5
    isb
    mov     x5, #0x3c5          /* EL1h, DAIF masked */
    msr     spsr_el2, x5
    msr     elr_el2, x16
    mrs     x5, sctlr_el1
    bic     x5, x5, #0x1
    bic     x5, x5, #0x4
    bic     x5, x5, #0x1000
    msr     sctlr_el1, x5
    dsb     sy
    isb
    ic      iallu
    tlbi    vmalle1
    dsb     sy
    isb
    eret
1:  mrs     x5, sctlr_el1
    bic     x5, x5, #0x1
    bic     x5, x5, #0x4
    bic     x5, x5, #0x1000
    msr     sctlr_el1, x5
    dsb     sy
    isb
    ic      iallu
    tlbi    vmalle1
    dsb     sy
    isb
    br      x16

/*
 * chain_stub(dtb, dst, src, len, entry): copy Android's Image down over this program and enter
 * it as LK would have. C copies the stub out of the way first. Position independent.
 */
chain_stub:
    mov     x7, x1               /* retain destination start for D-cache clean */
    add     x8, x1, x3           /* end of copied Android Image */
1:  ldr     x6, [x2], #8
    str     x6, [x1], #8
    subs    x3, x3, #8
    b.hi    1b
    /* Clean every D-cache line containing copied kernel bytes before chainback. */
    mrs     x9, ctr_el0
    ubfx    x9, x9, #16, #4      /* CTR_EL0.DminLine, in 32-bit words */
    mov     x10, #4
    lsl     x10, x10, x9         /* minimum D-cache line size, bytes */
    sub     x11, x10, #1
    bic     x7, x7, x11
2:  dc      cvac, x7
    add     x7, x7, x10
    cmp     x7, x8
    b.lo    2b
    dsb     sy
    ic      iallu
    dsb     sy
    isb
    mov     x1, xzr
    mov     x2, xzr
    mov     x3, xzr
    br      x4
chain_stub_end:

/*
 * XNU comes back here (loader_stub_slot[1], see xnu/files/osfmk/arm64/loader_return.c): after a
 * panic or an orderly end with the MMU on and this page mapped 1:1, or from its early exception
 * vector with the MMU off. x0 = log PA, x1 = log length, x2 = reason (0 end, 1 early exception,
 * 2 checkpoint), x3 = code (ESR for an exception), x4 = ELR, x5 = FAR.
 */
xnu_return_stub:
    msr     daifset, #0xf
    mov     x19, x0
    mov     x20, x1
    mov     x21, x2
    mov     x22, x3
    mov     x23, x4
    mov     x24, x5
    mov     x25, x29
    mov     x26, x30
    /* What XNU has only in its caches (its stack, its globals) goes to RAM before they go off */
    bl      dcache_clean_all
    mrs     x9, sctlr_el1
    bic     x9, x9, #0x1
    bic     x9, x9, #0x4
    bic     x9, x9, #0x1000
    msr     sctlr_el1, x9
    isb
    ic      iallu
    tlbi    vmalle1
    dsb     sy
    isb
    adrp    x9, mtk_vectors
    add     x9, x9, :lo12:mtk_vectors
    msr     vbar_el1, x9
    adrp    x9, xnu_fp
    add     x9, x9, :lo12:xnu_fp
    str     x25, [x9]            /* XNU's frame pointer and lr: mtkloader.c walks its stack */
    str     x26, [x9, #8]
    mrs     x10, tcr_el1
    str     x10, [x9, #16]
    mrs     x10, ttbr1_el1
    str     x10, [x9, #24]
    adr     x9, _start
    /* Keep the return stack below the relocated chain stub at 0x40078000. */
    sub     sp, x9, #0x10000
    mov     x0, x19
    mov     x1, x20
    mov     x2, x21
    mov     x3, x22
    mov     x4, x23
    mov     x5, x24
    bl      xnu_returned
1:  wfe
    b       1b

/* Clean and invalidate every data/unified cache level up to the point of coherency, by set/way. */
dcache_clean_all:
    mrs     x0, clidr_el1
    and     w3, w0, #0x07000000
    lsr     w3, w3, #23          /* LoC * 2 */
    cbz     w3, 5f
    mov     w10, #0              /* level * 2 */
1:  add     w2, w10, w10, lsr #1 /* level * 3 */
    lsr     w1, w0, w2
    and     w1, w1, #7
    cmp     w1, #2
    b.lt    4f                   /* no data cache at this level */
    msr     csselr_el1, x10
    isb
    mrs     x1, ccsidr_el1
    and     w2, w1, #7
    add     w2, w2, #4           /* log2(line size) */
    ubfx    w4, w1, #3, #10      /* ways - 1 */
    clz     w5, w4
    ubfx    w7, w1, #13, #15     /* sets - 1 */
2:  mov     w9, w4
3:  lsl     w6, w9, w5
    orr     w11, w10, w6
    lsl     w6, w7, w2
    orr     w11, w11, w6
    dc      cisw, x11
    subs    w9, w9, #1
    b.ge    3b
    subs    w7, w7, #1
    b.ge    2b
4:  add     w10, w10, #2
    cmp     w3, w10
    b.gt    1b
5:  dsb     sy
    isb
    ret

/* PSCI SYSTEM_RESET through ATF, which keeps DRAM refreshed (unlike a bare watchdog reset). */
psci_system_reset:
    ldr     x0, =0x84000009
    smc     #0
    ret

/* psci_cpu_on(mpidr, entry_pa, context): 0 on success */
psci_cpu_on:
    mov     x3, x2
    mov     x2, x1
    mov     x1, x0
    ldr     x0, =0xc4000003
    smc     #0
    ret

/* Second core, started by PSCI CPU_ON while XNU runs on the first: MMU and caches off. */
watcher_entry:
    msr     daifset, #0xf
    adrp    x9, mtk_vectors
    add     x9, x9, :lo12:mtk_vectors
    msr     vbar_el1, x9
    adr     x9, _start
    sub     sp, x9, #0x18000
    bl      watcher_main
1:  wfe
    b       1b

/*
 * mmu_on(l1_table_pa): 4K granule, 39-bit addresses from one level-1 table of 1 GB blocks,
 * MAIR attr 0 device nGnRnE, attr 1 normal write-back. Inner shareable, so this core's
 * cached reads see what the other cores have in their caches.
 */
mmu_on:
    ldr     x1, =0xff00
    msr     mair_el1, x1
    ldr     x1, =0x200803519     /* IPS 40 bit, EPD1, SH0 inner, ORGN0/IRGN0 WB, T0SZ 25 */
    msr     tcr_el1, x1
    msr     ttbr0_el1, x0
    isb
    tlbi    vmalle1
    dsb     sy
    isb
    mrs     x1, sctlr_el1
    orr     x1, x1, #0x1
    orr     x1, x1, #0x4
    orr     x1, x1, #0x1000
    msr     sctlr_el1, x1
    isb
    ret

/* dcache_clean_range(va, len): clean and invalidate to the point of coherency */
dcache_clean_range:
    add     x2, x0, x1
    mrs     x3, ctr_el0
    ubfx    x3, x3, #16, #4
    mov     x4, #4
    lsl     x4, x4, x3         /* DminLine is encoded in four-byte words */
    sub     x5, x4, #1
    bic     x0, x0, x5
1:  dc      civac, x0
    add     x0, x0, x4
    cmp     x0, x2
    b.lo    1b
    dsb     sy
    ret

/*
 * irq_wait(ticks): unmask IRQs and wait, so a timer interrupt can be taken; returns the number
 * of interrupts the handler saw. irq_count and irq_intid are C globals (mtkloader.c).
 */
irq_wait:
    mov     x19, x0
    msr     daifclr, #0x3        /* IRQ and FIQ on */
    isb
1:  isb
    mrs     x0, cntpct_el0
    cmp     x0, x19
    b.lo    1b
    msr     daifset, #0xf
    isb
    adrp    x0, irq_count
    add     x0, x0, :lo12:irq_count
    ldr     x0, [x0]
    ret

/* IRQ at EL1: take the interrupt, remember its number, silence both timers, end it. */
irq_entry:
    sub     sp, sp, #0x60
    stp     x0, x1, [sp, #0x00]
    stp     x2, x3, [sp, #0x10]
    stp     x4, x5, [sp, #0x20]
    mrs     x0, ICC_IAR1_EL1
    adrp    x1, irq_count
    add     x1, x1, :lo12:irq_count
    ldr     x2, [x1]
    add     x2, x2, #1
    str     x2, [x1]
    adrp    x1, irq_intid
    add     x1, x1, :lo12:irq_intid
    str     x0, [x1]
    mov     x3, #2               /* IMASK: stop the timer asking */
    msr     cntv_ctl_el0, x3
    msr     cntp_ctl_el0, x3
    isb
    cmp     x0, #1020
    b.hs    1f                   /* 1023 = spurious: nothing to end */
    msr     ICC_EOIR1_EL1, x0
    isb
1:  ldp     x0, x1, [sp, #0x00]
    ldp     x2, x3, [sp, #0x10]
    ldp     x4, x5, [sp, #0x20]
    add     sp, sp, #0x60
    eret

/* Any exception in the loader: ESR/ELR/FAR and the vector offset to C (loader_fault). */
.macro vec off
    .balign 0x80
    mov     x0, #\off
    b       fault_common
.endm

fault_common:
    mrs     x4, CurrentEL
    lsr     x4, x4, #2
    cmp     x4, #2
    b.ne    1f
    mrs     x1, esr_el2
    mrs     x2, elr_el2
    mrs     x3, far_el2
    b       2f
1:  mrs     x1, esr_el1
    mrs     x2, elr_el1
    mrs     x3, far_el1
2:  adr     x5, _start
    sub     sp, x5, #0x10000
    bl      loader_fault
3:  wfe
    b       3b

    .balign 0x800
mtk_vectors:
    vec 0x000
    .balign 0x80
    b       irq_entry
    vec 0x100
    vec 0x180
    vec 0x200
    .balign 0x80
    b       irq_entry
    vec 0x300
    vec 0x380
    vec 0x400
    vec 0x480
    vec 0x500
    vec 0x580
    vec 0x600
    vec 0x680
    vec 0x700
    vec 0x780
