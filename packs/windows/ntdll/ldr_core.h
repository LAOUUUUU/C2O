/* The pure part of our ntdll's loader (W2): DLL names, the API set table,
 * forwarders, export lookup and import binding. No system calls and no
 * allocation, so the host test runs it on images in ordinary memory and
 * fuzzes it under ASan (tests/host/test_ldr.c); ldr.c supplies the
 * process side (mapping, protections, records) through struct ldr_ops.
 *
 * Written from Microsoft's "PE Format" page (imports, exports,
 * forwarders), "Dynamic-link library search order", "Windows API sets" and
 * "API set loader operation", LoadLibraryW (".dll" appended to a name with
 * no extension; a trailing "." means none). See
 * research/windows-track/EXTERNAL-loader-dllmain.md,
 * research/windows-track/EXTERNAL-w2-loader-vm.md and
 * docs/decisions/020-dlls-and-the-ntdll-loader.md. Our own code. */
#ifndef C2O_LDR_CORE_H
#define C2O_LDR_CORE_H
#include <stddef.h>
#include <stdint.h>
#include "pe.h"

/* NTSTATUS the loader reports ([MS-ERREF] 2.3.1). */
#define LDR_SUCCESS                0x00000000u
#define LDR_INVALID_PARAMETER      0xC000000Du
#define LDR_NO_MEMORY              0xC0000017u
#define LDR_OBJECT_NAME_NOT_FOUND  0xC0000034u
#define LDR_PROCEDURE_NOT_FOUND    0xC000007Au
#define LDR_INVALID_IMAGE_FORMAT   0xC000007Bu
#define LDR_DLL_NOT_FOUND          0xC0000135u
#define LDR_ORDINAL_NOT_FOUND      0xC0000138u
#define LDR_ENTRYPOINT_NOT_FOUND   0xC0000139u
#define LDR_DLL_INIT_FAILED        0xC0000142u
#define LDR_NAME_TOO_LONG          0xC0000106u   /* STATUS_NAME_TOO_LONG */

#define LDR_NAME_MAX 256          /* a DLL name or path, NUL included (the VFS's path limit) */
#define LDR_FORWARD_MAX 16        /* forwarder hops before we call it a loop */
#define LDR_MAX_SLOTS 65536       /* import slots per module */

/* ---- names ---- */
/* ASCII case-insensitive equality (Windows module names compare without
 * case; we fold ASCII only until the case-insensitive VFS defines its
 * fold, KP6). */
int ldr_name_eq(const char *a, const char *b);
/* The part after the last '/' or '\\'. */
const char *ldr_basename(const char *path);
/* 1 if the name has a directory part. */
int ldr_has_dir(const char *name);
/* A DLL file name from what a program asked for: ".dll" appended when the
 * base name has no '.', one trailing '.' removed (it means "no extension");
 * lower = 1 folds ASCII to lower case. The result's length, or -1 (empty,
 * or too long for cap). */
int ldr_dll_name(const char *name, int lower, char *out, size_t cap);
/* UTF-16 (n units) to UTF-8 (a lone surrogate becomes U+FFFD): the length
 * written without the NUL, or -1 if it doesn't fit in cap with its NUL. */
int ldr_utf8(const uint16_t *s, size_t n, char *out, size_t cap);
/* UTF-8 to UTF-16 (bad sequences become U+FFFD): the units written, or
 * -1 if more than cap. */
int ldr_utf16(const char *s, size_t n, uint16_t *out, size_t cap);

/* ---- API sets ---- */
/* 1 if a (DLL) name names an API set contract ("api-" or "ext-", any case). */
int ldr_is_apiset(const char *name);
/* The DLL hosting a contract, or 0 (no host on this system: the import
 * fails with STATUS_DLL_NOT_FOUND). Our own matching rule (Microsoft
 * states none): case-insensitive, ".dll" ignored, and the last "-<n>"
 * (the minor version) ignored, so a program built against a later minor
 * version of a contract finds the same host. */
const char *ldr_apiset_host(const char *name);

/* ---- forwarders ---- */
/* "DLL.name" or "DLL.#ordinal" (split at the last '.'): dll gets the DLL's
 * file name (".dll" appended, as for any import), *sym the name (NULL for
 * an ordinal, then *ordinal). 0, or -1 if malformed. */
int ldr_forwarder(const char *fwd, char *dll, size_t cap, const char **sym, uint32_t *ordinal);

/* ---- exports and binding ---- */
/* A module's image as the core sees it: the view (its mapped bytes) and
 * its export table (has_exports = 0: none). */
struct ldr_view {
    const char *name;                  /* the module's name, for messages */
    const uint8_t *view;
    size_t size;                       /* SizeOfImage */
    uint64_t base;                     /* where it runs (slot values are base + rva) */
    int has_exports;
    struct pe_exports ex;
};
/* Fill v from a parsed image (pe) at view: 0, or -1 if its export
 * directory is damaged. */
int ldr_view_init(struct ldr_view *v, const char *name, const uint8_t *view, const struct pe_image *pe, uint64_t base);

struct ldr_mod;                        /* the loader's module record (opaque here) */
struct ldr_ops {
    void *ctx;
    /* The module for an imported or forwarded DLL name (as written in the
     * image), loading it if needed, as a dependency of from: 0 and a
     * status if it can't be had. */
    struct ldr_mod *(*get)(void *ctx, struct ldr_mod *from, const char *name, uint32_t *status);
    const struct ldr_view *(*view)(void *ctx, struct ldr_mod *m);
    /* Write an import slot (va in from's image): 0, or -1. */
    int (*write)(void *ctx, uint64_t va, uint64_t value);
};

/* What failed, for the loader's message: "dll!name" or "dll!#ordinal". */
struct ldr_what { char text[2 * LDR_NAME_MAX]; };

/* An exported symbol's address: by name (hint tried first) or, with name
 * NULL, by ordinal; forwarders are followed (each target DLL through get,
 * as a dependency of m), at most LDR_FORWARD_MAX hops. */
uint32_t ldr_resolve(const struct ldr_ops *o, struct ldr_mod *m, const char *name, uint16_t hint, uint32_t ordinal,
                     uint64_t *va, struct ldr_what *what);

/* Bind a module's imports (not its delay-loads): every DLL through get
 * (as dependencies of m), every slot resolved and written. view/pe are m's
 * mapped image. At most LDR_MAX_SLOTS slots. */
uint32_t ldr_bind(const struct ldr_ops *o, struct ldr_mod *m, const uint8_t *view, const struct pe_image *pe,
                  struct ldr_what *what);

/* A delay-load slot: the descriptor at desc_rva and the slot at slot_rva
 * in m's image: the DLL's name and the symbol (name or ordinal), checked
 * against the image's delay-load directory. 0, or -1. */
struct ldr_delay {
    struct pe_import_dll dll;
    struct pe_import_sym sym;
};
int ldr_delay_slot(const uint8_t *view, const struct pe_image *pe, uint32_t desc_rva, uint32_t slot_rva,
                   struct ldr_delay *out);
#endif
