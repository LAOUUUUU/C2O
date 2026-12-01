/* Boot-time tests for loadable modules and support packs (K7):
 * c2o.test=module-kernel, pack-kernel, pack-shell, pack-all. Our own code.
 * Each prints "c2o: test: ..." lines for tests/boot/run.sh, or panics, and
 * checks that every page comes back (module window included). The packs
 * and the raw test module are in /share (built by the Makefile, signed
 * with the build's key). */
#include "c2o_abi.h"
#include "kernel.h"
#include "kmalloc.h"
#include "kmodule.h"
#include "ktest.h"
#include "pack.h"
#include "personality.h"
#include "pmm.h"
#include "process.h"
#include "thread.h"
#include "vfs.h"
#include "vm.h"

static uint64_t free0;

/* The first module ever loaded makes the window's page tables, which stay
 * (like the stack slots' tables): load and unload one before counting. */
static void warm_window(void) {
    static int warm;
    if (warm) return;
    void *obj;
    size_t len;
    struct kmodule *m;
    if (vfs_read_file("/", "/share/modules/pktest.o", 23, kmalloc_max(), &obj, &len) ||
        kmodule_load(obj, len, 0, 0, &m) || kmodule_unload(m))
        panic("pack test: warm-up load of pktest.o failed");
    kfree(obj);
    warm = 1;
}

static void begin(void) {
    warm_window();
    free0 = pmm_free_pages();
}
static void end(const char *name) {
    process_reap_kernel_children();
    if (process_count()) panic("pack test %s: %d processes left", name, process_count());
    if (kmodule_count() || vm_module_pages())
        panic("pack test %s: %d modules, %lu window pages left", name, kmodule_count(),
              (unsigned long)vm_module_pages());
    uint64_t now = pmm_free_pages();
    if (now != free0) panic("pack test %s: %ld pages lost", name, (long)(free0 - now));
    kprintf("c2o: test: %s: all pages back\n", name);
}

static void check(int ok, const char *what) {
    if (!ok) panic("pack test: %s", what);
}

#define S(p) (p), strlen(p)

static int spawn_pktest(const char *path, int sleep_ms) {
    static const char a400[] = "pktest\0" "400";
    static const char a0[] = "pktest";
    return sleep_ms ? process_spawn(path, a400, sizeof a400, 0) : process_spawn(path, a0, sizeof a0, 0);
}

static int wait_status(int pid) {
    int st = -1;
    check(process_wait(pid, &st, 0) == pid, "wait");
    return st;
}

/* ---- the module manager on its own, with the raw test module ---- */
static void test_module(void) {
    begin();
    void *obj;
    size_t len;
    check(vfs_read_file("/", S("/share/modules/pktest.o"), kmalloc_max(), &obj, &len) == 0, "read pktest.o");

    check(spawn_pktest("/bin/pktest", 0) == C2O_ENOEXEC, "pktest runs only with its module");
    struct kmodule *m = 0;
    check(kmodule_load(obj, len, 0, 0, &m) == 0 && m, "load pktest.o");
    check(kmodule_count() == 1 && personality_find("pktest") != 0, "personality registered");
    check(m->run[MOD_TEXT] >= MODULE_VBASE && m->run[MOD_TEXT] < MODULE_VBASE + MODULE_WINDOW, "in the window");
    check(kmodule_load(obj, len, 0, 0, 0) == C2O_EBUSY, "loaded twice");
    check(kmodule_load(obj, len, "else", 0, 0) == C2O_ENOEXEC, "a name it doesn't have");
    check(kmodule_load(obj, len, 0, MODULE_API_VERSION + 1, 0) == C2O_ENOEXEC, "an API it doesn't speak");
    kprintf("c2o: test: module pktest loaded in the window\n");

    /* A process speaking its personality holds it: no unload. */
    int pid = spawn_pktest("/bin/pktest", 400);
    check(pid > 0, "spawn pktest");
    check(kmodule_unload(m) == C2O_EBUSY, "unload while a process uses it");
    check(personality_find("pktest") != 0, "still registered after the refused unload");
    check(wait_status(pid) == 7, "pktest exit status");
    kprintf("c2o: test: module refused to unload while in use\n");

    /* exec gives the old program's personality back. */
    static const char aexec[] = "pktest\0" "exec";
    pid = process_spawn("/bin/pktest", aexec, sizeof aexec, 0);
    check(pid > 0 && wait_status(pid) == 5, "pktest exec'd hello");
    check(kmodule_unload(m) == 0, "unload");
    check(personality_find("pktest") == 0 && kmodule_count() == 0, "unregistered");
    check(spawn_pktest("/bin/pktest", 0) == C2O_ENOEXEC, "pktest can't run any more");
    check(kmodule_unload(m) == C2O_EINVAL, "unload twice");

    /* Load again (fresh window pages), and broken objects. */
    check(kmodule_load(obj, len, 0, 0, &m) == 0, "load again");
    pid = spawn_pktest("/bin/pktest", 0);
    check(pid > 0 && wait_status(pid) == 7, "run again");
    check(kmodule_unload(m) == 0, "unload again");
    uint8_t *bad = kmalloc(len);
    check(bad != 0, "kmalloc");
    memcpy(bad, obj, len);
    bad[0] = 0;
    check(kmodule_load(bad, len, 0, 0, 0) == C2O_ENOEXEC, "not ELF");
    check(kmodule_load(obj, len / 2, 0, 0, 0) == C2O_ENOEXEC, "truncated");
    kfree(bad);
    kfree(obj);
    kprintf("c2o: test: module-kernel ok\n");
    end("module-kernel");
}

