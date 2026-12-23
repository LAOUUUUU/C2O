/* G5 boot-case program (decision 025): the rules of /dev/display0 and
 * /dev/input/N seen from user space.
 *
 *   g5test calls    devctl's checks: bad fds, non-devices, lengths, bad
 *                   pointers, MAP + mmap + FLUSH, ESTALE, WAIT, input reads
 *   g5test second   a second opener is refused: in this process, in a child,
 *                   through a dup (the device stays claimed until the last fd)
 *   g5test kill     /bin/paint owns the screen; killing it gives it back
 *   g5test crash    /bin/paint -crash faults; the screen comes back
 *   g5test child-busy   (spawned by "second") must see C2O_EBUSY
 * Each part prints "c2o: user: g5test: ... ok" or a FAIL line.
 * Our own code. */
#include "c2o.h"

#define NAME "g5test"

static void ok(const char *what) {
    print("c2o: user: g5test: ");
    print(what);
    print(" ok\n");
    print_flush();
}

static void expect(long got, long want, const char *what) {
    if (got != want) fail(NAME, what, got);
}

static long open_display(void) { return sys_open(P("/dev/display0"), C2O_O_READ | C2O_O_WRITE); }

static void calls(void) {
    struct c2o_display_info info;
    expect(sys_devctl(99, C2O_DEVCTL_DISPLAY_INFO, &info, sizeof info), C2O_EBADF, "devctl on a closed fd");
    long con = sys_open(P("/dev/console"), C2O_O_READ);
    expect(sys_devctl(con, C2O_DEVCTL_DISPLAY_INFO, &info, sizeof info), C2O_ENOSYS, "a display op on the console");
    sys_close(con);
    long d = open_display();
    if (d < 0) fail(NAME, "open /dev/display0", d);
    expect(sys_devctl(d, C2O_DEVCTL_DISPLAY_INFO, &info, sizeof info), 0, "INFO");
    if (info.width < 16 || info.height < 16 || info.format != C2O_DISPLAY_XRGB8888 || !info.name[0])
        fail(NAME, "INFO's answer", info.width);
    expect(sys_devctl(d, C2O_DEVCTL_DISPLAY_INFO, &info, sizeof info - 4), C2O_EINVAL, "INFO, short");
    expect(sys_devctl(d, C2O_DEVCTL_DISPLAY_INFO, (void *)8, sizeof info), C2O_EFAULT, "INFO, bad pointer");
    expect(sys_devctl(d, C2O_DEVCTL_DISPLAY_INFO, &info, 4096), C2O_EINVAL, "INFO, huge length");
    expect(sys_devctl(d, 0x0177, &info, sizeof info), C2O_ENOSYS, "an unknown op");
    expect(sys_devctl(d, C2O_DEVCTL_DISPLAY_TEST_PANIC, 0, 0), C2O_ENOSYS, "TEST_PANIC unarmed");
    expect(sys_devctl(d, C2O_DEVCTL_INPUT_INFO, &info, sizeof info), C2O_ENOSYS, "an input op on the display");
    struct { struct c2o_display_flush h; struct c2o_rect r[2]; } fl = { { info.generation, 0 }, { { 0 } } };
    expect(sys_devctl(d, C2O_DEVCTL_DISPLAY_FLUSH, &fl, 8), C2O_EINVAL, "FLUSH before MAP");
    /* A bad pointer for MAP's answer leaves no fd behind. */
    struct c2o_display_map m;
    expect(sys_devctl(d, C2O_DEVCTL_DISPLAY_MAP, (void *)8, sizeof m), C2O_EFAULT, "MAP, bad pointer");
    /* Readable but not writable: refused before an fd is made. */
    long ro = sys_mmap(0, 4096, C2O_PROT_READ, C2O_MAP_ANON, -1, 0);
    if (ro < 0) fail(NAME, "mmap a read-only page", ro);
    expect(sys_devctl(d, C2O_DEVCTL_DISPLAY_MAP, (void *)ro, sizeof m), C2O_EFAULT, "MAP, read-only answer");
    sys_munmap((uint64_t)ro, 4096);
    long r = sys_devctl(d, C2O_DEVCTL_DISPLAY_MAP, &m, sizeof m);
    if (r != d + 1 || m.fd != r) fail(NAME, "MAP's fd is the next free one", r);
    if (m.width != info.width || m.height != info.height || m.stride != info.width * 4 ||
        m.bytes < (uint64_t)m.stride * m.height || m.generation != info.generation)
        fail(NAME, "MAP's answer", (long)m.bytes);
    struct c2o_stat st;
    expect(sys_fstat(m.fd, &st), 0, "fstat of the buffer");
    if (st.type != C2O_T_SHM || st.size != m.bytes) fail(NAME, "the buffer is a shared-memory object", st.type);
    long a = sys_mmap(0, m.bytes, C2O_PROT_READ | C2O_PROT_WRITE, C2O_MAP_SHARED, m.fd, 0);
    if (a < 0) fail(NAME, "mmap of the buffer", a);
    uint32_t *px = (uint32_t *)a;
    for (uint32_t y = 0; y < m.height; y++)
        for (uint32_t x = 0; x < m.width; x++) px[y * (m.stride / 4) + x] = (x * 255 / m.width) << 16 | (y * 255 / m.height) << 8 | 0x40;
    expect(sys_devctl(d, C2O_DEVCTL_DISPLAY_FLUSH, &fl, 8), 0, "FLUSH everything");
    fl.h.count = 2;
    fl.r[0] = (struct c2o_rect){ 10, 10, 100, 50 };
    fl.r[1] = (struct c2o_rect){ m.width - 5, m.height - 5, 100, 100 };   /* clipped */
    expect(sys_devctl(d, C2O_DEVCTL_DISPLAY_FLUSH, &fl, sizeof fl), 0, "FLUSH two rectangles");
    expect(sys_devctl(d, C2O_DEVCTL_DISPLAY_FLUSH, &fl, sizeof fl - 1), C2O_EINVAL, "FLUSH, a length that isn't 8 + 16n");
    fl.h.count = 65;
    expect(sys_devctl(d, C2O_DEVCTL_DISPLAY_FLUSH, &fl, 8 + 65 * 16), C2O_EINVAL, "FLUSH, 65 rectangles");
    fl.h.count = 2;
    fl.h.generation = m.generation + 1;
    expect(sys_devctl(d, C2O_DEVCTL_DISPLAY_FLUSH, &fl, sizeof fl), C2O_ESTALE, "FLUSH, another generation");
    /* A second MAP in the same generation: the same object. */
    struct c2o_display_map m2;
    r = sys_devctl(d, C2O_DEVCTL_DISPLAY_MAP, &m2, sizeof m2);
    struct c2o_stat st2;
    sys_fstat(m2.fd, &st2);
    if (r < 0 || st2.ino != st.ino) fail(NAME, "a second MAP gives the same buffer", r);
    sys_close(m2.fd);
    /* WAIT: frames go forward, about 60 a second. */
    struct c2o_display_wait w0, w1;
    expect(sys_devctl(d, C2O_DEVCTL_DISPLAY_WAIT, &w0, sizeof w0), 0, "WAIT");
    for (int i = 0; i < 5; i++) expect(sys_devctl(d, C2O_DEVCTL_DISPLAY_WAIT, &w1, sizeof w1), 0, "WAIT again");
    if (w1.frame < w0.frame + 5 || w1.time_ns <= w0.time_ns) fail(NAME, "WAIT's frames go forward", (long)(w1.frame - w0.frame));
    if (w0.generation != info.generation) fail(NAME, "WAIT tells the generation", w0.generation);
    expect(sys_devctl(d, C2O_DEVCTL_DISPLAY_WAIT, &w1, sizeof w1 + 1), C2O_EINVAL, "WAIT, long");
    /* Closing the display while the buffer is still mapped: the mapping stays usable. */
    sys_close(m.fd);
    sys_close(d);
    px[0] = 1;
    sys_munmap((uint64_t)a, m.bytes);
    ok("devctl calls on the display");

    /* Input: info, flags, whole events only, non-blocking reads. */
    long in = sys_open(P("/dev/input/0"), C2O_O_READ | C2O_O_WRITE);
    if (in < 0) fail(NAME, "open /dev/input/0", in);
    struct c2o_input_info ii;
    expect(sys_devctl(in, C2O_DEVCTL_INPUT_INFO, &ii, sizeof ii), 0, "INPUT_INFO");
    if (!ii.name[0] || !ii.kinds || ii.flags) fail(NAME, "INPUT_INFO's answer", ii.kinds);
    uint32_t f = 7;
    expect(sys_devctl(in, C2O_DEVCTL_INPUT_SET_FLAGS, &f, 4), C2O_EINVAL, "SET_FLAGS, unknown bits");
    f = C2O_INPUT_NONBLOCK;
    expect(sys_devctl(in, C2O_DEVCTL_INPUT_SET_FLAGS, &f, 4), 0, "SET_FLAGS");
    expect(sys_devctl(in, C2O_DEVCTL_INPUT_INFO, &ii, sizeof ii), 0, "INPUT_INFO again");
    if (ii.flags != C2O_INPUT_NONBLOCK) fail(NAME, "the flags show", ii.flags);
    struct c2o_input_event ev[4];
    expect(sys_read(in, ev, 23), C2O_EINVAL, "a read under one event");
    expect(sys_read(in, ev, sizeof ev), 0, "a non-blocking read with nothing queued");
    expect(sys_devctl(in, C2O_DEVCTL_DISPLAY_INFO, &info, sizeof info), C2O_ENOSYS, "a display op on input");
    sys_close(in);
    ok("devctl calls on input");
}

