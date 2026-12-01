/* The user programs, embedded in the kernel image (read-only) until K6
 * brings a RAM disk. Built from user/ by the Makefile. */
.macro prog name
    .section .rodata.user, "a"
    .balign 16
    .globl uprog_\name\()_start
uprog_\name\()_start:
    .incbin "build/user/\name\().elf"
    .globl uprog_\name\()_end
uprog_\name\()_end:
.endm
prog hello
prog syscalls
prog gate
prog fault
prog badptr
prog fp
prog spin
prog tpers
prog hog
prog regs
