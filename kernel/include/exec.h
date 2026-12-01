/* Building a program's address space (K8). exec.c turns a file into a
 * ready address space for spawn (a new process) or exec (replacing the
 * caller's program): load the image through its binary format, check it,
 * map it (at a slide if it is relocatable and its place is taken or
 * invalid), let the format fix it up, let the personality set things up
 * (an interpreter, extra pages, private data), map the stack, build the
 * stack and the first registers, then make the code visible to instruction
 * fetch. Nothing runs in the new space until all of that has worked.
 *
 * Personality hooks and format fixups see a struct exec_ctx and call the
 * exec_* functions below on it (modules reach them through services.h).
 * They are only valid during the hook that was handed the context. */
#ifndef C2O_EXEC_H
#define C2O_EXEC_H
#include <stddef.h>
#include <stdint.h>
#include "binfmt.h"

struct process;
struct personality;

#define EXEC_CTX_VERSION 1

/* exec_ctx.flags */
#define EXEC_SPAWN   1           /* building a new process */
#define EXEC_REPLACE 2           /* exec: replacing proc's program */

/* Limits of spawnx/execx (c2o_abi.h has the user-visible ones). */
#define EXEC_STACK_DEFAULT 0x10000ull   /* native: 64 KiB (more if the arguments need it) */
#define EXEC_COMMIT_DEFAULT_MAX 0x100000ull   /* committed by default when an image asks for a big stack */

struct exec_ctx {
    uint32_t version;            /* EXEC_CTX_VERSION */
    uint32_t flags;              /* EXEC_SPAWN or EXEC_REPLACE */
    const struct exec_image *img;   /* the main image, as its format loaded it */
    uint64_t slide;              /* where it went: every vaddr + slide */
    uint64_t entry;              /* where the first thread starts: img->entry + slide, or set by exec_setup */
    const char *path;            /* the program file as given (NUL-terminated) */
    /* Arguments and environment: NUL-terminated strings back to back
     * (argv[0] first); env may be empty (env_len 0). */
    const char *args;
    uint64_t args_len;
    uint32_t argc, envc;
    const char *env;
    uint64_t env_len;
    /* The start-up block from spawnx/execx, opaque to the kernel; 0/0 if none. */
    const void *startup;
    uint64_t startup_len;
    /* The stack: [stack_top - stack_size, stack_top), the top stack_commit
     * bytes mapped (RW, never executable). exec_setup may change size and
     * commit (defaults: the image's, else the personality's). */
    uint64_t stack_top, stack_size, stack_commit;
    /* The first registers: build_stack sets sp (default stack_top) and
     * any of x0-x30 (default 0). The SPSR is always EL0t, interrupts on,
     * flags clear. */
    uint64_t sp;
    uint64_t reg[31];
    /* The personality's data for the new program (exec_setup sets it). */
    void *pers_data;
    struct process *proc;        /* the process being built (new, or the one exec'ing) */
    struct process *caller;      /* who asked: the spawner or proc itself; 0 = the kernel */
    const struct personality *pers;   /* the new program's personality */
};

/* exec_map how */
#define EXEC_MAP_FIXED 1         /* exactly at *va, or fail; else *va is a hint (0: anywhere) */

/* Fresh zeroed pages at *va (page multiple), prot SEG_R/W/X (R implied,
 * never W+X); *va gets the address. C2O_EINVAL (bad size, prot, or a fixed
 * address that isn't free and inside the user range), C2O_ENOMEM. */
int exec_map(struct exec_ctx *x, uint64_t *va, uint64_t size, unsigned prot, unsigned how);
/* Keep [va, va+size) (page multiple) free for good: nothing may be mapped
 * there (like SEG_RESERVE). */
int exec_reserve(struct exec_ctx *x, uint64_t va, uint64_t size);
/* Copy into or out of the space being built, whatever the pages' EL0
 * permissions (fixups write code and read-only data this way). Every byte
 * must be mapped: 0, or C2O_EFAULT and nothing copied. */
int exec_write(struct exec_ctx *x, uint64_t va, const void *src, uint64_t len);
int exec_read(struct exec_ctx *x, uint64_t va, void *dst, uint64_t len);
/* In build_stack: put len bytes on the stack under x->sp, moving x->sp
 * down to a 16-byte boundary; *va gets where they went. C2O_E2BIG if the
 * committed stack is full. */
int exec_push(struct exec_ctx *x, const void *data, uint64_t len, uint64_t *va);

/* An interpreter (dyld, ntdll) or another image, in exec_setup: read the
 * file at path (absolute, NUL-terminated), load it through its format, map
 * it (an IMG_RELOC image at hint if that place is free and aligned, else
 * where the kernel finds room; a fixed image at its own addresses) and run
 * its format's fixup. Its personality name is ignored: it runs as part of
 * the program. */
struct exec_loaded {
    uint64_t entry;              /* slid entry */
    uint64_t slide;
    uint64_t lo, hi;             /* slid page-rounded span */
};
int exec_load_image(struct exec_ctx *x, const char *path, uint64_t hint, struct exec_loaded *out);

/* For process.c: a kernel-side spawn/exec request (kernel strings). */
struct spawn_req {
    const char *path;            /* NUL-terminated, relative to the caller's directory */
    const char *args;            /* spawn format; args_len 0: argv = { path } */
    size_t args_len;
    const char *env;             /* same format; 0/0: empty */
    size_t env_len;
    const void *startup;         /* opaque; 0/0: none */
    size_t startup_len;
};
/* Check spawn/exec strings: the count, or C2O_EINVAL / C2O_E2BIG over
 * max_len bytes or max_count strings. len 0 is 0 strings. */
int exec_strings_check(const char *s, size_t len, size_t max_len, int max_count);
#endif