static void second(void) {
    expect(sys_open(P("/dev/display0"), C2O_O_READ), C2O_EINVAL, "a read-only open of the display");
    expect(sys_open(P("/dev/input/0"), C2O_O_READ), C2O_EINVAL, "a read-only open of an input device");
    long d = open_display();
    if (d < 0) fail(NAME, "open /dev/display0", d);
    expect(open_display(), C2O_EBUSY, "a second open in the same process");
    const char *const argv[] = { "g5test", "child-busy", 0 };
    long pid = spawnv("/bin/g5test", argv);
    if (pid < 0) fail(NAME, "spawn", pid);
    int status = -1;
    expect(sys_wait(pid, &status, 0), pid, "wait");
    expect(status, 0, "the child saw C2O_EBUSY");
    /* A dup keeps it claimed; the last close gives it back. */
    long d2 = sys_dup2(d, -1);
    sys_close(d);
    expect(open_display(), C2O_EBUSY, "an open while a dup is left");
    sys_close(d2);
    d = open_display();
    if (d < 0) fail(NAME, "open after the last fd closed", d);
    sys_close(d);
    /* Input devices too. */
    long in = sys_open(P("/dev/input/0"), C2O_O_READ | C2O_O_WRITE);
    if (in < 0) fail(NAME, "open /dev/input/0", in);
    expect(sys_open(P("/dev/input/0"), C2O_O_READ | C2O_O_WRITE), C2O_EBUSY, "a second open of /dev/input/0");
    sys_close(in);
    in = sys_open(P("/dev/input/0"), C2O_O_READ | C2O_O_WRITE);
    if (in < 0) fail(NAME, "open /dev/input/0 again", in);
    sys_close(in);
    ok("second opener refused");
}

