/* Disk lane D1 (decision 027): /dev/vd0 from a program. Our own code.
 *   disktest       a writable disk: info, size, seek, whole-block reads and
 *                  writes at 8 MiB, the alignment and end-of-device rules,
 *                  flush, unknown devctl ops
 *   disktest ro    a read-only disk: writes are EROFS, reads work */
#include "c2o.h"

#define N "disktest"
#define AT (8ull << 20)          /* clear of what the kernel test writes */

static uint8_t buf[65536], back[65536];

static void pattern(uint8_t *p, uint64_t n, uint64_t seed) {
    for (uint64_t i = 0; i < n; i++) p[i] = (uint8_t)((i * 131 + seed * 7 + (i >> 9)) ^ (seed >> 3));
}

/* Reads of a block device may come back short (28 KiB per call): loop. */
static long read_all(long fd, uint8_t *p, uint64_t n) {
    uint64_t done = 0;
    while (done < n) {
        long r = sys_read(fd, p + done, n - done);
        if (r < 0) return done ? (long)done : r;
        if (r == 0) break;
        done += (uint64_t)r;
    }
    return (long)done;
}

static void at(long fd, uint64_t off) {
    if (sys_seek(fd, (long)off, C2O_SEEK_SET) != (long)off) fail(N, "seek", (long)off);
}

int main(int argc, char **argv) {
    int ro = argc > 1 && !strcmp(argv[1], "ro");
    long fd = sys_open(P("/dev/vd0"), C2O_O_READ | C2O_O_WRITE);
    if (fd < 0) fail(N, "open /dev/vd0", fd);

    struct c2o_blk_info info;
    long r = sys_devctl(fd, C2O_DEVCTL_BLK_INFO, &info, sizeof info);
    if (r) fail(N, "info", r);
    if (info.block_size != 512 || info.bytes < (16ull << 20) || info.max_io < 4096 || info.index != 0)
        fail(N, "info values", (long)info.bytes);
    if (strcmp(info.name, "virtio-blk")) fail(N, "info name", 0);
    if (!!(info.flags & C2O_BLK_RDONLY) != ro) fail(N, "info read-only flag", info.flags);
    if (sys_devctl(fd, C2O_DEVCTL_BLK_INFO, &info, sizeof info - 1) != C2O_EINVAL) fail(N, "info short len", 0);
    if (sys_devctl(fd, C2O_DEVCTL_BLK_FLUSH, &info, 4) != C2O_EINVAL) fail(N, "flush with a len", 0);
    if (sys_devctl(fd, 0x0399, 0, 0) != C2O_ENOSYS) fail(N, "unknown op", 0);
    if (sys_devctl(fd, C2O_DEVCTL_DISPLAY_INFO, 0, 0) != C2O_ENOSYS) fail(N, "display op", 0);

    struct c2o_statx st;
    if ((r = sys_fstatx(fd, &st)) || st.type != C2O_T_DEV || st.size != info.bytes || st.mode != 0600)
        fail(N, "fstatx", r);
    if (sys_seek(fd, 0, C2O_SEEK_END) != (long)info.bytes) fail(N, "seek to the end", 0);

    if (ro) {
        at(fd, 0);
        if ((r = sys_read(fd, buf, 4096)) != 4096) fail(N, "read", r);
        at(fd, 0);
        if ((r = sys_write(fd, buf, 512)) != C2O_EROFS) fail(N, "write on a read-only disk", r);
        if ((r = sys_devctl(fd, C2O_DEVCTL_BLK_FLUSH, 0, 0)) != 0) fail(N, "flush on a read-only disk", r);
        sys_close(fd);
        print("c2o: user: disktest: read-only disk: info, reads, EROFS on write ok\n");
        return 0;
    }

    /* Round trips of several sizes, each read back whole. */
    static const uint64_t sizes[] = { 512, 4096, 4608, 65536, 1024 * 33 };
    for (unsigned k = 0; k < sizeof sizes / sizeof sizes[0]; k++) {
        pattern(buf, sizes[k], k + 1);
        at(fd, AT + k * 65536);
        if ((r = sys_write(fd, buf, sizes[k])) != (long)sizes[k]) fail(N, "write", r);
        if (sys_seek(fd, 0, C2O_SEEK_CUR) != (long)(AT + k * 65536 + sizes[k])) fail(N, "offset after write", 0);
        memset(back, 0, sizeof back);
        at(fd, AT + k * 65536);
        if ((r = read_all(fd, back, sizes[k])) != (long)sizes[k]) fail(N, "read", r);
        if (memcmp(buf, back, sizes[k])) fail(N, "data back", (long)sizes[k]);
    }
    if ((r = sys_devctl(fd, C2O_DEVCTL_BLK_FLUSH, 0, 0)) != 0) fail(N, "flush", r);

    /* One read call moves at most 28 KiB (whole blocks); a write moves it all. */
    at(fd, AT);
    if ((r = sys_read(fd, back, 65536)) != 28 * 1024) fail(N, "one read's size", r);

    /* Whole blocks only. */
    at(fd, AT + 1);
    if ((r = sys_read(fd, buf, 512)) != C2O_EINVAL) fail(N, "unaligned offset", r);
    at(fd, AT);
    if ((r = sys_read(fd, buf, 100)) != C2O_EINVAL) fail(N, "partial block", r);
    if ((r = sys_write(fd, buf, 513)) != C2O_EINVAL) fail(N, "partial block write", r);

    /* The end of the device. */
    at(fd, info.bytes - 512);
    if ((r = sys_read(fd, back, 4096)) != 512) fail(N, "read clamped at the end", r);
    if ((r = sys_read(fd, back, 512)) != 0) fail(N, "read at the end", r);
    if ((r = sys_write(fd, buf, 512)) != C2O_ENOSPC) fail(N, "write at the end", r);
    at(fd, info.bytes - 512);
    pattern(buf, 1024, 9);
    if ((r = sys_write(fd, buf, 1024)) != 512) fail(N, "write clamped at the end", r);
    at(fd, info.bytes - 512);
    if ((r = sys_read(fd, back, 512)) != 512 || memcmp(buf, back, 512)) fail(N, "last sector back", r);

    /* A bad buffer: nothing moves, EFAULT. */
    at(fd, AT);
    if ((r = sys_read(fd, (void *)0x10, 512)) != C2O_EFAULT) fail(N, "bad buffer", r);

    /* Read-only and write-only opens. */
    long rfd = sys_open(P("/dev/vd0"), C2O_O_READ);
    if (rfd < 0) fail(N, "read-only open", rfd);
    if ((r = sys_write(rfd, buf, 512)) != C2O_EBADF) fail(N, "write on a read-only fd", r);
    sys_close(rfd);
    sys_close(fd);
    print("c2o: user: disktest: info, seek, round trips, whole blocks, the end, flush ok\n");
    return 0;
}
