// Darwin system calls for the M1 fixtures: number in x16, `svc #0x80`,
// carry set on error with a positive errno in x0. Our own code.
#define SYS_exit   1
#define SYS_write  4
#define SYS_getpid 20

// write(1, label, label_len) through the Darwin gate
.macro say label, len
    mov x0, #1
    adr x1, \label
    mov x2, #\len
    mov x16, #SYS_write
    svc #0x80
.endm

.macro dexit code
    mov x0, #\code
    mov x16, #SYS_exit
    svc #0x80
.endm
