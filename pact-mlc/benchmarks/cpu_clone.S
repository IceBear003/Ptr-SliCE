.section .text
.global start_worker
.type start_worker, @function
// SysV argument: top of preallocated child stack. Parent returns the clone
// result; child NEVER returns through a missing C return address on its stack.
start_worker:
    mov %rdi, %rsi
    mov $0x50f00, %edi
    xor %edx, %edx
    xor %r10d, %r10d
    xor %r8d, %r8d
    mov $56, %eax
    syscall
    test %rax, %rax
    jne .Lparent
    xor %ebp, %ebp
    andq $-16, %rsp
    call worker_main
    mov %eax, %edi
    mov $60, %eax
    syscall
    ud2
.Lparent:
    ret
.size start_worker, .-start_worker
.section .note.GNU-stack,"",@progbits
