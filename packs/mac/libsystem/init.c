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

#ifndef LS_HOST_TEST
void __ls_set_tsd(void *base);
void *__ls_get_tsd(void);

/* argc, argv, envp, apple: as dyld passes every initializer. */
static void ls_init(int argc, char **argv, char **envp, char **apple) {
    (void)apple;
    main_tsd.self = &main_tsd;
    __ls_set_tsd(&main_tsd);
    /* The kernel keeps it per thread (the platform call, x3 = 3 reads it). */
    if (__ls_get_tsd() != &main_tsd) __ls_fatal("the thread's TSD base didn't stick");
    saved_argc = argc;
    saved_argv = argv;
    LS(environ) = envp ? envp : empty_env;
    if (argc > 0 && argv[0]) LS(setprogname)(argv[0]);
    uintptr_t g;
    /* getentropy is weak until K10's CSPRNG (docs/modules/mac-libsystem.md);
     * keep a zero byte at the bottom so a string overflow can't print it. */
    if (LS(getentropy)(&g, sizeof g) == 0) LS(__stack_chk_guard) = g & ~(uintptr_t)0xff;
}

/* The initializer goes in __mod_init_func: dyld runs libSystem's first. */
__attribute__((used, section("__DATA,__mod_init_func,mod_init_funcs")))
static void (*const ls_init_ptr)(int, char **, char **, char **) = ls_init;
#else
/* Host tests start with what the test sets up. */
LS_API void LS(__ls_host_init)(int argc, char **argv, char **envp) {
    saved_argc = argc;
    saved_argv = argv;
    LS(environ) = envp ? envp : empty_env;
}
#endif