/* ---- packs: install, refuse, remove ---- */
static void test_packs(void) {
    begin();
    struct c2o_stat st;
    check(pack_install("/", "/share/packs/pktest-unsigned.c2pack") == C2O_ESIG, "unsigned pack");
    check(pack_install("/", "/share/packs/pktest-otherkey.c2pack") == C2O_ESIG, "pack signed by another key");
    check(pack_install("/", "/share/packs/pktest-tampered.c2pack") == C2O_EBADPACK, "tampered pack");
    check(pack_install("/", "/bin/hello") == C2O_EBADPACK, "not a pack");
    check(pack_install("/", "/share/packs/nope.c2pack") == C2O_ENOENT, "no such file");
    check(pack_install("/", "/share/packs") == C2O_EBADPACK, "a directory");
    check(pack_install("/", "/share/packs/pkwrongname.c2pack") == C2O_EBADPACK, "module name isn't the pack's");
    check(vfs_stat("/", S("/packs/pkwrongname"), &st) == C2O_ENOENT, "nothing left of pkwrongname");
    check(pack_install("/", "/share/packs/pkbadinit.c2pack") == C2O_EBADPACK, "module init fails");
    check(vfs_stat("/", S("/packs/pkbadinit"), &st) == C2O_ENOENT, "nothing left of pkbadinit");
    check(personality_find("pktest") == 0, "what a failed init registered is dropped");
    check(pack_install("/", "/share/packs/pkdep.c2pack") == C2O_ENOENT, "a dependency missing");
    check(kmodule_count() == 0, "no module from any refused pack");
    kprintf("c2o: test: unsigned, foreign-key, tampered, mismatched and failing packs refused\n");

    /* A dependency installed at too low a serial; then an upgrade after a
     * remove; a failed install records nothing. */
    check(pack_install("/", "/share/packs/pktest-1.c2pack") == 0, "install pktest 1");
    check(pack_install("/", "/share/packs/pkdep.c2pack") == C2O_ENOENT, "a dependency too old");
    check(pack_remove("pktest") == 0, "remove pktest 1");
    static struct c2o_packinfo one[PACK_MAX];   /* static: kernel frames stay under 4 KiB */
    check(pack_list(one, PACK_MAX) == 1 && one[0].serial == 1, "the failed pkdep left no record");
    check(pack_install("/", "/share/packs/pktest-2.c2pack") == 0, "install pktest 2");
    check(vfs_stat("/", S("/packs/pktest/bin/pktest"), &st) == 0 && st.type == C2O_T_FILE && st.size > 0,
          "its program");
    check(vfs_stat("/", S("/packs/pktest/share/readme.txt"), &st) == 0 && st.size > 0, "its file");
    check(vfs_stat("/", S("/packs/pktest/module.o"), &st) == C2O_ENOENT, "the module isn't a file");
    check(kmodule_count() == 1 && personality_find("pktest") != 0, "its module loaded");
    check(pack_install("/", "/share/packs/pktest-2.c2pack") == C2O_EEXIST, "installed twice");
    check(pack_install("/", "/share/packs/pktest-1.c2pack") == C2O_EEXIST, "an older one while installed");
    kprintf("c2o: test: pack pktest installed\n");

    int pid = spawn_pktest("/packs/pktest/bin/pktest", 400);
    check(pid > 0, "spawn the pack's program");
    check(pack_remove("pktest") == C2O_EBUSY, "remove while its personality is used");
    check(wait_status(pid) == 7, "the pack's program");

    static const char pc[] = "packcalls";
    pid = process_spawn("/bin/packcalls", pc, sizeof pc, 0);
    check(pid > 0 && wait_status(pid) == 0, "packcalls");
    check(pack_install("/", "/share/packs/pkdep.c2pack") == 0, "install pkdep");
    check(pack_remove("pktest") == C2O_EBUSY, "remove a pack another one needs");
    static struct c2o_packinfo info[PACK_MAX];
    int n = pack_list(info, PACK_MAX);
    check(n == 2, "two packs known");
    for (int i = 0; i < n; i++) {
        if (strcmp(info[i].name, "pktest") == 0)
            check(info[i].installed && info[i].module && info[i].serial == 2 && info[i].nfiles == 3, "pktest listed");
        else
            check(strcmp(info[i].name, "pkdep") == 0 && info[i].installed && !info[i].module && info[i].ndeps == 1,
                  "pkdep listed");
    }
    check(pack_remove("pkdep") == 0, "remove pkdep");
    check(pack_remove("pkdep") == C2O_ENOENT, "remove it twice");
    kprintf("c2o: test: remove refused while used or needed\n");

    check(pack_remove("pktest") == 0, "remove pktest");
    check(vfs_stat("/", S("/packs/pktest"), &st) == C2O_ENOENT, "its files gone");
    check(personality_find("pktest") == 0 && kmodule_count() == 0, "its module gone");
    check(pack_install("/", "/share/packs/pktest-1.c2pack") == C2O_ESTALE, "an older one after remove");
    check(pack_install("/", "/share/packs/pktest-2.c2pack") == 0, "the same one again");
    pid = spawn_pktest("/packs/pktest/bin/pktest", 0);
    check(pid > 0 && wait_status(pid) == 7, "runs after reinstall");
    check(pack_remove("pktest") == 0, "remove again");
    check(pack_remove("nope") == C2O_ENOENT, "remove an unknown pack");
    n = pack_list(info, PACK_MAX);
    check(n == 2 && !info[0].installed && !info[1].installed, "both remembered, neither installed");
    check(vfs_unlink("/", S(PACK_ROOT)) == 0, "/packs empty");
    kprintf("c2o: test: removed packs leave no files; older serials stay refused\n");
    kprintf("c2o: test: pack-kernel ok\n");
    end("pack-kernel");
}

