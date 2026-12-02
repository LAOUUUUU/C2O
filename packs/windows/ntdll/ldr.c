/* ntdll's loader, version 0 (W1). The NT personality maps the program and
 * this DLL, binds the program's ntdll imports, builds the PEB, the first TEB
 * (x18) and the stack, and starts here with x0 = PEB. We set up the
 * program's thread-local storage, run its TLS callbacks and call its entry
 * point. Written from Microsoft's "PE Format" page (the .tls section, TLS
 * callbacks) and our own probe of how clang reaches TLS through TEB+0x58.
 * Our own code. */
#include <stdint.h>
#include "nt_layout.h"
#include "ntcall.h"
#include "pe.h"

long NtTerminateProcess(uint64_t process, long status);

#define DLL_PROCESS_ATTACH 1
#define STATUS_TLS_TOO_BIG 0xC0000017u   /* STATUS_NO_MEMORY ([MS-ERREF]) */

/* The main thread's TLS: one module (the program) in W1, so a one-entry
 * array and a fixed block. Bigger templates need the heap (W3). */
#define TLS_BLOCK_MAX 16384
static uint64_t tls_array[1];
static uint8_t tls_block[TLS_BLOCK_MAX] __attribute__((aligned(16)));
/* Kept off the stack: a pe_image is about 3.6 KiB. */
static struct pe_image exe;

static struct nt_teb *teb(void) {
    struct nt_teb *t;
    __asm__("mov %0, x18" : "=r"(t));
    return t;
}

static void copy(uint8_t *d, const uint8_t *s, uint64_t n) { while (n--) *d++ = *s++; }
static void fill0(uint8_t *d, uint64_t n) { while (n--) *d++ = 0; }

typedef void (*tls_callback)(void *module, unsigned long reason, void *reserved);
/* The program's entry gets the PEB, as Windows' entry points do. */
typedef int (*exe_entry)(struct nt_peb *peb);

__attribute__((noreturn)) static void die(uint32_t status) {
    NtTerminateProcess(NT_CURRENT_PROCESS, (long)(int32_t)status);
    for (;;) {}
}

/* The program's TLS: copy the template, zero the rest, give it index 0. */
static void setup_tls(uint8_t *base, size_t size) {
    struct pe_tls t;
    int r = pe_tls(base, size, &exe, (uint64_t)(uintptr_t)base, &t);
    if (r == PE_END) return;
    if (r) die(NT_STATUS_INVALID_PARAMETER);
    uint64_t init = t.end_rva - t.start_rva;
    if (init + t.zero_fill > TLS_BLOCK_MAX) die(STATUS_TLS_TOO_BIG);
    copy(tls_block, base + t.start_rva, init);
    fill0(tls_block + init, t.zero_fill);
    tls_array[0] = (uint64_t)(uintptr_t)tls_block;
    *(uint32_t *)(base + t.index_rva) = 0;
    teb()->thread_local_storage = (uint64_t)(uintptr_t)tls_array;
    uint32_t cb;
    for (unsigned i = 0; (r = pe_tls_callback(base, size, &exe, (uint64_t)(uintptr_t)base, &t, i, &cb)) == PE_OK; i++)
        ((tls_callback)(void *)(base + cb))(base, DLL_PROCESS_ATTACH, 0);
    if (r != PE_END) die(NT_STATUS_INVALID_PARAMETER);
}

/* Reached through a pointer in writable data, so ntdll always has a base
 * relocation: when the kernel moves ntdll, starting a program at all proves
 * the relocation was applied (the W1 boot cases move it). */
static void (*volatile tls_step)(uint8_t *base, size_t size) = setup_tls;

__attribute__((noreturn)) void C2oLdrStart(struct nt_peb *peb) {
    uint64_t sp;
    __asm__("mov %0, sp" : "=r"(sp));
    if (sp & 15) die(NT_STATUS_INVALID_PARAMETER);       /* the ABI's 16-byte stack */
    uint8_t *base = (uint8_t *)(uintptr_t)peb->image_base_address;
    /* The headers are mapped (the kernel refuses SizeOfHeaders over a page). */
    if (pe_parse_view(base, PE_PAGE, &exe) != PE_OK || !exe.entry_rva) die(NT_STATUS_INVALID_PARAMETER);
    tls_step(base, exe.size_of_image);
    int status = ((exe_entry)(void *)(base + exe.entry_rva))(peb);
    die((uint32_t)status);
}
