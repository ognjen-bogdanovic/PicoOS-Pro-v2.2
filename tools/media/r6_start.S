/* i386 Linux entry for the round 6 host test: main(argc, argv). */
.section .text
.global _start
_start:
    xor %ebp, %ebp
    mov (%esp), %eax
    lea 4(%esp), %ecx
    and $-16, %esp
    sub $8, %esp
    push %ecx
    push %eax
    call main
    mov %eax, %ebx
    mov $1, %eax
    int $0x80
.section .note.GNU-stack,"",@progbits
