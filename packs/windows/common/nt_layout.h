/* The NT structures user code reads directly, at the offsets 64-bit Windows
 * uses, shared by the Windows pack's kernel module (which builds them at
 * exec) and our ntdll (which reads them). Only the fields our code or
 * compiled programs touch are named; the rest is padding.
 *
 * Sources: Microsoft's winternl.h reference pages on learn.microsoft.com
 * (PEB: BeingDebugged, Ldr, ProcessParameters, SessionId;
 * RTL_USER_PROCESS_PARAMETERS: ImagePathName, CommandLine; UNICODE_STRING),
 * the ARM64 ABI page (x18 = TEB in user mode), our own codegen probe (clang
 * reads TEB+0x58 for __declspec(thread)), and, marked [community], Geoff
 * Chappell's x64 TEB/PEB pages: facts only, each checked by a test or a
 * static assert below. See research/windows-track/EXTERNAL-nt-syscall-teb.md.
 * Our own code. */
#ifndef C2O_NT_LAYOUT_H
#define C2O_NT_LAYOUT_H
#include <stddef.h>
#include <stdint.h>

/* UNICODE_STRING: Length and MaximumLength in bytes (no terminator counted). */
struct nt_unicode_string {
    uint16_t length, maximum_length;
    uint32_t pad;
    uint64_t buffer;                  /* user address of UTF-16 */
};

/* NT_TIB, the start of the TEB. */
struct nt_tib {
    uint64_t exception_list;          /* 0x00 (unused on ARM64) */
    uint64_t stack_base;              /* 0x08: highest address + 1 [community] */
    uint64_t stack_limit;             /* 0x10: lowest committed address [community] */
    uint64_t subsystem_tib;           /* 0x18 */
    uint64_t fiber_data;              /* 0x20 */
    uint64_t arbitrary_user_pointer;  /* 0x28 */
    uint64_t self;                    /* 0x30: the TEB's own address [community] */
};

/* The TEB: one per thread, x18 points at it. 0x1838 bytes on x64 [community];
 * we give it two pages. */
struct nt_teb {
    struct nt_tib tib;                /* 0x00 */
    uint64_t environment_pointer;     /* 0x38 */
    uint64_t client_id_process;       /* 0x40: ClientId.UniqueProcess [community] */
    uint64_t client_id_thread;        /* 0x48: ClientId.UniqueThread [community] */
    uint64_t active_rpc_handle;       /* 0x50 */
    uint64_t thread_local_storage;    /* 0x58: array of per-module TLS blocks (codegen probe) */
    uint64_t peb;                     /* 0x60: ProcessEnvironmentBlock [community] */
    uint32_t last_error;              /* 0x68: LastErrorValue [community] */
    uint8_t rest[0x2000 - 0x6c];
};
#define NT_TEB_SIZE 0x2000

/* RTL_USER_PROCESS_PARAMETERS: the fields before ImagePathName are ours
 * (Microsoft documents them as reserved); the standard handles sit where
 * x64 Windows has them [community]. */
struct nt_process_parameters {
    uint32_t maximum_length, length;  /* 0x00 */
    uint32_t flags, debug_flags;      /* 0x08 */
    uint64_t console_handle;          /* 0x10 */
    uint32_t console_flags, pad0;     /* 0x18 */
    uint64_t standard_input;          /* 0x20 [community] */
    uint64_t standard_output;         /* 0x28 [community] */
    uint64_t standard_error;          /* 0x30 [community] */
    uint8_t reserved[0x60 - 0x38];
    struct nt_unicode_string image_path_name;   /* 0x60 (winternl.h) */
    struct nt_unicode_string command_line;      /* 0x70 (winternl.h) */
    uint64_t environment;             /* 0x80 [community] */
};

/* The PEB: one per process. */
struct nt_peb {
    uint8_t inherited_address_space;  /* 0x00 */
    uint8_t read_image_file_exec_options;
    uint8_t being_debugged;           /* 0x02 (winternl.h) */
    uint8_t bit_field;
    uint32_t pad0;
    uint64_t mutant;                  /* 0x08 */
    uint64_t image_base_address;      /* 0x10 [community] */
    uint64_t ldr;                     /* 0x18 (winternl.h) */
    uint64_t process_parameters;      /* 0x20 (winternl.h) */
    uint64_t subsystem_data;          /* 0x28 */
    uint64_t process_heap;            /* 0x30 [community] */
    uint8_t rest[0x1000 - 0x38];
};
#define NT_PEB_SIZE 0x1000

/* The console's standard handles in W1: small multiples of 4, as Windows
 * handles are, standing for the process's C2O descriptors 0-2. */
#define NT_HANDLE_STDIN  0x10
#define NT_HANDLE_STDOUT 0x14
#define NT_HANDLE_STDERR 0x18
#define NT_CURRENT_PROCESS ((uint64_t)-1)

#define NT_ASSERT(c, m) _Static_assert(c, m)
NT_ASSERT(offsetof(struct nt_teb, tib.stack_base) == 0x08, "TEB StackBase");
NT_ASSERT(offsetof(struct nt_teb, tib.stack_limit) == 0x10, "TEB StackLimit");
NT_ASSERT(offsetof(struct nt_teb, tib.self) == 0x30, "TEB Self");
NT_ASSERT(offsetof(struct nt_teb, client_id_process) == 0x40, "TEB ClientId");
NT_ASSERT(offsetof(struct nt_teb, thread_local_storage) == 0x58, "TEB ThreadLocalStoragePointer");
NT_ASSERT(offsetof(struct nt_teb, peb) == 0x60, "TEB ProcessEnvironmentBlock");
NT_ASSERT(offsetof(struct nt_teb, last_error) == 0x68, "TEB LastErrorValue");
NT_ASSERT(sizeof(struct nt_teb) == NT_TEB_SIZE, "TEB size");
NT_ASSERT(offsetof(struct nt_peb, being_debugged) == 0x02, "PEB BeingDebugged");
NT_ASSERT(offsetof(struct nt_peb, image_base_address) == 0x10, "PEB ImageBaseAddress");
NT_ASSERT(offsetof(struct nt_peb, ldr) == 0x18, "PEB Ldr");
NT_ASSERT(offsetof(struct nt_peb, process_parameters) == 0x20, "PEB ProcessParameters");
NT_ASSERT(offsetof(struct nt_peb, process_heap) == 0x30, "PEB ProcessHeap");
NT_ASSERT(sizeof(struct nt_peb) == NT_PEB_SIZE, "PEB size");
NT_ASSERT(offsetof(struct nt_process_parameters, standard_output) == 0x28, "StandardOutput");
NT_ASSERT(offsetof(struct nt_process_parameters, image_path_name) == 0x60, "ImagePathName");
NT_ASSERT(offsetof(struct nt_process_parameters, command_line) == 0x70, "CommandLine");
NT_ASSERT(sizeof(struct nt_unicode_string) == 16, "UNICODE_STRING");
#endif
