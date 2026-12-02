/* Shared helpers for the W2 test programs and DLLs: one-line messages
 * (one NtWriteFile each, so lines never interleave), DllMain logging, and
 * the ntdll loader and memory calls. Our own code. */
#ifndef C2O_W2LIB_H
#define C2O_W2LIB_H
#include <stdint.h>
#include "nt_layout.h"

__declspec(dllimport) long NtWriteFile(uint64_t file, uint64_t event, uint64_t apc, uint64_t apc_context,
                                       void *iosb, const void *buffer, uint32_t length, void *offset, void *key);
__declspec(dllimport) long NtTerminateProcess(uint64_t process, long status);
__declspec(dllimport) long LdrLoadDll(const uint16_t *path_or_flags, uint32_t *chars, const struct nt_unicode_string *name,
                                      uint64_t *handle);
__declspec(dllimport) long LdrUnloadDll(uint64_t handle);
__declspec(dllimport) long LdrGetDllHandle(const uint16_t *path, uint32_t *chars, const struct nt_unicode_string *name,
                                           uint64_t *handle);
__declspec(dllimport) long LdrGetProcedureAddress(uint64_t handle, const struct nt_unicode_string *name,
                                                  uint32_t ordinal, uint64_t *address);
__declspec(dllimport) long LdrAddDllDirectory(const struct nt_unicode_string *dir, uint64_t *cookie);
__declspec(dllimport) long LdrRemoveDllDirectory(uint64_t cookie);
__declspec(dllimport) long LdrSetDefaultDllDirectories(uint32_t flags);
__declspec(dllimport) long NtAllocateVirtualMemory(uint64_t process, uint64_t *base, uint64_t zero_bits, uint64_t *size,
                                                   uint32_t type, uint32_t protect);
__declspec(dllimport) long NtFreeVirtualMemory(uint64_t process, uint64_t *base, uint64_t *size, uint32_t type);
__declspec(dllimport) long NtProtectVirtualMemory(uint64_t process, uint64_t *base, uint64_t *size, uint32_t newprot,
                                                  uint32_t *oldprot);
__declspec(dllimport) long NtQueryVirtualMemory(uint64_t process, uint64_t base, uint32_t cls, void *buffer,
                                                uint64_t length, uint64_t *returned);

#define W2_SELF ((uint64_t)-1)

static inline struct nt_teb *w2_teb(void) {
    struct nt_teb *t;
    __asm__ volatile("mov %0, x18" : "=r"(t));
    return t;
}
static inline struct nt_peb *w2_peb(void) { return (struct nt_peb *)(uintptr_t)w2_teb()->peb; }

/* A line from up to four pieces and two numbers (hex when big). */
struct w2_line { char b[200]; uint32_t n; };
static inline void w2_add(struct w2_line *l, const char *s) {
    while (s && *s && l->n < sizeof l->b - 1) l->b[l->n++] = *s++;
}
static inline void w2_num(struct w2_line *l, uint64_t v) {
    char t[20];
    int k = 0;
    if (v > 0xffff) {
        w2_add(l, "0x");
        do t[k++] = "0123456789ABCDEF"[v & 15]; while ((v >>= 4) && k < 16);
    } else {
        do t[k++] = (char)('0' + v % 10); while ((v /= 10) && k < 19);
    }
    while (k && l->n < sizeof l->b - 1) l->b[l->n++] = t[--k];
}
static inline void w2_emit(struct w2_line *l) {
    struct nt_process_parameters *pp = (struct nt_process_parameters *)(uintptr_t)w2_peb()->process_parameters;
    uint64_t io[2];
    l->b[l->n++] = '\n';
    NtWriteFile(pp->standard_output, 0, 0, 0, io, l->b, l->n, 0, 0);
}
static inline void w2_say(const char *a, const char *b, const char *c) {
    struct w2_line l = { .n = 0 };
    w2_add(&l, a); w2_add(&l, b); w2_add(&l, c);
    w2_emit(&l);
}

/* DllMain's reasons, logged: attach static/dynamic, detach exit/free. */
static inline void w2_dllmain(const char *name, unsigned long reason, void *reserved) {
    const char *what = reason == 1 ? (reserved ? " attach static" : " attach dynamic")
                     : reason == 0 ? (reserved ? " detach exit" : " detach free") : " other";
    w2_say("win: dll ", name, what);
}
#define W2_DLLMAIN(NAME)                                                              \
    int __stdcall DllMainCRTStartup(void *module, unsigned long reason, void *reserved) { \
        (void)module;                                                                  \
        w2_dllmain(NAME, reason, reserved);                                            \
        return 1;                                                                      \
    }

/* UNICODE_STRING / ANSI_STRING for the Ldr calls, from ASCII. */
struct w2_str { struct nt_unicode_string u; uint16_t w[128]; };
static inline const struct nt_unicode_string *w2_ustr(struct w2_str *s, const char *a) {
    uint16_t n = 0;
    while (a[n] && n < 127) { s->w[n] = (uint16_t)(unsigned char)a[n]; n++; }
    s->w[n] = 0;
    s->u.length = (uint16_t)(2 * n);
    s->u.maximum_length = (uint16_t)(2 * n + 2);
    s->u.buffer = (uint64_t)(uintptr_t)s->w;
    return &s->u;
}
static inline const struct nt_unicode_string *w2_astr(struct nt_unicode_string *s, const char *a) {
    uint16_t n = 0;
    while (a[n]) n++;
    s->length = n;
    s->maximum_length = (uint16_t)(n + 1);
    s->buffer = (uint64_t)(uintptr_t)a;
    return s;
}
static inline long w2_load(const char *name, uint32_t flags, uint64_t *h) {
    struct w2_str s;
    return LdrLoadDll((const uint16_t *)(uintptr_t)flags, 0, w2_ustr(&s, name), h);
}
static inline long w2_handle(const char *name, uint64_t *h) {
    struct w2_str s;
    return LdrGetDllHandle(0, 0, w2_ustr(&s, name), h);
}
static inline long w2_proc(uint64_t h, const char *name, uint32_t ordinal, uint64_t *va) {
    struct nt_unicode_string a;
    return LdrGetProcedureAddress(h, name ? w2_astr(&a, name) : 0, ordinal, va);
}
#endif
