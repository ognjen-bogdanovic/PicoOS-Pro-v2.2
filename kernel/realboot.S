/* PicoOS BIOS second-stage handoff, linked at physical 0x10100.
 *
 * The 512-byte boot sector loads only the kernel proper below the VGA hole,
 * then comes here in real mode with CS=0x1000 and DS=ES=0.  This helper
 * reads the PAPP archive one sector at a time into 0x8000 and uses the
 * standard INT 15h/AH=87h block move to put it at 0x100000.  It then enters
 * protected mode and passes bootinfo to the normal 32-bit entry point.
 *
 * R(label) is an absolute linked physical address used with addr32.  The
 * few BIOS pointers that must be 16-bit get an explicit 0x1000 segment.
 */
    .code16
    .section .text.real
    .global real_boot

#define TEMP_SEG       0x0800       /* physical 0x8000, one-sector buffer */
#define ARCHIVE_PHYS   0x00100000
#define BOOTINFO_PHYS  0x00005000
#define PAPP_MAGIC     0x50504150
#define BOOTINFO_MAGIC 0x30434950
#define R(sym)         sym /* addr32: absolute physical address */

real_boot:
    /* AX=total sectors, BX=kernel sectors, ESI=next absolute LBA,
     * DL=boot drive, DH=LBA supported, CX=sectors/track, BP=heads. */
    pushw   %ax
    xorw    %ax, %ax
    movw    %ax, %ds
    movw    %ax, %es
    popw    %ax
    addr32 movw    %ax, R(total_sectors)
    addr32 movw    %bx, R(kernel_sectors)
    addr32 movl    %esi, R(cur_lba)
    addr32 movb    %dl, R(boot_drive)
    addr32 movb    %dh, R(lba_ok)
    addr32 movw    %cx, R(sectors_per_track)
    addr32 movw    %bp, R(num_heads)

    /* INT 15h/AH=88h is also needed on the ISO path, whose old loader used
     * 0x500 for the drive number.  The kernel expects extended-memory KB. */
    movb    $0x88, %ah
    int     $0x15
    jc      1f
    movw    %ax, %es:0x500
    jmp     2f
1:  movw    $0, %es:0x500
2:  pushw   %ax
    xorw    %ax, %ax
    movw    %ax, %ds
    movw    %ax, %es
    popw    %ax

    /* Start with an empty, valid bootinfo block. */
    xorl    %eax, %eax
    movw    $BOOTINFO_PHYS, %di
    movw    $12, %cx
    cld
    rep stosl
    movl    $BOOTINFO_MAGIC, %es:BOOTINFO_PHYS

    /* Prefer E820 over the legacy 16-bit AH=88 memory result.  The latter
     * cannot describe a 4 GiB machine.  A failed/empty E820 result leaves
     * heap_base/heap_size zero and mem_init() retains the old fallback. */
    call    detect_e820

    addr32 movw  R(total_sectors), %ax
    addr32 cmpw    R(kernel_sectors), %ax
    je      boot_now                 /* no archive */
    addr32 subw    R(kernel_sectors), %ax
    addr32 movw    %ax, R(archive_left)

    /* Do not point the kernel at nonexistent RAM.  Reserve 64 KB above the
     * archive for the heap; machines without it still get the small kernel
     * and its conventional-memory fallback, just no bundled programs. */
    movw    %ax, %dx
    incw    %dx
    shrw    $1, %dx                 /* sectors -> KB, rounded up */
    addw    $64, %dx
    cmpw    %es:0x500, %dx
    jbe     archive_memory_ok
    /* AH=88h is only a legacy fallback.  On a 4 GiB machine it may be zero
     * or clipped even though E820 found a valid region at 1 MiB.  Load the
     * archive only when that exact E820 region also leaves 64 KB of heap. */
    cmpl    $ARCHIVE_PHYS, %es:BOOTINFO_PHYS + 32
    jne     boot_now
    movzwl  %dx, %edx
    shll    $10, %edx
    cmpl    %edx, %es:BOOTINFO_PHYS + 36
    jb      boot_now
archive_memory_ok:

    movl    $ARCHIVE_PHYS, %eax
    addr32 movl    %eax, R(dest_base)
    call    set_destination

archive_loop:
    call    read_sector

    /* The first archive sector carries the exact (not sector-rounded) size. */
    addr32 cmpw    $0, R(archive_seen)
    jne     3f
    addr32 movw    $1, R(archive_seen)
    cmpl    $PAPP_MAGIC, %es:0x8000
    jne     boot_now                 /* corrupt archive: kernel still boots */
    movl    %es:0x8004, %eax
    cmpl    $16, %eax
    jb      boot_now
    cmpl    $12 * 1024 * 1024, %eax
    ja      boot_now
    addr32 movzwl  R(archive_left), %edx
    shll    $9, %edx
    cmpl    %edx, %eax
    ja      boot_now
    addr32 movl    %eax, R(archive_size)
