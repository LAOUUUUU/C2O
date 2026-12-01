/* The private call table between our ntdll and the Windows pack's kernel
 * module (the NT personality). Programs never see these numbers: they call
 * ntdll's exports, and ntdll and the module ship in the same pack, so the
 * numbers may change with any pack version (NT_ABI_VERSION says which).
 *
 * Gate: `svc #0x4E`, call number in x8, arguments in x0-x7 and then on the
 * caller's stack ([sp], [sp+8], ...), NTSTATUS back in x0. The module
 * refuses an SVC that doesn't come from ntdll's text (decision 014).
 * NTSTATUS values are from [MS-ERREF] 2.3.1. Our own code. */
#ifndef C2O_NTCALL_H
#define C2O_NTCALL_H

#define NT_SVC_GATE 0x4E
#define NT_ABI_VERSION 1

/* Call numbers (#defines: ntdll's assembly stubs include this file). */
#define NTC_ABI_VERSION 0        /* () -> NT_ABI_VERSION */
#define NTC_TERMINATE_PROCESS 1  /* (handle, status): never returns for the current process */
#define NTC_WRITE_FILE 2         /* (handle, event, apc, apc_ctx, iosb, buffer, length, offset, key) */
#define NTC_CLOSE 3              /* (handle) */
#define NTC_COUNT 4

/* NTSTATUS ([MS-ERREF] 2.3.1). */
#define NT_STATUS_SUCCESS               0x00000000u
#define NT_STATUS_UNSUCCESSFUL          0xC0000001u
#define NT_STATUS_INVALID_HANDLE        0xC0000008u
#define NT_STATUS_INVALID_PARAMETER     0xC000000Du
#define NT_STATUS_ACCESS_VIOLATION      0xC0000005u
#define NT_STATUS_NOT_IMPLEMENTED       0xC0000002u
#define NT_STATUS_INVALID_SYSTEM_SERVICE 0xC000001Cu
#endif
