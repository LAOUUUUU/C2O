/* W2: loading at run time. LdrLoadDll / LdrGetProcedureAddress /
 * LdrUnloadDll / LdrGetDllHandle, reference counts, a DLL whose DllMain
 * fails, dynamic TLS, damaged images, search folders, a dependency cycle.
 * Every failed check is printed; "win: dyn ok" only if all pass. */
#include "w2lib.h"

#define DLL_NOT_FOUND 0xC0000135u
#define PROC_NOT_FOUND 0xC000007Au
#define ORD_NOT_FOUND 0xC0000138u
#define INIT_FAILED 0xC0000142u
#define BAD_IMAGE 0xC000007Bu
#define USER_DIRS 0x400u
#define DEFAULT_DIRS 0x1000u

static int fails;
static void check(int ok, const char *what, long st) {
    if (ok) return;
    struct w2_line l = { .n = 0 };
    w2_add(&l, "win: dyn FAIL "); w2_add(&l, what); w2_add(&l, " "); w2_num(&l, (uint32_t)st);
    w2_emit(&l);
    fails++;
}
typedef int (*fn)(void);
static int call(uint64_t h, const char *name, uint32_t ord) {
    uint64_t va = 0;
    long st = w2_proc(h, name, ord, &va);
    check(st == 0 && va, name ? name : "ordinal", st);
    return va ? ((fn)(uintptr_t)va)() : -1;
}