3:

    /* Copy 512 bytes from conventional memory to the current 24-bit
     * extended-memory destination.  CX is a word count, not a byte count. */
    movw    $0x1000, %ax
    movw    %ax, %es
    movl    $move_gdt, %esi
    subl    $0x10000, %esi           /* ES=0x1000 supplies the high base */
    movw    $256, %cx
    movb    $0x87, %ah
    int     $0x15
    pushf
    pushw   %ax
    xorw    %ax, %ax
    movw    %ax, %ds                 /* firmware is allowed to clobber these */
    movw    %ax, %es
    popw    %ax
    popf
    jc      copy_error
    testb   %ah, %ah
    jnz     copy_error

    addr32 incl    R(cur_lba)
    addr32 movl    R(dest_base), %eax
    addl    $512, %eax
    addr32 movl    %eax, R(dest_base)
    call    set_destination
    addr32 decw    R(archive_left)
    jnz     archive_loop

    movl    $ARCHIVE_PHYS, %es:BOOTINFO_PHYS + 40
    addr32 movl    R(archive_size), %eax
    movl    %eax, %es:BOOTINFO_PHYS + 44

boot_now:
    /* Fast A20 gate; do not touch the reset bit. */
    inb     $0x92, %al
    testb   $2, %al
    jnz     4f
    orb     $2, %al
    andb    $0xFE, %al
    outb    %al, $0x92
4:
    cli
    addr32 lgdt    R(pm_gdt_desc)
    movl    %cr0, %eax
    orl     $1, %eax
    movl    %eax, %cr0
    ljmpl   $0x08, $protected_entry  /* 32-bit offset after setting PE */

copy_error:
    movl    $msg_copy_error, %esi
    call    print
copy_hang:
    hlt
    jmp     copy_hang

/* Write the 24-bit destination descriptor from dest_base. */
set_destination:
    addr32 movl    R(dest_base), %eax
    addr32 movw    %ax, R(move_gdt) + 26     /* descriptor 3: base bits 0..15 */
    shrl    $16, %eax
    addr32 movb    %al, R(move_gdt) + 28     /* base bits 16..23 */
    ret

/* Read cur_lba into physical 0x8000, with the same CHS fallback as stage 1. */
read_sector:
    addr32 movw    $5, R(retries)
rs_try:
    addr32 cmpb    $0, R(lba_ok)
    je      rs_chs
    addr32 movl    R(cur_lba), %eax
    addr32 movl    %eax, R(dap_lba)
    movl    $dap, %esi
    subl    $0x10000, %esi
    addr32 movb    R(boot_drive), %dl
    pushw   %ds
    movw    $0x1000, %ax
    movw    %ax, %ds                 /* DS:SI is the 16-bit BIOS DAP pointer */
    movb    $0x42, %ah
    int     $0x13
    popw    %ds                      /* does not change the status flags */
    jnc     rs_ok
    jmp     rs_retry

rs_chs:
    addr32 movl    R(cur_lba), %eax
    cmpl    $65535, %eax              /* CHS cannot address beyond this */
    ja      rs_retry
    xorw    %dx, %dx
    addr32 divw    R(sectors_per_track)
    movb    %dl, %cl
    incb    %cl
    xorw    %dx, %dx
    addr32 divw    R(num_heads)
    movb    %al, %ch
    movb    %ah, %al
    shlb    $6, %al
    orb     %al, %cl
    movb    %dl, %dh
    addr32 movb    R(boot_drive), %dl
    movw    $TEMP_SEG, %ax
    movw    %ax, %es
    xorw    %bx, %bx
    movw    $0x0201, %ax
    int     $0x13
    pushw   %ax
    xorw    %ax, %ax
    movw    %ax, %es
    popw    %ax
    jnc     rs_ok
rs_retry:
    xorw    %ax, %ax
    addr32 movb    R(boot_drive), %dl
    int     $0x13
    addr32 decw    R(retries)
    jnz     rs_try
    movl    $msg_disk_error, %esi
    call    print
    jmp     copy_hang
rs_ok:
    ret

/* Find the largest type-1 RAM region below the 32-bit kernel's safe
 * 0xF0000000 ceiling.  Only the first 20 bytes of each E820 descriptor are
 * needed, so firmware predating the ACPI 3 extended attributes also works.
 * All arithmetic that can wrap is checked before a region is accepted. */
detect_e820:
    addr32 movl    $0, R(e820_cont)
    addr32 movl    $0, R(e820_best_base)
    addr32 movl    $0, R(e820_best_size)
    addr32 movw    $0, R(e820_count)