static void child_busy(void) {
    expect(open_display(), C2O_EBUSY, "an open from another process");
    expect(sys_open(P("/dev/display0"), C2O_O_READ), C2O_EINVAL, "a read-only open never claims");
}

/* Spawn paint with args, wait until it owns the screen. */
static long paint_owning(const char *const *argv) {
    long pid = spawnv("/bin/paint", argv);
    if (pid < 0) fail(NAME, "spawn paint", pid);
    for (int i = 0; i < 500; i++) {
        long d = open_display();
        if (d == C2O_EBUSY) return pid;
        if (d >= 0) sys_close(d);
        sys_sleep_ms(10);
    }
    fail(NAME, "paint never took the screen", 0);
}

static void back(const char *how) {
    long d = open_display();
    if (d < 0) fail(NAME, how, d);
    sys_close(d);
}

static void kill_paint(void) {
    const char *const argv[] = { "paint", 0 };
    long pid = paint_owning(argv);
    sys_sleep_ms(200);                           /* it draws and paces a few frames */
    expect(sys_kill(pid, C2O_SIGKILL), 0, "kill paint");
    int status = 0;
    expect(sys_wait(pid, &status, 0), pid, "wait for paint");
    expect(status, C2O_STATUS_SIGNAL(C2O_SIGKILL), "paint's status");
    back("the screen after the kill");
    long in = sys_open(P("/dev/input/0"), C2O_O_READ | C2O_O_WRITE);
    if (in < 0) fail(NAME, "input after the kill", in);
    sys_close(in);
    ok("kill gives the screen back");
}

static void crash_paint(void) {
    const char *const argv[] = { "paint", "-crash", 0 };
    long pid = spawnv("/bin/paint", argv);
    if (pid < 0) fail(NAME, "spawn paint", pid);
    int status = 0;
    expect(sys_wait(pid, &status, 0), pid, "wait for paint");
    expect(status, C2O_STATUS_FAULT, "paint's status");
    back("the screen after the fault");
    ok("a crash gives the screen back");
}

int main(int argc, char **argv) {
    const char *what = argc >= 2 ? argv[1] : "";
    if (!strcmp(what, "calls")) calls();
    else if (!strcmp(what, "second")) second();
    else if (!strcmp(what, "child-busy")) child_busy();
    else if (!strcmp(what, "kill")) kill_paint();
    else if (!strcmp(what, "crash")) crash_paint();
    else {
        print("usage: g5test calls|second|kill|crash\n");
        return 2;
    }
    return 0;
}