int main(void) {
    uint64_t b = 0, b2 = 0, d = 0, x = 0, va;
    long st;
    w2_say("win: dyn load b", 0, 0);
    st = w2_load("w2b", 0, &b);                          check(st == 0 && b, "load w2b", st);
    check(call(b, "b_value", 0) == 14, "b_value", 0);
    st = w2_handle("W2D.DLL", &d);                       check(st == 0 && d, "handle W2D.DLL", st);
    check(call(d, 0, 5) == 5, "d ordinal 5", 0);
    /* w2d came in only as w2b's import: unloading it changes nothing. */
    st = LdrUnloadDll(d);                                check(st == 0, "unload implicit", st);
    st = w2_handle("w2d", &x);                           check(st == 0 && x == d, "implicit stays", st);
    check(call(b, "b_value", 0) == 14, "b still works", 0);
    st = w2_load("w2b.dll", 0, &b2);                     check(st == 0 && b2 == b, "load w2b again", st);
    w2_say("win: dyn unload b once", 0, 0);
    st = LdrUnloadDll(b);                                check(st == 0, "unload 1", st);
    st = w2_handle("w2b", &x);                           check(st == 0 && x == b, "still loaded", st);
    w2_say("win: dyn unload b twice", 0, 0);
    st = LdrUnloadDll(b);                                check(st == 0, "unload 2", st);
    st = w2_handle("w2b", &x);                           check(st == (long)DLL_NOT_FOUND, "gone", st);
    st = w2_handle("w2d", &x);                           check(st == (long)DLL_NOT_FOUND, "dep gone", st);
    st = LdrUnloadDll(b);                                check(st == (long)DLL_NOT_FOUND, "unload stale", st);
    /* Not found: a DLL, a name, an ordinal. */
    st = w2_load("w2nosuch", 0, &x);                     check(st == (long)DLL_NOT_FOUND && !x, "nosuch", st);
    st = w2_load("w2d", 0, &d);                          check(st == 0, "load w2d", st);
    st = w2_proc(d, "d_nope", 0, &va);                   check(st == (long)PROC_NOT_FOUND && !va, "d_nope", st);
    st = w2_proc(d, 0, 99, &va);                         check(st == (long)ORD_NOT_FOUND, "ordinal 99", st);
    st = w2_proc(d, "D_VALUE", 0, &va);                  check(st == (long)PROC_NOT_FOUND, "names keep case", st);
    LdrUnloadDll(d);
    /* DllMain says no: attach, then detach, then gone. */
    st = w2_load("w2fail", 0, &x);                       check(st == (long)INIT_FAILED && !x, "w2fail", st);
    st = w2_handle("w2fail", &x);                        check(st == (long)DLL_NOT_FOUND, "w2fail gone", st);
    /* Damaged images and programs aren't DLLs. */
    st = w2_load("w2bad", 0, &x);                        check(st == (long)BAD_IMAGE, "w2bad", st);
    st = w2_load("/share/win/w2/w2-load.exe", 0, &x);    check(st == (long)BAD_IMAGE, "an exe", st);
    /* Dynamic TLS. */
    uint64_t t = 0;
    st = w2_load("W2TLS2", 0, &t);                       check(st == 0, "W2TLS2 (file name in lower case)", st);
    check(call(t, "t2_get", 0) == 99 && call(t, "t2_get", 0) == 100, "dynamic tls", 0);
    LdrUnloadDll(t);
    /* Forwarders through GetProcAddress: one that resolves loads w2d. */
    uint64_t f = 0;
    st = w2_load("w2fwd", 0, &f);                        check(st == 0, "w2fwd", st);
    check(call(f, "f_value", 0) == 4, "f_value", 0);
    st = w2_proc(f, "f_missing", 0, &va);                check(st == (long)PROC_NOT_FOUND, "f_missing", st);
    LdrUnloadDll(f);
    st = w2_handle("w2d", &x);                           check(st == (long)DLL_NOT_FOUND, "w2d freed with w2fwd", st);
    /* Search folders. */
    uint64_t s = 0, cookie = 0;
    struct w2_str dir;
    st = w2_load("w2sub", 0, &s);                        check(st == (long)DLL_NOT_FOUND, "w2sub hidden", st);
    st = LdrAddDllDirectory(w2_ustr(&dir, "/share/win/w2/sub/"), &cookie);
    check(st == 0 && cookie, "add dir", st);
    st = w2_load("w2sub", 0, &s);                        check(st == (long)DLL_NOT_FOUND, "default order skips it", st);
    st = w2_load("w2sub", USER_DIRS, &s);                check(st == 0, "user dirs", st);
    check(call(s, "s_value", 0) == 6, "s_value", 0);
    LdrUnloadDll(s);
    struct w2_str plist;
    w2_ustr(&plist, "/nowhere;/share/win/w2/sub");
    st = LdrLoadDll(plist.w, 0, w2_ustr(&dir, "w2sub"), &s);
    check(st == 0, "path list", st);
    LdrUnloadDll(s);
    st = LdrSetDefaultDllDirectories(0x8);               check(st != 0, "bad default flags", st);
    st = LdrSetDefaultDllDirectories(DEFAULT_DIRS);      check(st == 0, "default dirs", st);
    st = w2_load("w2sub", 0, &s);                        check(st == 0, "default now has user dirs", st);
    LdrUnloadDll(s);
    st = LdrRemoveDllDirectory(cookie);                  check(st == 0, "remove dir", st);
    st = w2_load("w2sub", 0, &s);                        check(st == (long)DLL_NOT_FOUND, "removed", st);
    /* A cycle loads (and stays loaded: a cycle keeps its own counts up). */
    uint64_t c1 = 0;
    st = w2_load("w2cyc1", 0, &c1);                      check(st == 0, "cycle", st);
    check(call(c1, "x_calls_y", 0) == 3, "x_calls_y", 0);
    /* Loads inside a load: a TLS callback and a DllMain that load DLLs. */
    uint64_t nst = 0;
    st = w2_load("w2nest", 0, &nst);                     check(st == 0, "nested load", st);
    check(call(nst, "nest_ok", 0) == 1, "nest_ok", 0);
    /* w2nest's DllMain loaded w2d itself (and never freed it): unloading
     * w2nest must leave w2d, whatever the failed inner load rolled back. */
    st = LdrUnloadDll(nst);                              check(st == 0, "unload w2nest", st);
    st = w2_handle("w2d", &x);                           check(st == 0, "w2d kept by w2nest's own load", st);
    w2_say(fails ? "win: dyn FAIL" : "win: dyn ok", 0, 0);
    return fails;
}
