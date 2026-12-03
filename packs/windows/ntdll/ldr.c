/* ntdll's loader (W2). The NT personality maps the program and this DLL,
 * builds the PEB, the first TEB (x18) and the stack, and starts here with
 * x0 = PEB. We bind the program's imports, loading DLLs through the
 * kernel's map-image call, give every module with TLS a slot and a block,
 * run TLS callbacks and DllMain in dependency order under the loader lock,
 * call the program's entry, and at its end send DLL_PROCESS_DETACH in
 * reverse order. Programs load more DLLs at run time with LdrLoadDll,
 * LdrGetProcedureAddress, LdrUnloadDll, LdrGetDllHandle and the search
 * directory calls; delay-loads come through C2oLdrResolveDelayImport.
 *
 * The pure parts (names, API sets, forwarders, binding) are ldr_core.c.
 * Written from Microsoft's PE Format, DllMain, "Dynamic-link library search
 * order", LoadLibraryEx, SetDefaultDllDirectories, Thread Local Storage and
 * PEB_LDR_DATA pages; LDR_DATA_TABLE_ENTRY offsets and the Ldr* parameter
 * lists are [community] (Geoff Chappell, ntdoc), each checked by a static
 * assert or a boot case. See research/windows-track/EXTERNAL-loader-dllmain.md
 * and docs/decisions/020-dlls-and-the-ntdll-loader.md. Our own code. */
#include <stddef.h>
#include <stdint.h>
#include "ldr_core.h"
#include "nt_layout.h"
#include "ntcall.h"
#include "pe.h"

/* ---- the calls we make (syscalls.S) ---- */
long NtTerminateProcess(uint64_t process, long status);
long NtWriteFile(uint64_t file, uint64_t event, uint64_t apc, uint64_t apc_ctx, void *iosb, const void *buf,
                 uint32_t len, void *offset, void *key);
long C2oMapImage(const char *path, uint64_t len, uint64_t *base, uint64_t *size);
long NtUnmapViewOfSection(uint64_t process, uint64_t base);
long NtAllocateVirtualMemory(uint64_t process, uint64_t *base, uint64_t zero_bits, uint64_t *size, uint32_t type,
                             uint32_t protect);
long NtFreeVirtualMemory(uint64_t process, uint64_t *base, uint64_t *size, uint32_t type);
long NtProtectVirtualMemory(uint64_t process, uint64_t *base, uint64_t *size, uint32_t newprot, uint32_t *oldprot);

#define SELF NT_CURRENT_PROCESS
#define MEM_COMMIT 0x1000u
#define MEM_RESERVE 0x2000u
#define MEM_RELEASE 0x8000u
#define PAGE_READWRITE 0x04u

#define DLL_PROCESS_DETACH 0
#define DLL_PROCESS_ATTACH 1

/* LoadLibraryEx search flags ([LoadLibraryExA]). */
#define SEARCH_DLL_LOAD_DIR    0x100u
#define SEARCH_APPLICATION_DIR 0x200u
#define SEARCH_USER_DIRS       0x400u
#define SEARCH_SYSTEM32        0x800u
#define SEARCH_DEFAULT_DIRS    0x1000u
#define SEARCH_ALL (SEARCH_DLL_LOAD_DIR | SEARCH_APPLICATION_DIR | SEARCH_USER_DIRS | SEARCH_SYSTEM32 | SEARCH_DEFAULT_DIRS)

/* System32 for now: the Windows Support pack's lib folder (decision 020). */
static const char system_dir[] = "/packs/windows-support/lib";
/* The pack's own DLLs ("KnownDLLs"): only ever taken from System32. */
static const char *const known_dlls[] = { "ntdll.dll" };

extern char __ImageBase;               /* ours, from the linker */

static struct nt_teb *teb(void) {
    struct nt_teb *t;
    __asm__ volatile("mov %0, x18" : "=r"(t));
    return t;
}
static void copy(void *d, const void *s, uint64_t n) {
    uint8_t *dd = d;
    const uint8_t *ss = s;
    while (n--) *dd++ = *ss++;
}
static void fill0(void *d, uint64_t n) {
    uint8_t *dd = d;
    while (n--) *dd++ = 0;
}
static size_t slen(const char *s) { size_t n = 0; while (s[n]) n++; return n; }
static int seq(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }

/* ---- messages (to the standard error handle) ---- */

struct msg { char b[600]; size_t n; };
static void put(struct msg *m, const char *s) { while (*s && m->n + 1 < sizeof m->b) m->b[m->n++] = *s++; }
static void put_hex(struct msg *m, uint32_t v) {
    char h[11] = "0x";
    for (int i = 0; i < 8; i++) h[2 + i] = "0123456789ABCDEF"[(v >> (28 - 4 * i)) & 15];
    h[10] = 0;
    put(m, h);
}
static void emit(struct msg *m) {
    struct nt_peb *peb = (struct nt_peb *)(uintptr_t)teb()->peb;
    struct nt_process_parameters *pp = (struct nt_process_parameters *)(uintptr_t)peb->process_parameters;
    uint64_t io[2];
    put(m, "\n");
    NtWriteFile(pp->standard_error, 0, 0, 0, io, m->b, (uint32_t)m->n, 0, 0);
}
static const char *why(uint32_t st) {
    switch (st) {
    case LDR_DLL_NOT_FOUND: return "DLL not found";
    case LDR_ENTRYPOINT_NOT_FOUND: return "no such entry point";
    case LDR_ORDINAL_NOT_FOUND: return "no such ordinal";
    case LDR_INVALID_IMAGE_FORMAT: return "not a valid ARM64 DLL";
    case LDR_DLL_INIT_FAILED: return "its DllMain failed";
    default: return "can't be loaded";
    }
}

__attribute__((noreturn)) static void die(uint32_t status) {
    NtTerminateProcess(SELF, (long)(int32_t)status);
    for (;;) {}
}

/* ---- a small allocator for the loader's own records ----
 * Power-of-two classes from 16 bytes to 32 KiB carved from 64 KiB chunks
 * of committed memory, each block with a 16-byte header; bigger requests
 * get their own allocation. (The process heap is W3's.) */
