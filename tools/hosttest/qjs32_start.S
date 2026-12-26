/* Minimal i386 Linux process entry for the freestanding execution test. */
.section .text
.global _start
.type _start,@function
_start:
    xor %ebp, %ebp
    and $-16, %esp
    call main
    mov %eax, %ebx
    mov $1, %eax
    int $0x80
.size _start, .-_start
.section .note.GNU-stack,"",@progbits
