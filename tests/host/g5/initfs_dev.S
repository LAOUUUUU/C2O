/* A tiny initfs (only /dev) for test_vfs_dev, which calls the real
 * vfs_init: the same initfs_start/initfs_end symbols the kernel's
 * initfs_blob.S gives. The archive is built by mk/g5.mk. Our own code. */
#ifdef __APPLE__
#define SYM(x) _##x
        .section __TEXT,__const
#else
#define SYM(x) x
        .section .rodata
#endif
        .globl SYM(initfs_start), SYM(initfs_end)
        .p2align 3
SYM(initfs_start):
        .incbin INITFS_DEV_IMG
SYM(initfs_end):