#define POOL_CHUNK 0x10000ull
#define POOL_CLASSES 12                /* 16 .. 32768 */
struct blk { uint64_t cls, size; };
static void *free_list[POOL_CLASSES];
static uint8_t *pool_at;
static uint64_t pool_left;

static void *vm_alloc(uint64_t n) {
    uint64_t base = 0, size = n;
    if (NtAllocateVirtualMemory(SELF, &base, 0, &size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE)) return 0;
    return (void *)(uintptr_t)base;
}
static void vm_free(void *p) {
    uint64_t base = (uint64_t)(uintptr_t)p, size = 0;
    NtFreeVirtualMemory(SELF, &base, &size, MEM_RELEASE);
}
static void *lalloc(uint64_t n) {
    if (n > 0x8000 - sizeof(struct blk)) {
        struct blk *b = vm_alloc(n + sizeof *b);
        if (!b) return 0;
        b->cls = POOL_CLASSES;
        b->size = n;
        return b + 1;
    }
    unsigned c = 0;
    while ((16ull << c) < n + sizeof(struct blk)) c++;
    void *p = free_list[c];
    if (p) {
        free_list[c] = *(void **)p;
        fill0(p, (16ull << c) - sizeof(struct blk));
        return p;
    }
    uint64_t need = 16ull << c;
    if (pool_left < need) {
        if (!(pool_at = vm_alloc(POOL_CHUNK))) { pool_left = 0; return 0; }
        pool_left = POOL_CHUNK;
    }
    struct blk *b = (struct blk *)pool_at;
    pool_at += need;
    pool_left -= need;
    b->cls = c;
    b->size = n;
    return b + 1;
}
static void lfree(void *p) {
    if (!p) return;
    struct blk *b = (struct blk *)p - 1;
    if (b->cls >= POOL_CLASSES) { vm_free(b); return; }
    *(void **)p = free_list[b->cls];
    free_list[b->cls] = p;
}

/* ---- module records ---- */

struct list { struct list *next, *prev; };
struct op;

/* LDR_DATA_TABLE_ENTRY, the part programs read [community offsets, x64]. */
struct ldr_entry {
    struct list in_load;               /* 0x00 */
    struct list in_memory;             /* 0x10 */
    struct list in_init;               /* 0x20 */
    uint64_t dll_base;                 /* 0x30 */
    uint64_t entry_point;              /* 0x38 */
    uint32_t size_of_image, pad0;      /* 0x40 */
    struct nt_unicode_string full_name;   /* 0x48 */
    struct nt_unicode_string base_name;   /* 0x58 */
    uint32_t flags;                    /* 0x68 */
    uint16_t load_count;               /* 0x6c */
    uint16_t tls_index;                /* 0x6e */
};
_Static_assert(offsetof(struct ldr_entry, in_memory) == 0x10, "InMemoryOrderLinks");
_Static_assert(offsetof(struct ldr_entry, dll_base) == 0x30, "DllBase");
_Static_assert(offsetof(struct ldr_entry, full_name) == 0x48, "FullDllName");
_Static_assert(offsetof(struct ldr_entry, base_name) == 0x58, "BaseDllName");
_Static_assert(offsetof(struct ldr_entry, tls_index) == 0x6e, "TlsIndex");

/* PEB_LDR_DATA: InMemoryOrderModuleList at 0x20 is in winternl.h; the
 * other two lists [community]. */
struct ldr_data {
    uint32_t length;                   /* 0x00 */
    uint8_t initialized, pad0[3];
    uint64_t reserved08;               /* 0x08 */
    struct list in_load;               /* 0x10 */
    struct list in_memory;             /* 0x20 */
    struct list in_init;               /* 0x30 */
    uint64_t attaching;                /* 0x40: the module whose entry runs (ours) */
    uint8_t exiting, pad1[7];          /* 0x48: process exit under way (ours) */
    uint64_t reserved50;               /* 0x50 */
};
_Static_assert(offsetof(struct ldr_data, in_memory) == 0x20, "PEB_LDR_DATA InMemoryOrderModuleList");
static struct ldr_data ldr_data;

enum { M_MAPPED, M_BOUND, M_READY, M_FAILED };
#define TLS_SLOTS 1024                  /* modules with TLS at once */

struct ldr_mod {
    struct ldr_entry e;                /* first: the list links point into records */
    struct ldr_view v;                 /* name, view, exports (ldr_core) */
    char path[LDR_NAME_MAX];           /* C2O path it was mapped from */
    uint16_t wpath[LDR_NAME_MAX];      /* FullDllName/BaseDllName text */
    uint32_t refs;                     /* explicit loads + modules that depend on it */
    uint32_t explicit_refs;            /* of those, LdrLoadDll's (only these LdrUnloadDll may drop) */
    int state, pinned, is_exe, initialized;
    struct op *new_in;                 /* the operation that mapped it, until that one ends */
    uint32_t mark;
    uint32_t entry_rva;
    int tls_index;                     /* -1: none */
    void *tls_block;
    uint32_t tls_callbacks_rva;        /* 0: none */
    struct ldr_mod **deps;
    uint32_t ndeps, capdeps;
};

static struct ldr_mod *exe_mod, *ntdll_mod;
static uint64_t *tls_array;            /* TEB+0x58 of the (only) thread */
static uint8_t tls_used[TLS_SLOTS];
static char app_dir[LDR_NAME_MAX];
static char user_dirs[16][LDR_NAME_MAX];
static uint32_t default_flags;
static uint32_t op_mark;

static void list_init(struct list *h) { h->next = h->prev = h; }
static void list_add(struct list *h, struct list *n) {
    n->prev = h->prev;
    n->next = h;
    h->prev->next = n;
    h->prev = n;
}
static void list_del(struct list *n) {
    if (!n->next) return;
    n->prev->next = n->next;
    n->next->prev = n->prev;
    n->next = n->prev = 0;
}
#define FOR_EACH_MOD(m) for (struct list *l_ = ldr_data.in_load.next; l_ != &ldr_data.in_load && ((m) = (struct ldr_mod *)l_, 1); l_ = l_->next)