/* ---- installs and removes racing programs that use the pack ---- */
struct stress { int id, runs, execs, refused, bad; };
static volatile int stress_done;

static int installer(void *arg) {
    struct stress *s = arg;
    for (int i = 0; i < 12; i++) {
        int r = pack_install("/", "/share/packs/pktest-2.c2pack");
        if (r && r != C2O_EEXIST) s->bad++;
        thread_sleep_ms(15);
        r = pack_remove("pktest");
        if (r && r != C2O_EBUSY && r != C2O_ENOENT) s->bad++;
        thread_sleep_ms(5);
    }
    stress_done = 1;
    return 0;
}

static int spawner(void *arg) {
    struct stress *s = arg;
    static const char a0[] = "pktest", aexec[] = "pktest\0" "exec";
    /* Until the installer is done, so programs start (and exec out of the
     * pack's personality) while it installs and removes. */
    for (int i = 0; !stress_done && i < 100000; i++) {
        int ex = (s->id + i) % 2;   /* half of them exec out of the pack's personality */
        int pid = ex ? process_spawn("/packs/pktest/bin/pktest", aexec, sizeof aexec, 0)
                     : process_spawn("/packs/pktest/bin/pktest", a0, sizeof a0, 0);
        if (pid > 0) {
            int st = -1;
            if (process_wait(pid, &st, 0) != pid || st != (ex ? 5 : 7)) s->bad++;
            s->runs++;
            s->execs += ex;
        } else if (pid == C2O_ENOENT || pid == C2O_ENOEXEC) {
            s->refused++;               /* not installed, or its module just went */
            thread_sleep_ms(1);
        } else {
            s->bad++;
        }
    }
    return 0;
}

