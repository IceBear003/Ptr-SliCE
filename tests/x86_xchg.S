.text
.global _start
_start:
    # REX.W plus REX.B selects the 64-bit exchange with R8.
    mov $1, %edi
    mov $17, %eax
    mov $42, %r8d
    .byte 0x49, 0x90
    cmp $42, %rax
    jne exit
    cmp $17, %r8
    jne exit

    # The 32-bit form also clears both upper halves.
    mov $2, %edi
    movabs $0x123400000011, %rax
    movabs $0x56780000002a, %r8
    .byte 0x41, 0x90
    cmp $42, %rax
    jne exit
    cmp $17, %r8
    jne exit

    # The unextended NOP and PAUSE preserve the value.
    mov $3, %edi
    .byte 0x90
    .byte 0xf3, 0x90
    cmp $42, %rax
    jne exit
    xor %edi, %edi
exit:
    mov $60, %eax
    syscall
.section .note.GNU-stack,"",@progbits
