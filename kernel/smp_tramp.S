/* Start-up code for the other processor cores (application processors).
 *
 * The bootstrap core copies smp_tramp_start..smp_tramp_end to physical
 * 0x7000 and sends each other core INIT + STARTUP IPIs with vector 0x07.
 * A core wakes in 16-bit real mode at 0x0700:0000, switches to 32-bit
 * protected mode with a small flat GDT, takes over the kernel's CR0/CR3/CR4
 * (so under UEFI it uses the same PAE page tables as the bootstrap core),
 * loads the kernel GDT and IDT and jumps into smp_ap_entry(index) on its
 * own stack.  The data block at the end is filled in by kernel/smp.c.
 * Written for PicoOS from the Intel SDM (vol. 3, 8.4 MP initialisation). */

#define TRAMP 0x7000
#define OFF(x) ((x) - smp_tramp_start)

    .text
    .code16
    .globl smp_tramp_start
smp_tramp_start:
    cli
    cld
    movw    %cs, %ax
    movw    %ax, %ds
    lgdtl   OFF(t_gdtp)
    movl    %cr0, %eax
    orl     $1, %eax
    movl    %eax, %cr0
    ljmpl   $0x08, $(TRAMP + OFF(pm32))

    .code32
pm32:
    movw    $0x10, %ax
    movw    %ax, %ds
    movw    %ax, %es
    movw    %ax, %ss
    movw    %ax, %fs
    movw    %ax, %gs
    movl    $TRAMP, %ebx

    /* the same control registers as the bootstrap core: CR4 first (PAE),
     * then the page tables, then CR0 (PE, and PG when paging is on) */
    movl    OFF(smp_t_cr4)(%ebx), %eax
    movl    %eax, %cr4
    movl    OFF(smp_t_cr3)(%ebx), %eax
    movl    %eax, %cr3
    movl    OFF(smp_t_cr0)(%ebx), %eax
    movl    %eax, %cr0
    jmp     1f
1:
    lgdtl   OFF(smp_t_kgdt)(%ebx)
    lidtl   OFF(smp_t_kidt)(%ebx)
    ljmpl   $0x08, $(TRAMP + OFF(pm32k))
pm32k:
    movw    $0x10, %ax
    movw    %ax, %ds
    movw    %ax, %es
    movw    %ax, %ss
    movw    %ax, %fs
    movw    %ax, %gs
    movl    OFF(smp_t_stack)(%ebx), %esp
    pushl   OFF(smp_t_index)(%ebx)
    pushl   $0                          /* no return address */
    movl    OFF(smp_t_entry)(%ebx), %eax
    jmp     *%eax

    .align 8
t_gdt:
    .quad   0
    .quad   0x00CF9A000000FFFF          /* 0x08: flat 32-bit code */
    .quad   0x00CF92000000FFFF          /* 0x10: flat data */
t_gdtp:
    .word   23
    .long   TRAMP + OFF(t_gdt)

    .align 4
    .globl smp_t_kgdt, smp_t_kidt, smp_t_cr0, smp_t_cr3, smp_t_cr4
    .globl smp_t_stack, smp_t_index, smp_t_entry
smp_t_kgdt:  .word 0
             .long 0
             .word 0
smp_t_kidt:  .word 0
             .long 0
             .word 0
smp_t_cr0:   .long 0
smp_t_cr3:   .long 0
smp_t_cr4:   .long 0
smp_t_stack: .long 0
smp_t_index: .long 0
smp_t_entry: .long 0
    .globl smp_tramp_end
smp_tramp_end:

/* Wake-up interrupt for idle helper cores: acknowledge and return.  The
 * core then sees the new job in its loop (kernel/smp.c). */
    .globl smp_wake_stub
smp_wake_stub:
    pushal
    cld
    call    apic_eoi_local
    popal
    iret

/* Spurious local-APIC interrupt on a helper core: no EOI, just return. */
    .globl smp_spur_stub
smp_spur_stub:
    iret

/* Safe MSR access: a #GP on the marked instruction is caught by
 * cpu_gp_fixup() (kernel/cpu.c), which skips it and inverts ECX; the
 * routines notice that and return -1 instead of crashing the machine. */
    .globl cpu_msr_rd, cpu_msr_rd_at
cpu_msr_rd:                     /* int cpu_msr_rd(u32 msr, u32 out[2]) */
    pushl   %ebx
    movl    8(%esp), %ecx
    xorl    %eax, %eax
    xorl    %edx, %edx
cpu_msr_rd_at:
    rdmsr
    movl    12(%esp), %ebx
    movl    %eax, (%ebx)
    movl    %edx, 4(%ebx)
    xorl    %eax, %eax
    cmpl    8(%esp), %ecx
    je      2f
    movl    $-1, %eax
2:  popl    %ebx
    ret

    .globl cpu_msr_wr, cpu_msr_wr_at
cpu_msr_wr:                     /* int cpu_msr_wr(u32 msr, u32 lo, u32 hi) */
    movl    4(%esp), %ecx
    movl    8(%esp), %eax
    movl    12(%esp), %edx
cpu_msr_wr_at:
    wrmsr
    xorl    %eax, %eax
    cmpl    4(%esp), %ecx
    je      3f
    movl    $-1, %eax
3:  ret
