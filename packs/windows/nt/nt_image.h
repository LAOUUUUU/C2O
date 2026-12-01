/* What the NT personality does to a program and our ntdll before they run
 * (W1): bind the program's ntdll imports, find the loader entry, build the
 * PEB, TEB and process parameters (the kernel chooses where images go).
 * Pure, like pe.c (image views in and out, no allocation), so the kernel
 * module and the host tests share it. Our own code; see
 * docs/decisions/014-nt-personality-w1.md. */
#ifndef C2O_NT_IMAGE_H
#define C2O_NT_IMAGE_H
#include <stdint.h>
#include "pe.h"

enum {
    NT_OK = 0,
    NT_E2BIG = -1,       /* the path or command line is too long for a UNICODE_STRING */
    NT_EDLL = -2,        /* an import from a DLL other than ntdll (W1) */
    NT_ESYM = -3,        /* an import ntdll doesn't export (or forwards) */
    NT_EPE = -4,         /* a table the parser refused */
    NT_ENOENTRY = -5,    /* ntdll has no C2oLdrStart */
    NT_EMANY = -6,       /* more than NT_MAX_IMPORTS import slots */
};

/* Binding is bounded: descriptors only as far as the import directory's
 * size says, and at most this many slots in all (each is an export lookup
 * in the kernel, so a hostile table can't make exec spin). */
#define NT_MAX_IMPORTS 65536

/* Fill the program's import slots: every import must name ntdll.dll (any
 * case) and resolve to a symbol ntdll exports itself. On an error *what
 * points at the DLL or symbol name (or is NULL for an ordinal). Slots
 * already written stay written: the caller discards the image. */
int nt_bind_imports(uint8_t *exe_view, const struct pe_image *exe, const uint8_t *nt_view,
                    const struct pe_image *nt, uint64_t nt_base, const char **what);

/* ntdll's exported C2oLdrStart, as an address at nt_base. */
int nt_entry(const uint8_t *nt_view, const struct pe_image *nt, uint64_t nt_base, uint64_t *va);
/* The block of user memory the personality maps for a new program: the
 * PEB at +0, the first TEB at +0x1000 (two pages), the process parameters
 * at +0x3000 followed by their strings in UTF-16. */
#define NT_BLOCK_PEB    0x0000ull
#define NT_BLOCK_TEB    0x1000ull
#define NT_BLOCK_PARAMS 0x3000ull
#define NT_STRING_MAX   32766      /* UTF-16 units in a UNICODE_STRING: MaximumLength (2n + 2) fits 16 bits */

struct nt_block_in {
    uint64_t va;                 /* where the block will be mapped (page-aligned) */
    uint64_t exe_base;           /* where the program went */
    const char *path;            /* the program's path, UTF-8 (not NUL-terminated) */
    uint64_t path_len;
    const char *args;            /* spawn format: NUL-terminated strings, argv[0] first */
    uint64_t args_len;           /* 0: argv = { path } */
    uint64_t stack_top, stack_size;
    uint32_t pid;
};

/* UTF-8 to UTF-16 (invalid or overlong sequences become U+FFFD): the
 * number of units; out may be 0 to count only. */
uint64_t nt_utf16(const char *s, uint64_t n, uint16_t *out);
/* The Windows command line for an argument block (spawn format; argv[0]
 * = path when args_len is 0), quoted so that Microsoft's C startup rules
 * ("Parsing C command-line arguments") give back the same arguments: the
 * number of UTF-16 units; out may be 0 to count only. */
uint64_t nt_cmdline(const struct nt_block_in *in, uint16_t *out);
/* The block's size (a page multiple): 0, or NT_E2BIG if the path or the
 * command line is longer than NT_STRING_MAX units. */
int nt_block_size(const struct nt_block_in *in, uint64_t *size);
/* Fill out (out_len bytes, at least nt_block_size): PEB (image base,
 * process parameters), TEB (Self, stack, ClientId, PEB), parameters (the
 * standard handles, ImagePathName, CommandLine). */
int nt_build_block(const struct nt_block_in *in, uint8_t *out, uint64_t out_len);
#endif
