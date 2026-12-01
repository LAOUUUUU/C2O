/* c2o-crt0: the startup object for our ARM64 Windows test programs, linked
 * with /nodefaultlib (no Microsoft libraries). It supplies what a CRT
 * normally does and the linker expects: the TLS directory (_tls_used) and
 * its .CRT$XL* callback brackets, _tls_index, and mainCRTStartup.
 * Our own code, written from Microsoft's "PE Format" page (the .tls section
 * and TLS directory) and our own probes of lld-link's output
 * (research/windows-track/EXTERNAL-toolchain-probe.md). */
#include <stdint.h>

typedef void (__stdcall *tls_callback)(void *module, unsigned long reason, void *reserved);

/* The TLS template: the linker gathers .tls$* sections in name order, so
 * these two bracket every __declspec(thread) variable (in .tls$). */
__attribute__((section(".tls"))) char _tls_start = 0;
__attribute__((section(".tls$ZZZ"))) char _tls_end = 0;

/* The callback array: .CRT$XLA < .CRT$XLB (programs' callbacks) < .CRT$XLZ. */
__attribute__((section(".CRT$XLA"))) const tls_callback __xl_a = 0;
__attribute__((section(".CRT$XLZ"))) const tls_callback __xl_z = 0;

/* The loader writes the module's TLS index here. */
uint32_t _tls_index;

/* IMAGE_TLS_DIRECTORY64; the linker points data directory 9 at _tls_used.
 * Its four addresses are VAs, so they get base relocations. */
struct tls_directory {
    uint64_t start, end, index, callbacks;
    uint32_t zero_fill, characteristics;
};
const struct tls_directory _tls_used = {
    (uint64_t)&_tls_start, (uint64_t)&_tls_end, (uint64_t)&_tls_index, (uint64_t)(&__xl_a + 1), 0, 0,
};

/* From ntdll (tools/win/def/ntdll.def): end the process. */
__declspec(dllimport) long __stdcall NtTerminateProcess(void *process, long status);

int main(void);

void mainCRTStartup(void) {
    long status = main();
    NtTerminateProcess((void *)-1, status);   /* -1: the current process */
    for (;;) {}
}
