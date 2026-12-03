// M1 fixture: an x86-64 static Mach-O (exit(0) through the Intel Darwin
// call convention). C2O refuses it: it needs an x86-64 translator. Also
// the Intel slice of the fat fixtures. Our own code.
.text
.globl _start
_start:
    movl $0x2000001, %eax
    xorl %edi, %edi
    syscall
