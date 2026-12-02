// M1 fixture: a static Mach-O program (LC_UNIXTHREAD, no dyld) that only
// makes raw Darwin system calls. It checks its data segment (a word from
// the file and one from zero fill), getpid and write, then exits 0.
// Our own code.
#include "darwin.inc"
.text
// The strings first: their lengths are used as immediates below.
msg: .ascii "Hello from a Mach-O program\n"
.set msg_len, . - msg
bad: .ascii "mach-o hello: FAIL\n"
.set bad_len, . - bad
.p2align 2
.globl _start
_start:
    adrp x9, counter@PAGE
    add  x9, x9, counter@PAGEOFF
    ldr  w10, [x9]              // 41, from the file
    add  w10, w10, #1
    str  w10, [x9]              // the data segment is writable
    ldr  w10, [x9]
    cmp  w10, #42
    b.ne fail
    adrp x11, zeroed@PAGE
    add  x11, x11, zeroed@PAGEOFF
    ldr  x12, [x11]             // zero fill reads as 0
    cbnz x12, fail
    mov  x16, #SYS_getpid
    svc  #0x80
    b.cs fail
    cmp  x0, #0
    b.le fail
    say  msg, msg_len
    b.cs fail
    mov  x9, #msg_len
    cmp  x0, x9
    b.ne fail
    dexit 0
fail:
    say  bad, bad_len
    dexit 1

.data
.p2align 3
counter: .long 41
.zerofill __DATA, __bss, zeroed, 16, 3
