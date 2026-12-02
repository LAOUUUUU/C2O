/* Shared helpers for the W1 test programs: the TEB (x18), the PEB, and a
 * line printer that writes to the standard output handle from the process
 * parameters through our ntdll's NtWriteFile. Our own code. */
#ifndef C2O_W1LIB_H
#define C2O_W1LIB_H
#include <stdint.h>
#include "nt_layout.h"

__declspec(dllimport) long NtWriteFile(uint64_t file, uint64_t event, uint64_t apc, uint64_t apc_context,
                                       void *iosb, const void *buffer, uint32_t length, void *offset, void *key);
__declspec(dllimport) long NtTerminateProcess(uint64_t process, long status);

static inline struct nt_teb *w1_teb(void) {
    struct nt_teb *t;
    __asm__ volatile("mov %0, x18" : "=r"(t));
    return t;
}
static inline struct nt_peb *w1_peb(void) { return (struct nt_peb *)(uintptr_t)w1_teb()->peb; }

struct w1_iosb { uint64_t status, information; };

static inline long w1_write(const char *s, uint32_t n) {
    struct nt_process_parameters *pp = (struct nt_process_parameters *)(uintptr_t)w1_peb()->process_parameters;
    struct w1_iosb io = { 0xffffffff, 0 };
    long r = NtWriteFile(pp->standard_output, 0, 0, 0, &io, s, n, 0, 0);
    return r ? r : (io.status ? (long)io.status : (long)io.information);
}
static inline void w1_print(const char *s) {
    uint32_t n = 0;
    while (s[n]) n++;
    w1_write(s, n);
}
static inline void w1_hex(uint64_t v) {
    char b[19] = "0x";
    for (int i = 0; i < 16; i++) b[2 + i] = "0123456789abcdef"[(v >> (60 - 4 * i)) & 15];
    b[18] = 0;
    w1_print(b);
}
#endif