static struct ldr_mod *by_base(uint64_t base) {
    struct ldr_mod *m;
    FOR_EACH_MOD(m) if (m->e.dll_base == base) return m;
    return 0;
}
static struct ldr_mod *by_name(const char *name) {
    struct ldr_mod *m;
    FOR_EACH_MOD(m) if (ldr_name_eq(m->v.name, name)) return m;
    return 0;
}
static struct ldr_mod *by_path(const char *path) {
    struct ldr_mod *m;
    FOR_EACH_MOD(m) if (seq(m->path, path)) return m;
    return 0;
}

/* Fill a record for an image at base (size bytes, all readable). */
static uint32_t make_record(const char *path, uint64_t base, uint64_t size, struct ldr_mod **out) {
    struct ldr_mod *m = lalloc(sizeof *m);
    if (!m) return LDR_NO_MEMORY;
    static struct pe_image pe;         /* under the loader lock */
    if (pe_parse_view((const void *)(uintptr_t)base, size < PE_PAGE ? size : PE_PAGE, &pe) != PE_OK ||
        pe.size_of_image != size) {
        lfree(m);
        return LDR_INVALID_IMAGE_FORMAT;
    }
    size_t n = slen(path);
    if (n + 1 > sizeof m->path) { lfree(m); return LDR_NAME_TOO_LONG; }
    copy(m->path, path, n + 1);
    const char *bn = ldr_basename(m->path);
    if (ldr_view_init(&m->v, bn, (const uint8_t *)(uintptr_t)base, &pe, base)) {
        lfree(m);
        return LDR_INVALID_IMAGE_FORMAT;
    }
    int units = ldr_utf16(m->path, n, m->wpath, LDR_NAME_MAX);
    if (units < 0) units = 0;
    /* BaseDllName points into FullDllName's text, after the last '/'. */
    int split = 0;
    for (int i = 0; i < units; i++)
        if (m->wpath[i] == '/' || m->wpath[i] == '\\') split = i + 1;
    m->e.full_name.length = m->e.full_name.maximum_length = (uint16_t)(2 * units);
    m->e.full_name.buffer = (uint64_t)(uintptr_t)m->wpath;
    m->e.base_name.length = m->e.base_name.maximum_length = (uint16_t)(2 * (units - split));
    m->e.base_name.buffer = (uint64_t)(uintptr_t)(m->wpath + split);
    m->e.dll_base = base;
    m->e.size_of_image = (uint32_t)size;
    m->entry_rva = pe.entry_rva;
    m->e.entry_point = pe.entry_rva ? base + pe.entry_rva : 0;
    m->e.load_count = 1;
    m->tls_index = -1;
    m->state = M_MAPPED;
    list_add(&ldr_data.in_load, &m->e.in_load);
    list_add(&ldr_data.in_memory, &m->e.in_memory);
    *out = m;
    return LDR_SUCCESS;
}

static void free_record(struct ldr_mod *m) {
    list_del(&m->e.in_load);
    list_del(&m->e.in_memory);
    list_del(&m->e.in_init);
    lfree(m->deps);
    lfree(m);
}

static int add_dep(struct ldr_mod *from, struct ldr_mod *dep) {
    if (!from || from == dep) return 0;
    for (uint32_t i = 0; i < from->ndeps; i++)
        if (from->deps[i] == dep) return 0;
    if (from->ndeps == from->capdeps) {
        uint32_t cap = from->capdeps ? from->capdeps * 2 : 8;
        struct ldr_mod **d = lalloc(sizeof *d * cap);
        if (!d) return -1;
        for (uint32_t i = 0; i < from->ndeps; i++) d[i] = from->deps[i];
        lfree(from->deps);
        from->deps = d;
        from->capdeps = cap;
    }
    from->deps[from->ndeps++] = dep;
    dep->refs++;
    return 0;
}

/* ---- writing into images (import slots, TLS indexes) ----
 * One page at a time is opened read-write and given back its protection
 * when the writer moves on (W^X: code pages are never writable and
 * executable at once; the kernel cleans the caches on the way back). */
static uint64_t open_page;
static uint32_t open_old;
static void close_page(void) {
    if (!open_page) return;
    if (open_old != PAGE_READWRITE) {
        uint64_t b = open_page, s = PE_PAGE;
        uint32_t o;
        NtProtectVirtualMemory(SELF, &b, &s, open_old, &o);
    }
    open_page = 0;
}
static int write_image(uint64_t va, const void *src, unsigned n) {
    if ((va & (PE_PAGE - 1)) + n > PE_PAGE) return -1;   /* slots are aligned: never across pages */
    uint64_t page = va & ~(uint64_t)(PE_PAGE - 1);
    if (page != open_page) {
        close_page();
        uint64_t b = page, s = PE_PAGE;
        uint32_t old;
        if (NtProtectVirtualMemory(SELF, &b, &s, PAGE_READWRITE, &old)) return -1;
        open_page = page;
        open_old = old;
    }
    copy((void *)(uintptr_t)va, src, n);
    return 0;
}

/* ---- the loader lock ----
 * Recursive, owned by a thread id (one thread per process until K9/W4,
 * so it is never contended yet; a waiting thread spins with yield). */