static void test_stress(void) {
    begin();
    struct stress st[3] = { { 0, 0, 0, 0, 0 }, { 1, 0, 0, 0, 0 }, { 2, 0, 0, 0, 0 } };
    stress_done = 0;
    struct thread *t[3];
    t[0] = thread_create("installer", installer, &st[0], THREAD_ANY_CPU);
    t[1] = thread_create("spawner1", spawner, &st[1], THREAD_ANY_CPU);
    t[2] = thread_create("spawner2", spawner, &st[2], THREAD_ANY_CPU);
    for (int i = 0; i < 3; i++) check(t[i] != 0 && thread_join(t[i], 0) == 0, "stress thread");
    for (int i = 0; i < 3; i++)
        if (st[i].bad) panic("pack stress: thread %d: %d wrong answers", i, st[i].bad);
    if (st[1].runs + st[2].runs < 4 || st[1].execs + st[2].execs < 2)
        panic("pack stress: only %d programs ran (%d exec'd): nothing raced", st[1].runs + st[2].runs,
              st[1].execs + st[2].execs);
    int r = pack_remove("pktest");
    check(r == 0 || r == C2O_ENOENT, "final remove");
    struct c2o_stat s;
    check(vfs_stat("/", S("/packs/pktest"), &s) == C2O_ENOENT, "no files left");
    check(vfs_unlink("/", S(PACK_ROOT)) == 0, "/packs empty");
    kprintf("c2o: test: pack-stress: %d programs ran (%d exec'd out), %d found no pack or module\n",
            st[1].runs + st[2].runs, st[1].execs + st[2].execs, st[1].refused + st[2].refused);
    kprintf("c2o: test: pack-stress ok\n");
    end("pack-stress");
}

/* ---- the hub command in the shell ---- */
struct typing { const char *const *lines; int n; int delay_ms; };

static int typist(void *arg) {
    struct typing *ty = arg;
    for (int i = 0; i < ty->n; i++) {
        thread_sleep_ms((uint64_t)ty->delay_ms);
        for (const char *c = ty->lines[i]; *c; c++) console_input(*c);
    }
    return 0;
}

static void test_shell(void) {
    static const char *const script[] = {
        "hub list\r",
        "hub install /share/packs/pktest-2.c2pack\r",
        "hub list\r",
        "/packs/pktest/bin/pktest\r",
        "hub install /share/packs/pktest-unsigned.c2pack\r",
        "hub install /share/packs/pktest-1.c2pack\r",
        "ls /packs/pktest/bin\r",
        "hub remove pktest\r",
        "hub list\r",
        "rm /packs\r",
        "hub frobnicate\r",
        "exit\r",
    };
    warm_window();   /* so init's own page count can come out even */
    struct typing ty = { script, sizeof script / sizeof script[0], 300 };
    struct thread *t = thread_create("typist", typist, &ty, THREAD_ANY_CPU);
    check(t != 0, "typist thread");
    run_init();
    check(thread_join(t, 0) == 0, "join typist");
    kprintf("c2o: test: pack-shell ok\n");
}

/* W^X in the module window: each of these must fault (the boot case
 * expects the exception report). */
static void test_wx(const char *name) {
    void *obj;
    size_t len;
    struct kmodule *m;
    check(vfs_read_file("/", S("/share/modules/pktest.o"), kmalloc_max(), &obj, &len) == 0, "read pktest.o");
    check(kmodule_load(obj, len, 0, 0, &m) == 0, "load pktest.o");
    kprintf("c2o: test: %s\n", name);
    if (strcmp(name, "module-wx-text") == 0) *(volatile uint32_t *)(uintptr_t)m->run[MOD_TEXT] = 0;
    if (strcmp(name, "module-wx-rodata") == 0) *(volatile uint32_t *)(uintptr_t)m->run[MOD_RODATA] = 0;
    if (strcmp(name, "module-wx-data") == 0) {
        *(volatile uint32_t *)(uintptr_t)m->run[MOD_DATA] = 0xd65f03c0;   /* ret */
        ((void (*)(void))(uintptr_t)m->run[MOD_DATA])();
    }
    panic("%s: no fault", name);
}

void ktest_pack(const char *name) {
    if (strncmp(name, "module-wx-", 10) == 0) test_wx(name);
    if (strcmp(name, "module-kernel") == 0 || strcmp(name, "pack-all") == 0) test_module();
    if (strcmp(name, "pack-kernel") == 0 || strcmp(name, "pack-all") == 0) test_packs();
    if (strcmp(name, "pack-shell") == 0) test_shell();
    if (strcmp(name, "pack-stress") == 0) test_stress();
    if (strcmp(name, "pack-all") == 0) kprintf("c2o: test: pack-all ok\n");
}
