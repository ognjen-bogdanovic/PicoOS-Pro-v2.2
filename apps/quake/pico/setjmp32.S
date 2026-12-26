/* Minimal i386 setjmp/longjmp for the freestanding decoder runtime. */
.section .text
.global setjmp
.type setjmp,@function
setjmp:
    mov 4(%esp), %eax
    mov %ebx, 0(%eax)
    mov %esi, 4(%eax)
    mov %edi, 8(%eax)
    mov %ebp, 12(%eax)
    lea 4(%esp), %ecx
    mov %ecx, 16(%eax)
    mov (%esp), %ecx
    mov %ecx, 20(%eax)
    xor %eax, %eax
    ret
.size setjmp, .-setjmp

.global longjmp
.type longjmp,@function
longjmp:
    mov 8(%esp), %edx
    mov 4(%esp), %eax
    mov 20(%eax), %ecx
    mov 16(%eax), %esp
    push %ecx
    mov 0(%eax), %ebx
    mov 4(%eax), %esi
    mov 8(%eax), %edi
    mov 12(%eax), %ebp
    mov %edx, %eax
    test %eax, %eax
    jnz 1f
    mov $1, %eax
1:  ret
.size longjmp, .-longjmp
.section .note.GNU-stack,"",@progbits
