/* c2o-crt0's TLS directory, for programs and DLLs: _tls_used (the linker
 * points data directory 9 at it), the .tls and .CRT$XL* brackets and
 * _tls_index. Linked in whenever an image has __declspec(thread) data or a
 * TLS callback. Our own code, written from Microsoft's "PE Format" page
 * (the .tls section and TLS directory). */
#include <stdint.h>

typedef void (__stdcall *tls_callback)(void *module, unsigned long reason, void *reserved);

/* The TLS template: the linker gathers .tls$* sections in name order, so
 * these two bracket every __declspec(thread) variable (in .tls$). */
__attribute__((section(".tls"))) char _tls_start = 0;
__attribute__((section(".tls$ZZZ"))) char _tls_end = 0;

/* The callback array: .CRT$XLA < .CRT$XLB (callbacks) < .CRT$XLZ. */
__attribute__((section(".CRT$XLA"))) const tls_callback __xl_a = 0;
__attribute__((section(".CRT$XLZ"))) const tls_callback __xl_z = 0;

/* The loader writes the module's TLS index here. */
uint32_t _tls_index;

/* IMAGE_TLS_DIRECTORY64. Its four addresses are VAs, so they get base
 * relocations. Characteristics 0: the alignment isn't stated (our loader
 * gives every block a page boundary). */
struct tls_directory {
    uint64_t start, end, index, callbacks;
    uint32_t zero_fill, characteristics;
};
const struct tls_directory _tls_used = {
    (uint64_t)&_tls_start, (uint64_t)&_tls_end, (uint64_t)&_tls_index, (uint64_t)(&__xl_a + 1), 0, 0,
};
