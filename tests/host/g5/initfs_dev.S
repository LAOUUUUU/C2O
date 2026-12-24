/* A tiny initfs (only /dev) for test_vfs_dev, which calls the real
 * vfs_init: the same symbols the kernel's initfs_blob.S gives. It isn't in
 * the test's arena, so the allocator refuses it when vfs_init gives it back. The archive is built by mk/g5.mk. Our own code. */
#ifdef __APPLE__
#define SYM(x) _##x
        .section __TEXT,__const
#else
#define SYM(x) x
        .section .rodata
#endif
        .globl SYM(initfs_start), SYM(initfs_end), SYM(initfs_pages_end)
        .p2align 3
SYM(initfs_start):
        .incbin INITFS_DEV_IMG
SYM(initfs_end):
SYM(initfs_pages_end):
