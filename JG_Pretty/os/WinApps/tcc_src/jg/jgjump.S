/* setjmp and longjmp; see jgcrt.c. tcc keeps nothing in xmm6-xmm15 over a call, so those are not saved */
.text
.globl _setjmp
.globl setjmp
_setjmp:
setjmp:
    movq %rbx, 0x08(%rcx)
    leaq 0x08(%rsp), %rax
    movq %rax, 0x10(%rcx)
    movq %rbp, 0x18(%rcx)
    movq %rsi, 0x20(%rcx)
    movq %rdi, 0x28(%rcx)
    movq %r12, 0x30(%rcx)
    movq %r13, 0x38(%rcx)
    movq %r14, 0x40(%rcx)
    movq %r15, 0x48(%rcx)
    movq (%rsp), %rax
    movq %rax, 0x50(%rcx)
    xorl %eax, %eax
    ret
.globl longjmp
longjmp:
    movl %edx, %eax
    testl %eax, %eax
    jnz 1f
    incl %eax
1:
    movq 0x08(%rcx), %rbx
    movq 0x18(%rcx), %rbp
    movq 0x20(%rcx), %rsi
    movq 0x28(%rcx), %rdi
    movq 0x30(%rcx), %r12
    movq 0x38(%rcx), %r13
    movq 0x40(%rcx), %r14
    movq 0x48(%rcx), %r15
    movq 0x50(%rcx), %rdx
    movq 0x10(%rcx), %rsp
    jmp *%rdx