e820_next:
    movw    $0x0600, %di             /* conventional-memory descriptor */
    addr32 movl    R(e820_cont), %ebx
    movl    $0x534D4150, %edx        /* 'SMAP' */
    movl    $0x0000E820, %eax
    movl    $20, %ecx
    int     $0x15
    /* Keep flat DS/ES even on firmware that clobbers segment registers. */
    pushf
    pushw   %ax
    xorw    %ax, %ax
    movw    %ax, %ds
    movw    %ax, %es
    popw    %ax
    popf
    jc      e820_finish
    cmpl    $0x534D4150, %eax
    jne     e820_finish
    addr32 movl    %ebx, R(e820_cont)
    addr32 incw    R(e820_count)
    cmpl    $20, %ecx
    jb      e820_continue
    cmpl    $24, %ecx
    jb      e820_type
    testl   $1, %es:0x0614           /* ACPI 3: bit 0 clear = ignore region */
    jz      e820_continue
e820_type:
    cmpl    $1, %es:0x0610           /* usable RAM only */
    jne     e820_continue
    cmpl    $0, %es:0x0604           /* regions starting above 4 GB */
    jne     e820_continue

    addr32 movl    %es:0x0600, %esi  /* base low */
    cmpl    $0, %es:0x060C           /* length >= 4 GB: cap the end */
    jne     e820_cap_end
    addr32 movl    %es:0x0608, %ecx
    movl    %esi, %eax
    addl    %ecx, %eax
    jc      e820_cap_end
    cmpl    $0xF0000000, %eax
    jbe     e820_have_end
e820_cap_end:
    movl    $0xF0000000, %eax
e820_have_end:
    cmpl    $0x00100000, %esi        /* kernel/legacy area stays excluded */
    jae     e820_have_start
    movl    $0x00100000, %esi
e820_have_start:
    cmpl    %esi, %eax
    jbe     e820_continue
    subl    %esi, %eax               /* clipped region size */
    addr32 cmpl    R(e820_best_size), %eax
    jbe     e820_continue
    addr32 movl    %eax, R(e820_best_size)
    addr32 movl    %esi, R(e820_best_base)

e820_continue:
    addr32 movl    R(e820_cont), %ebx
    testl   %ebx, %ebx
    jz      e820_finish
    addr32 cmpw    $64, R(e820_count) /* broken firmware cannot loop forever */
    jb      e820_next

e820_finish:
    addr32 movl    R(e820_best_size), %eax
    cmpl    $65536, %eax
    jb      e820_ret
    movl    %eax, %es:BOOTINFO_PHYS + 36
    addr32 movl    R(e820_best_base), %eax
    movl    %eax, %es:BOOTINFO_PHYS + 32
e820_ret:
    ret

print:
    pushw   %ax
    pushw   %bx
print_loop:
    addr32 lodsb                       /* flat DS=0, full physical ESI */
    testb   %al, %al
    jz      print_done
    movb    $0x0E, %ah
    movw    $0x0007, %bx
    pushl   %esi
    int     $0x10
    popl    %esi
    jmp     print_loop
print_done:
    popw    %bx
    popw    %ax
    ret

    .code32
protected_entry:
    movw    $0x10, %ax
    movw    %ax, %ds
    movw    %ax, %es
    movw    %ax, %fs
    movw    %ax, %gs
    movw    %ax, %ss
    movl    $0x0000F000, %esp
    movl    $BOOTINFO_MAGIC, %eax
    movl    $BOOTINFO_PHYS, %ebx
    ljmp    $0x08, $0x00010000

    .code16
    .align 8
/* INT 15h block-move table: null, dummy, source, destination, code, stack. */
move_gdt:
    .quad   0, 0
    .word   0xFFFF, 0x8000
    .byte   0x00, 0x93, 0x00, 0x00   /* source: physical 0x8000 */
    .word   0xFFFF, 0x0000
    .byte   0x10, 0x93, 0x00, 0x00   /* destination, updated per sector */
    .quad   0, 0

pm_gdt:
    .quad   0
    .quad   0x00CF9A000000FFFF
    .quad   0x00CF92000000FFFF
pm_gdt_end:
pm_gdt_desc:
    .word   pm_gdt_end - pm_gdt - 1
    .long   pm_gdt

dap:
    .byte   0x10, 0
    .word   1
    .word   0, TEMP_SEG
dap_lba:
    .long   0, 0

total_sectors:     .word 0
kernel_sectors:    .word 0
archive_left:      .word 0
archive_seen:      .word 0
sectors_per_track: .word 18
num_heads:         .word 2
retries:           .word 0
cur_lba:           .long 0
archive_size:      .long 0
dest_base:         .long ARCHIVE_PHYS
e820_cont:         .long 0
e820_best_base:    .long 0
e820_best_size:    .long 0
e820_count:        .word 0
boot_drive:        .byte 0
lba_ok:            .byte 0
msg_disk_error:    .asciz "archive disk err\r\n"
msg_copy_error:    .asciz "archive memory err\r\n"
