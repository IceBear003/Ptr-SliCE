.section .text
.global _start
.type _start, @function
_start:
    xor %ebp, %ebp
    andq $-16, %rsp
    call benchmark_main
    mov %eax, %edi
    mov $60, %eax
    syscall
    ud2
.size _start, .-_start
.section .note.GNU-stack,"",@progbits