static volatile uint64_t lock_owner;
static uint32_t lock_depth;
static void lock(void) {
    uint64_t me = teb()->client_id_thread + 1;
    if (lock_owner == me) { lock_depth++; return; }
    uint64_t want = 0;
    while (!__atomic_compare_exchange_n(&lock_owner, &want, me, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
        want = 0;
        __asm__ volatile("yield");
    }
    lock_depth = 1;
}
static void unlock(void) {
    if (--lock_depth) return;
    __atomic_store_n(&lock_owner, 0, __ATOMIC_RELEASE);
}

/* ---- one load operation ----
 * Everything mapped by one LdrLoadDll (or process start, or a forwarder
 * GetProcAddress follows) is "new" until the operation ends: bound, given
 * TLS, initialised in dependency order; on any failure all of it goes
 * again and the modules that existed before are as they were. */
struct op {
    struct ldr_mod **news;
    uint32_t n, cap;
    uint32_t flags;                    /* LOAD_LIBRARY_SEARCH_* (0: the default order) */
    const char *dirs;                  /* LdrLoadDll's own search path (';'-separated), or 0 */
    int is_static;                     /* process start: DllMain gets lpReserved != NULL */
    struct ldr_mod **inited;           /* initialised by this operation, in order */
    uint32_t ninited;
    uint32_t mark;                     /* this operation's walk mark */
    struct op *outer;                  /* the operation a DllMain's own load interrupted */
};
static struct op *cur_op;

static int op_track(struct op *op, struct ldr_mod *m) {
    if (op->n == op->cap) {
        uint32_t cap = op->cap ? op->cap * 2 : 16;
        struct ldr_mod **d = lalloc(sizeof *d * cap);
        if (!d) return -1;
        for (uint32_t i = 0; i < op->n; i++) d[i] = op->news[i];
        lfree(op->news);
        op->news = d;
        op->cap = cap;
    }
    op->news[op->n++] = m;
    m->new_in = op;
    return 0;
}

/* Map path; OBJECT_NAME_NOT_FOUND when there is no such file. */
static uint32_t map_path(const char *path, struct ldr_mod **out) {
    uint64_t base = 0, size = 0;
    uint32_t st = (uint32_t)C2oMapImage(path, slen(path), &base, &size);
    if (st) return st;
    st = make_record(path, base, size, out);
    if (st) NtUnmapViewOfSection(SELF, base);
    else if (op_track(cur_op, *out)) {
        free_record(*out);
        NtUnmapViewOfSection(SELF, base);
        st = LDR_NO_MEMORY;
    }
    return st;
}

static int join(char *out, size_t cap, const char *dir, size_t dn, const char *name) {
    size_t nn = slen(name);
    if (dn + 1 + nn + 1 > cap) return -1;
    copy(out, dir, dn);
    out[dn] = '/';
    copy(out + dn + 1, name, nn + 1);
    return 0;
}

/* Try name (as asked, then in lower case) in one directory. 0 = not there. */
static uint32_t try_dir(const char *dir, size_t dn, const char *file, const char *lfile, struct ldr_mod **out) {
    char path[LDR_NAME_MAX];
    for (int pass = 0; pass < 2; pass++) {
        const char *f = pass ? lfile : file;
        if (pass && seq(file, lfile)) break;
        if (join(path, sizeof path, dir, dn, f)) return LDR_NAME_TOO_LONG;
        struct ldr_mod *m = by_path(path);
        if (m) { *out = m; return LDR_SUCCESS; }
        uint32_t st = map_path(path, out);
        if (st != LDR_OBJECT_NAME_NOT_FOUND) return st;
    }
    *out = 0;
    return LDR_SUCCESS;
}

/* Find or load a DLL by the name an import, forwarder or caller gives. */
static struct ldr_mod *load_named(struct ldr_mod *from, const char *asked, uint32_t *status) {
    const char *name = asked;
    if (ldr_is_apiset(name)) {
        name = ldr_apiset_host(name);
        if (!name) { *status = LDR_DLL_NOT_FOUND; return 0; }
    }
    char file[LDR_NAME_MAX], lfile[LDR_NAME_MAX];
    if (ldr_dll_name(name, 0, file, sizeof file) < 0 || ldr_dll_name(name, 1, lfile, sizeof lfile) < 0) {
        *status = LDR_NAME_TOO_LONG;
        return 0;
    }
    struct ldr_mod *m = 0;
    uint32_t st = LDR_SUCCESS;
    if (ldr_has_dir(file)) {
        /* A path: that file (C2O paths until W3 translates Windows ones). */
        m = by_path(file);
        if (!m) {
            st = map_path(file, &m);
            if (st == LDR_OBJECT_NAME_NOT_FOUND) st = LDR_DLL_NOT_FOUND;
        }
    } else if (!(m = by_name(file))) {
        /* The search order (decision 020): a known DLL only from System32;
         * else the caller's path list, or the LOAD_LIBRARY_SEARCH_* flags,
         * or the default (the program's folder, then System32). */
        const char *dirs[24];
        size_t lens[24];
        int nd = 0, known = 0;
        for (unsigned i = 0; i < sizeof known_dlls / sizeof *known_dlls; i++) known |= ldr_name_eq(lfile, known_dlls[i]);
        uint32_t fl = cur_op && cur_op->flags ? cur_op->flags : default_flags;
        if (known) {
            dirs[nd] = system_dir; lens[nd++] = slen(system_dir);
        } else if (cur_op && cur_op->dirs) {
            for (const char *p = cur_op->dirs; *p && nd < 24;) {
                const char *e = p;
                while (*e && *e != ';') e++;
                if (e > p) { dirs[nd] = p; lens[nd++] = (size_t)(e - p); }
                p = *e ? e + 1 : e;
            }
        } else if (!fl) {
            dirs[nd] = app_dir; lens[nd++] = slen(app_dir);
            dirs[nd] = system_dir; lens[nd++] = slen(system_dir);
        } else {
            if ((fl & SEARCH_DLL_LOAD_DIR) && from && ldr_has_dir(from->path)) {
                dirs[nd] = from->path; lens[nd++] = (size_t)(ldr_basename(from->path) - from->path - 1);
            }
            if (fl & (SEARCH_APPLICATION_DIR | SEARCH_DEFAULT_DIRS)) { dirs[nd] = app_dir; lens[nd++] = slen(app_dir); }
            if (fl & (SEARCH_USER_DIRS | SEARCH_DEFAULT_DIRS))
                for (int i = 0; i < 16; i++)
                    if (user_dirs[i][0]) { dirs[nd] = user_dirs[i]; lens[nd++] = slen(user_dirs[i]); }
            if (fl & (SEARCH_SYSTEM32 | SEARCH_DEFAULT_DIRS)) { dirs[nd] = system_dir; lens[nd++] = slen(system_dir); }
        }
        for (int i = 0; i < nd && !m && !st; i++) st = try_dir(dirs[i], lens[i], file, lfile, &m);
        if (!st && !m) st = LDR_DLL_NOT_FOUND;
    }
    if (st) { *status = st; return 0; }
    if (add_dep(from, m)) { *status = LDR_NO_MEMORY; return 0; }
    return m;
}

/* ldr_core's view of the process. */
static struct ldr_mod *ops_get(void *ctx, struct ldr_mod *from, const char *name, uint32_t *st) {
    (void)ctx;
    return load_named(from, name, st);
}
static const struct ldr_view *ops_view(void *ctx, struct ldr_mod *m) { (void)ctx; return &m->v; }
static int ops_write(void *ctx, uint64_t va, uint64_t value) { (void)ctx; return write_image(va, &value, 8); }
static const struct ldr_ops ops = { 0, ops_get, ops_view, ops_write };

static struct ldr_what what;           /* the last failure's names, for messages */

static uint32_t bind(struct ldr_mod *m) {
    static struct pe_image pe;         /* under the loader lock */
    if (pe_parse_view(m->v.view, PE_PAGE, &pe) != PE_OK || pe.size_of_image != m->e.size_of_image)
        return LDR_INVALID_IMAGE_FORMAT;
    uint32_t st = ldr_bind(&ops, m, m->v.view, &pe, &what);
    /* TLS: a slot and this thread's block (every module, at start or later). */
    struct pe_tls t;
    int r = st ? PE_END : pe_tls(m->v.view, pe.size_of_image, &pe, m->e.dll_base, &t);
    if (!st && r != PE_END) {
        if (r || t.align > POOL_CHUNK) st = LDR_INVALID_IMAGE_FORMAT;
        int idx = -1;
        for (int i = 0; !st && i < TLS_SLOTS && idx < 0; i++)
            if (!tls_used[i]) idx = i;
        if (!st && idx < 0) st = LDR_NO_MEMORY;
        uint64_t init = st ? 0 : t.end_rva - t.start_rva, total = st ? 0 : init + t.zero_fill;
        /* Its own allocation: page (64 KiB) aligned, which covers any
         * alignment the directory can state. */
        void *blk = st ? 0 : vm_alloc(total ? total : 1);
        if (!st && !blk) st = LDR_NO_MEMORY;
        if (!st) {
            copy(blk, m->v.view + t.start_rva, init);
            uint32_t ix = (uint32_t)idx;
            if (write_image(m->e.dll_base + t.index_rva, &ix, 4)) {
                vm_free(blk);
                st = LDR_INVALID_IMAGE_FORMAT;
            }
        }
        if (!st) {
            tls_used[idx] = 1;
            m->tls_index = idx;
            m->tls_block = blk;
            m->e.tls_index = (uint16_t)idx;
            m->tls_callbacks_rva = t.callbacks_rva;
            tls_array[idx] = (uint64_t)(uintptr_t)blk;
        }
    }
    close_page();
    if (!st) m->state = M_BOUND;
    return st;
}

static void free_tls(struct ldr_mod *m) {
    if (m->tls_index < 0) return;
    tls_array[m->tls_index] = 0;
    tls_used[m->tls_index] = 0;
    vm_free(m->tls_block);
    m->tls_index = -1;
}

typedef void (*tls_callback)(void *module, unsigned long reason, void *reserved);
typedef int (*dll_entry)(void *module, unsigned long reason, void *reserved);

static void run_callbacks(struct ldr_mod *m, unsigned long reason, void *reserved) {
    if (!m->tls_callbacks_rva) return;
    /* Its own copy: a callback may load a DLL, whose callbacks run here too. */
    struct pe_image *pe = lalloc(sizeof *pe);
    struct pe_tls t;
    if (pe && pe_parse_view(m->v.view, PE_PAGE, pe) == PE_OK &&
        pe_tls(m->v.view, pe->size_of_image, pe, m->e.dll_base, &t) == PE_OK) {
        uint32_t cb;
        for (unsigned i = 0; pe_tls_callback(m->v.view, pe->size_of_image, pe, m->e.dll_base, &t, i, &cb) == PE_OK; i++)
            ((tls_callback)(void *)(uintptr_t)(m->e.dll_base + cb))((void *)(uintptr_t)m->e.dll_base, reason, reserved);
    }
    lfree(pe);
}

/* DLL_PROCESS_ATTACH, dependencies first (a cycle is cut where the walk
 * meets it again). */
static uint32_t init_tree(struct op *op, struct ldr_mod *m) {
    if (m->mark == op->mark) return LDR_SUCCESS;
    m->mark = op->mark;
    for (uint32_t i = 0; i < m->ndeps; i++) {
        uint32_t st = init_tree(op, m->deps[i]);
        if (st) return st;
    }
    if (m->state != M_BOUND) return LDR_SUCCESS;
    void *reserved = op->is_static ? (void *)1 : 0;
    if (!m->is_exe) list_add(&ldr_data.in_init, &m->e.in_init);
    /* Recorded with the operation that mapped it (an inner one may attach
     * a module the outer mapped: the outer's rollback must detach it). */
    struct op *owner = m->new_in && m->new_in->inited ? m->new_in : op;
    if (owner->ninited < owner->n) owner->inited[owner->ninited++] = m;
    m->state = M_READY;
    ldr_data.attaching = m->e.dll_base;
    run_callbacks(m, DLL_PROCESS_ATTACH, reserved);
    int ok = 1;
    if (!m->is_exe && m->e.entry_point)
        ok = ((dll_entry)(void *)(uintptr_t)m->e.entry_point)((void *)(uintptr_t)m->e.dll_base, DLL_PROCESS_ATTACH, reserved);
    ldr_data.attaching = 0;
    m->initialized = 1;
    if (!ok) {
        m->state = M_FAILED;
        size_t k = 0;
        for (const char *p = m->v.name; *p && k + 1 < sizeof what.text; p++) what.text[k++] = *p;
        what.text[k] = 0;
        return LDR_DLL_INIT_FAILED;
    }
    return LDR_SUCCESS;
}

static void detach(struct ldr_mod *m, void *reserved) {
    if (!m->initialized) return;
    m->initialized = 0;
    if (!m->is_exe && m->e.entry_point)
        ((dll_entry)(void *)(uintptr_t)m->e.entry_point)((void *)(uintptr_t)m->e.dll_base, DLL_PROCESS_DETACH, reserved);
    run_callbacks(m, DLL_PROCESS_DETACH, reserved);
}

static void unmap(struct ldr_mod *m) {
    free_tls(m);
    /* The record goes whatever the kernel says: a record left behind would
     * be found by name with its dependencies released and its operation
     * gone. If the unmap ever failed, the cost is address space only. */
    if (!m->is_exe && m != ntdll_mod) NtUnmapViewOfSection(SELF, m->e.dll_base);
    free_record(m);
}

/* Undo an operation that failed: the new modules detached (those whose
 * DllMain ran, in reverse), the edges into them dropped, unmapped. */
static void rollback(struct op *op) {
    for (uint32_t i = op->ninited; i-- > 0;)
        if (op->inited[i]->new_in == op) detach(op->inited[i], 0);
    struct ldr_mod *m;
    FOR_EACH_MOD(m) {
        if (m->new_in == op) {                /* its edges to older modules go with it */
            for (uint32_t i = 0; i < m->ndeps; i++)
                if (m->deps[i]->new_in != op) m->deps[i]->refs--;
            continue;
        }
        uint32_t k = 0;                       /* older modules lose their edges to new ones */
        for (uint32_t i = 0; i < m->ndeps; i++)
            if (m->deps[i]->new_in != op) m->deps[k++] = m->deps[i];
        m->ndeps = k;
    }
    for (uint32_t i = op->n; i-- > 0;) unmap(op->news[i]);
}

/* Bind everything the operation mapped (binding maps more), then attach. */
static uint32_t finish(struct op *op, struct ldr_mod *root) {
    for (uint32_t i = 0; i < op->n; i++) {
        uint32_t st = bind(op->news[i]);
        if (st) return st;
    }
    if (op->n) {
        op->inited = lalloc(sizeof *op->inited * op->n);
        if (!op->inited) return LDR_NO_MEMORY;
    }
    op->mark = ++op_mark;
    uint32_t st = root ? init_tree(op, root) : LDR_SUCCESS;
    for (uint32_t i = 0; !st && i < op->n; i++) st = init_tree(op, op->news[i]);
    return st;
}

static void end_op(struct op *op, uint32_t st) {
    if (st) rollback(op);
    for (uint32_t i = 0; i < op->n; i++)
        if (!st) op->news[i]->new_in = 0;
    lfree(op->news);
    lfree(op->inited);
    cur_op = op->outer;
}

/* Operations nest when a DllMain loads a DLL itself (Windows allows it,
 * with the lock held): the inner one has its own lists and mark. */
static void begin_op(struct op *op) {
    op->outer = cur_op;
    cur_op = op;
    if (!op->outer) what.text[0] = 0;     /* a nested one keeps the outer's message */
}

/* ---- the program's start and end ---- */

static void report(const char *what_failed, uint32_t st) {
    struct msg m = { .n = 0 };
    put(&m, "ntdll: ");
    put(&m, exe_mod ? exe_mod->path : "?");
    put(&m, ": ");
    put(&m, what_failed);
    put(&m, ": ");
    put(&m, why(st));
    put(&m, " (");
    put_hex(&m, st);
    put(&m, ")");
    emit(&m);
}

static void shutdown(void) {
    lock();
    ldr_data.exiting = 1;
    /* The program's own TLS callbacks first (it was set up last), then
     * every DLL in reverse initialisation order, lpReserved != NULL. */
    detach(exe_mod, (void *)1);
    for (struct list *l = ldr_data.in_init.prev; l != &ldr_data.in_init; l = l->prev) {
        struct ldr_mod *m = (struct ldr_mod *)((uint8_t *)l - offsetof(struct ldr_entry, in_init));
        detach(m, (void *)1);
    }
    unlock();
}

/* RtlExitUserProcess(status) [community name]: how a program ends itself
 * the orderly way (our CRT's exit, kernel32's ExitProcess in W3): every
 * DLL gets DLL_PROCESS_DETACH with lpReserved != NULL, then the process
 * ends with the status. NtTerminateProcess skips the detaches, as on
 * Windows. */
__attribute__((noreturn)) void RtlExitUserProcess(uint32_t status) {
    shutdown();
    die(status);
}

typedef int (*exe_entry)(struct nt_peb *peb);

/* Kept in writable data, so ntdll always has a base relocation and every
 * start of a moved ntdll proves relocations were applied (W1). */
static void (*volatile start_step)(struct nt_peb *peb);

static void start(struct nt_peb *peb) {
    list_init(&ldr_data.in_load);
    list_init(&ldr_data.in_memory);
    list_init(&ldr_data.in_init);
    ldr_data.length = sizeof ldr_data;
    peb->ldr = (uint64_t)(uintptr_t)&ldr_data;
    if (!(tls_array = vm_alloc(sizeof *tls_array * TLS_SLOTS))) die(LDR_NO_MEMORY);
    teb()->thread_local_storage = (uint64_t)(uintptr_t)tls_array;
    /* The program's path (ImagePathName, UTF-16) and its folder. */
    struct nt_process_parameters *pp = (struct nt_process_parameters *)(uintptr_t)peb->process_parameters;
    char path[LDR_NAME_MAX];
    if (ldr_utf8((const uint16_t *)(uintptr_t)pp->image_path_name.buffer, pp->image_path_name.length / 2, path,
                 sizeof path) < 0)
        die(LDR_NAME_TOO_LONG);
    const char *bn = ldr_basename(path);
    size_t dn = bn > path ? (size_t)(bn - path - 1) : 0;
    if (bn == path) { app_dir[0] = '.'; app_dir[1] = 0; }
    else if (dn == 0) { app_dir[0] = '/'; app_dir[1] = 0; }
    else { copy(app_dir, path, dn); app_dir[dn] = 0; }
    /* The two images the kernel mapped. */
    static struct pe_image pe;
    uint64_t eb = peb->image_base_address, nb = (uint64_t)(uintptr_t)&__ImageBase;
    if (pe_parse_view((const void *)(uintptr_t)eb, PE_PAGE, &pe) != PE_OK || !pe.entry_rva) die(NT_STATUS_INVALID_PARAMETER);
    uint64_t esize = pe.size_of_image;
    if (pe_parse_view((const void *)(uintptr_t)nb, PE_PAGE, &pe) != PE_OK) die(NT_STATUS_INVALID_PARAMETER);
    struct op op = { .is_static = 1 };
    lock();
    begin_op(&op);
    char npath[LDR_NAME_MAX];
    join(npath, sizeof npath, system_dir, slen(system_dir), "ntdll.dll");
    /* The program first, then ntdll (the lists' order on Windows too). */
    uint64_t nsize = pe.size_of_image;
    if (make_record(path, eb, esize, &exe_mod) || make_record(npath, nb, nsize, &ntdll_mod) || op_track(&op, exe_mod))
        die(LDR_NO_MEMORY);
    ntdll_mod->pinned = exe_mod->pinned = 1;
    ntdll_mod->state = M_READY;
    ntdll_mod->initialized = 0;
    exe_mod->is_exe = 1;
    exe_mod->refs = ntdll_mod->refs = 1;
    uint32_t st = finish(&op, exe_mod);
    if (st) {
        report(what.text[0] ? what.text : "start-up", st);
        die(st);
    }
    end_op(&op, LDR_SUCCESS);
    ldr_data.initialized = 1;
    unlock();
    int status = ((exe_entry)(void *)(uintptr_t)(eb + exe_mod->entry_rva))(peb);
    RtlExitUserProcess((uint32_t)status);
}

__attribute__((noreturn)) void C2oLdrStart(struct nt_peb *peb) {
    uint64_t sp;
    __asm__("mov %0, sp" : "=r"(sp));
    if (sp & 15) die(NT_STATUS_INVALID_PARAMETER);       /* the ABI's 16-byte stack */
    start_step = start;
    start_step(peb);
    die(NT_STATUS_INVALID_PARAMETER);
}

/* ---- the Ldr* calls ---- */

/* UNICODE_STRING / ANSI_STRING (16 bytes on 64-bit: lengths in bytes). */
struct counted { uint16_t length, maximum_length; uint32_t pad; uint64_t buffer; };

static uint32_t name_from(const struct nt_unicode_string *u, char *out, size_t cap) {
    if (!u || !u->buffer || !u->length || (u->length & 1)) return LDR_INVALID_PARAMETER;
    if (ldr_utf8((const uint16_t *)(uintptr_t)u->buffer, u->length / 2, out, cap) <= 0) return LDR_NAME_TOO_LONG;
    return LDR_SUCCESS;
}

static uint32_t load(const char *name, uint32_t flags, const char *dirs, struct ldr_mod **out) {
    struct op op = { .flags = flags, .dirs = dirs };
    begin_op(&op);
    uint32_t st;
    struct ldr_mod *m = load_named(0, name, &st);
    if (m) st = finish(&op, m);
    if (!st) { m->refs++; m->explicit_refs++; }
    end_op(&op, st);
    *out = st ? 0 : m;
    return st;
}

/* LdrLoadDll(PathOrFlags, Characteristics, Name, *Handle). Our kernel32
 * will pass LoadLibraryEx's LOAD_LIBRARY_SEARCH_* flags in the first
 * argument (a value under 0x10000); a pointer there is a ';'-separated
 * list of folders to search instead. */
long LdrLoadDll(const uint16_t *path_or_flags, uint32_t *characteristics, const struct nt_unicode_string *name,
                uint64_t *handle) {
    (void)characteristics;
    char n[LDR_NAME_MAX], dirs[1024];
    uint32_t st = name_from(name, n, sizeof n), flags = 0;
    const char *dl = 0;
    if (!handle) return LDR_INVALID_PARAMETER;
    *handle = 0;
    if (st) return st;
    if ((uintptr_t)path_or_flags < 0x10000) {
        flags = (uint32_t)(uintptr_t)path_or_flags;
        if (flags & ~SEARCH_ALL) return LDR_INVALID_PARAMETER;
    } else {
        size_t k = 0;
        while (path_or_flags[k] && k < 512) k++;
        if (path_or_flags[k] || ldr_utf8(path_or_flags, k, dirs, sizeof dirs) < 0) return LDR_NAME_TOO_LONG;
        dl = dirs;
    }
    lock();
    struct ldr_mod *m;
    st = load(n, flags, dl, &m);
    unlock();
    if (!st) *handle = m->e.dll_base;
    return st;
}

static void release(struct ldr_mod *m) {
    if (m->pinned || !m->refs || --m->refs) return;
    detach(m, 0);
    for (uint32_t i = 0; i < m->ndeps; i++) release(m->deps[i]);
    unmap(m);
}

/* Only what LdrLoadDll counted may be dropped: a module the program or
 * another DLL imports stays (Windows treats those as pinned too). */
long LdrUnloadDll(uint64_t handle) {
    lock();
    struct ldr_mod *m = by_base(handle);
    if (m && m->explicit_refs) {
        m->explicit_refs--;
        release(m);
    }
    unlock();
    return m ? LDR_SUCCESS : LDR_DLL_NOT_FOUND;
}

long LdrGetDllHandle(const uint16_t *path, uint32_t *characteristics, const struct nt_unicode_string *name,
                     uint64_t *handle) {
    (void)path; (void)characteristics;
    char n[LDR_NAME_MAX], file[LDR_NAME_MAX];
    if (!handle) return LDR_INVALID_PARAMETER;
    *handle = 0;
    uint32_t st = name_from(name, n, sizeof n);
    if (st) return st;
    const char *h = ldr_is_apiset(n) ? ldr_apiset_host(n) : n;
    if (!h || ldr_dll_name(h, 0, file, sizeof file) < 0) return LDR_DLL_NOT_FOUND;
    lock();
    struct ldr_mod *m = ldr_has_dir(file) ? by_path(file) : by_name(file);
    unlock();
    if (!m) return LDR_DLL_NOT_FOUND;
    *handle = m->e.dll_base;
    return LDR_SUCCESS;
}

static uint32_t get_proc(struct ldr_mod *m, const char *name, uint32_t ordinal, uint64_t *va) {
    struct op op = { 0 };
    begin_op(&op);
    uint32_t st = ldr_resolve(&ops, m, name, 0, ordinal, va, &what);
    /* A forwarder may have mapped DLLs: bind and attach them. */
    if (!st && op.n) st = finish(&op, 0);
    end_op(&op, st);
    return st;
}

/* LdrGetProcedureAddress(Handle, Name or NULL, Ordinal, *Address). */
long LdrGetProcedureAddress(uint64_t handle, const struct counted *name, uint32_t ordinal, uint64_t *address) {
    char n[LDR_NAME_MAX];
    if (!address) return LDR_INVALID_PARAMETER;
    *address = 0;
    if (name) {
        if (!name->buffer || !name->length || name->length >= sizeof n) return LDR_PROCEDURE_NOT_FOUND;
        copy(n, (const void *)(uintptr_t)name->buffer, name->length);
        n[name->length] = 0;
    } else if (!ordinal || ordinal > 0xffff) {
        return LDR_ORDINAL_NOT_FOUND;
    }
    lock();
    struct ldr_mod *m = by_base(handle);
    uint32_t st = m ? get_proc(m, name ? n : 0, ordinal, address) : LDR_DLL_NOT_FOUND;
    unlock();
    if (st == LDR_ENTRYPOINT_NOT_FOUND) st = LDR_PROCEDURE_NOT_FOUND;
    return st;
}

long LdrAddDllDirectory(const struct nt_unicode_string *dir, uint64_t *cookie) {
    char d[LDR_NAME_MAX];
    if (!cookie) return LDR_INVALID_PARAMETER;
    uint32_t st = name_from(dir, d, sizeof d);
    if (st) return st;
    if (d[0] != '/') return LDR_INVALID_PARAMETER;      /* absolute folders only */
    size_t n = slen(d);
    while (n > 1 && d[n - 1] == '/') d[--n] = 0;
    lock();
    int slot = -1;
    for (int i = 0; i < 16 && slot < 0; i++)
        if (!user_dirs[i][0]) slot = i;
    if (slot >= 0) copy(user_dirs[slot], d, n + 1);
    unlock();
    if (slot < 0) return LDR_NO_MEMORY;
    *cookie = (uint64_t)slot + 1;
    return LDR_SUCCESS;
}

long LdrRemoveDllDirectory(uint64_t cookie) {
    if (!cookie || cookie > 16 || !user_dirs[cookie - 1][0]) return LDR_INVALID_PARAMETER;
    lock();
    user_dirs[cookie - 1][0] = 0;
    unlock();
    return LDR_SUCCESS;
}

long LdrSetDefaultDllDirectories(uint32_t flags) {
    if (!flags || (flags & ~(SEARCH_APPLICATION_DIR | SEARCH_USER_DIRS | SEARCH_SYSTEM32 | SEARCH_DEFAULT_DIRS)))
        return LDR_INVALID_PARAMETER;
    default_flags = flags;
    return LDR_SUCCESS;
}

/* The delay-load helper's half in ntdll (our c2o-crt0's __delayLoadHelper2
 * calls this): load the DLL the descriptor names (once: its handle slot
 * remembers it), find the symbol for this slot, fill the slot, return the
 * address. A failure ends the process with the loader's status and a
 * message (exceptions arrive in W4). */
void *C2oLdrResolveDelayImport(uint64_t image_base, const void *descriptor, void **slot) {
    lock();
    struct ldr_mod *m = by_base(image_base);
    static struct pe_image pe;
    struct ldr_delay d;
    uint32_t st = LDR_INVALID_PARAMETER;
    uint64_t va = 0;
    const char *failed = "delay-load";
    if (m && pe_parse_view(m->v.view, PE_PAGE, &pe) == PE_OK &&
        !ldr_delay_slot(m->v.view, &pe, (uint32_t)((uint64_t)(uintptr_t)descriptor - image_base),
                        (uint32_t)((uint64_t)(uintptr_t)slot - image_base), &d)) {
        char dll[LDR_NAME_MAX], sym[LDR_NAME_MAX];
        size_t k = 0;
        for (; d.dll.name[k] && k + 1 < sizeof dll; k++) dll[k] = d.dll.name[k];
        dll[k] = 0;
        k = 0;
        if (d.sym.name) for (; d.sym.name[k] && k + 1 < sizeof sym; k++) sym[k] = d.sym.name[k];
        sym[k] = 0;
        failed = dll;
        uint64_t *hslot = (uint64_t *)(uintptr_t)(image_base + d.dll.handle_rva);
        struct ldr_mod *t = *hslot ? by_base(*hslot) : 0;
        st = LDR_SUCCESS;
        if (!t) {
            st = load(dll, 0, 0, &t);
            if (!st) {
                uint64_t h = t->e.dll_base;
                if (write_image((uint64_t)(uintptr_t)hslot, &h, 8)) st = LDR_INVALID_IMAGE_FORMAT;
            }
        }
        if (!st) st = get_proc(t, d.sym.name ? sym : 0, d.sym.name ? 0 : d.sym.hint, &va);
        if (!st && write_image((uint64_t)(uintptr_t)slot, &va, 8)) st = LDR_INVALID_IMAGE_FORMAT;
        close_page();
        if (st && what.text[0]) failed = what.text;
        if (st) {
            unlock();
            report(failed, st);
            die(st);
        }
    }
    unlock();
    if (st) {
        report(failed, st);
        die(st);
    }
    return (void *)(uintptr_t)va;
}
