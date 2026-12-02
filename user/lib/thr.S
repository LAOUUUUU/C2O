/* K9: the thread entry and the signal restorer for native programs. Our
 * own code. */
#include "c2o_abi.h"
#ifndef C2O_USER_SVC
#define C2O_USER_SVC C2O_SVC_IMM
#endif
.text
/* x0 = fn, x1 = arg: thread_exit(fn(arg)). */
.globl c2o_thread_entry
c2o_thread_entry:
    mov     x29, #0
    mov     x30, #0
    mov     x2, x0
    mov     x0, x1
    blr     x2
    mov     x8, #SYS_THREAD_EXIT
    svc     #C2O_USER_SVC
1:  b       1b

/* A handler returned here with sp back at its frame (struct c2o_sigframe:
 * the context is 32 bytes in): sigreturn. If that fails, end the thread's
 * process with exit code 99 (the frame was broken). */
.globl c2o_sigrestorer
c2o_sigrestorer:
    add     x0, sp, #32
    mov     x8, #SYS_SIGRETURN
    svc     #C2O_USER_SVC
    mov     x0, #99
    mov     x8, #SYS_EXIT
    svc     #C2O_USER_SVC
2:  b       2b
