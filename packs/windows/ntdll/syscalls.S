/* ntdll's system call stubs: the private call table in ntcall.h, behind the
 * NT gate (svc #0x4E, number in x8). Each stub is a leaf with no frame, so
 * arguments past x7 stay where the caller put them, at [sp], [sp+8], ...,
 * for the kernel to copy. NTSTATUS comes back in x0. Our own code. */
#include "ntcall.h"

.macro NTCALL name, num
    .text
    .globl \name
    .def \name
    .scl 2
    .type 32
    .endef
    .p2align 2
\name:
    mov     x8, #\num
    svc     #NT_SVC_GATE
    ret
.endm

NTCALL C2oAbiVersion, NTC_ABI_VERSION
NTCALL NtTerminateProcess, NTC_TERMINATE_PROCESS
NTCALL NtWriteFile, NTC_WRITE_FILE
NTCALL NtClose, NTC_CLOSE
