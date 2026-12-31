/* SPDX-License-Identifier: AGPL-3.0-or-later */
.section ".text.boot", "ax"
.global _start

_start:
    /* Only core 0 runs the OS; park the rest. */
    mrs     x1, mpidr_el1
    and     x1, x1, #0xff
    cbnz    x1, park

    mrs     x19, CurrentEL
    lsr     x19, x19, #2
    cmp     x19, #2
    b.ne    in_el1

    /* Entered at EL2 (e.g. -M virt,virtualization=on): drop to EL1. */
    mov     x0, #(1 << 31)              /* HCR_EL2.RW: EL1 is AArch64 */
    msr     hcr_el2, x0
    mov     x0, #3                      /* EL1 may use the counters */
    msr     cnthctl_el2, x0
    msr     cntvoff_el2, xzr
    mov     x0, #0x33ff                 /* do not trap FP/SIMD to EL2 */
    msr     cptr_el2, x0
    msr     hstr_el2, xzr
    mrs     x0, midr_el1
    msr     vpidr_el2, x0
    mrs     x0, mpidr_el1
    msr     vmpidr_el2, x0
    ldr     x0, =0x30d00800             /* SCTLR_EL1: RES1 bits, MMU off */
    msr     sctlr_el1, x0
    mov     x0, #0x3c5                  /* EL1h, DAIF masked */
    msr     spsr_el2, x0
    adr     x0, in_el1
    msr     elr_el2, x0
    eret

in_el1:
    msr     daifset, #0xf
    /* Enable FP/SIMD before any C runs: the compiler uses q registers for
       plain struct copies, and those trap while CPACR_EL1.FPEN is 0. */
    mov     x0, #(3 << 20)
    msr     cpacr_el1, x0
    isb

    ldr     x0, =vectors
    msr     vbar_el1, x0
    isb

    ldr     x0, =_stack_top
    mov     sp, x0

    ldr     x1, =__bss_start
    ldr     x2, =__bss_end
1:  cmp     x1, x2
    b.hs    2f
    stp     xzr, xzr, [x1], #16
    b       1b
2:
    mov     x29, xzr
    mov     x30, xzr
    mov     x0, x19                     /* kmain(boot_el) */
    bl      kmain

park:
    wfe
    b       park
