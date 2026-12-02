/* libSystem v0 (Mac track M2): start-up. Our dyld runs this initializer
 * before any of the program's own, with (argc, argv, envp, apple): it
 * keeps the arguments and environment for _NSGetArgv and friends, gives
 * the thread its TSD block (the platform call into TPIDRRO_EL0) where
 * errno lives, and seeds the stack guard. Our own code. */
#include "ls.h"

/* ---- errno in the thread's TSD block (one thread until M5) ---- */
struct ls_tsd {
    struct ls_tsd *self;                  /* TPIDRRO_EL0 points here */
    int err;
};
static struct ls_tsd main_tsd;

LS_API int *LS(__error)(void) { return &main_tsd.err; }

/* ---- what the program was started with ---- */
LS_API char **LS(environ);
static int saved_argc;
static char **saved_argv;
static const char *progname = "";
static char *empty_env[1];

LS_API int *LS(_NSGetArgc)(void) { return &saved_argc; }
LS_API char ***LS(_NSGetArgv)(void) { return &saved_argv; }
LS_API char ***LS(_NSGetEnviron)(void) { return &LS(environ); }
LS_API const char **LS(_NSGetProgname)(void) { return &progname; }
LS_API const char *LS(getprogname)(void) { return progname; }
LS_API void LS(setprogname)(const char *name) {
    const char *base = name;
    for (const char *p = name; *p; p++)
        if (*p == '/') base = p + 1;
    progname = base;
}

/* ---- the stack guard (clang's -fstack-protector reads it) ---- */
LS_API uintptr_t LS(__stack_chk_guard) = 0x00000aff0a0d0000ull;   /* replaced at start */
LS_API LS_NORETURN void LS(__stack_chk_fail)(void) { __ls_fatal("stack buffer overflow detected (stack guard)"); }

/* ---- read-only memory of the loaded images (printf's %n rule) ---- */
#define RO_MAX 32
static struct { uintptr_t lo, hi; } ro[RO_MAX];
static int nro;

void __ls_add_readonly(uintptr_t lo, uintptr_t hi) {
    if (nro < RO_MAX && lo < hi) {
        ro[nro].lo = lo;
        ro[nro].hi = hi;
        nro++;
    }
}

int __ls_readonly(const void *p) {
    uintptr_t a = (uintptr_t)p;
    for (int i = 0; i < nro; i++)
        if (a >= ro[i].lo && a < ro[i].hi) return 1;
    return 0;
}

#ifndef LS_HOST_TEST
/* The segments of an image mapped at mh that are read-only once dyld is
 * done: no write permission, or SG_READ_ONLY (made read-only by dyld). */
static void add_image(const uint8_t *mh) {
    const uint32_t *h = (const uint32_t *)mh;
    if (!mh || h[0] != 0xfeedfacfu) return;
    const uint8_t *c = mh + 32, *end = c + h[5];
    uintptr_t base = 0;
    for (const uint8_t *p = c; p + 8 <= end && *(const uint32_t *)(p + 4) >= 8; p += *(const uint32_t *)(p + 4))
        if (*(const uint32_t *)p == 0x19 && *(const uint64_t *)(p + 40) == 0 && *(const uint64_t *)(p + 48))
            base = *(const uint64_t *)(p + 24);                 /* __TEXT: maps the header */
    uintptr_t slide = (uintptr_t)mh - base;
    for (const uint8_t *p = c; p + 8 <= end && *(const uint32_t *)(p + 4) >= 8; p += *(const uint32_t *)(p + 4)) {
        if (*(const uint32_t *)p != 0x19) continue;
        uint64_t va = *(const uint64_t *)(p + 24), vs = *(const uint64_t *)(p + 32);
        uint32_t prot = *(const uint32_t *)(p + 60), flags = *(const uint32_t *)(p + 68);
        if (vs && prot && (!(prot & 2) || (flags & 0x10))) __ls_add_readonly(va + slide, va + slide + vs);
    }
}

/* Our own mach_header (the linker's symbol for this dylib). */
extern const uint8_t ls_self_header[] __asm__("___dso_handle");

/* What dyld passes every initializer after apple[]. */
struct ls_program_vars {
    const void *mh;
    int *argc;
    char ***argv;
    char ***envp;
    const char **progname;
};

void __ls_set_tsd(void *base);
void *__ls_get_tsd(void);

/* argc, argv, envp, apple, program vars: as dyld passes every initializer. */
static void ls_init(int argc, char **argv, char **envp, char **apple, const struct ls_program_vars *vars) {
    (void)apple;
    add_image(ls_self_header);
    if (vars) add_image(vars->mh);
    main_tsd.self = &main_tsd;
    __ls_set_tsd(&main_tsd);
    /* The kernel keeps it per thread (the platform call, x3 = 3 reads it). */
    if (__ls_get_tsd() != &main_tsd) __ls_fatal("the thread's TSD base didn't stick");
    saved_argc = argc;
    saved_argv = argv;
    LS(environ) = envp ? envp : empty_env;
    if (argc > 0 && argv[0]) LS(setprogname)(argv[0]);
    uintptr_t g;
    /* getentropy fails without a hardware RNG until K10's CSPRNG (the guard
     * then keeps its constant); keep a zero byte at the bottom so a string
     * overflow can't print it. */
    if (LS(getentropy)(&g, sizeof g) == 0) LS(__stack_chk_guard) = g & ~(uintptr_t)0xff;
}

/* The initializer goes in __mod_init_func: dyld runs libSystem's first. */
__attribute__((used, section("__DATA,__mod_init_func,mod_init_funcs")))
static void (*const ls_init_ptr)(int, char **, char **, char **, const struct ls_program_vars *) = ls_init;
#else
/* Host tests start with what the test sets up. */
LS_API void LS(__ls_host_init)(int argc, char **argv, char **envp) {
    saved_argc = argc;
    saved_argv = argv;
    LS(environ) = envp ? envp : empty_env;
}
#endif
