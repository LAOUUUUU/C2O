/* The initial file system archive (build/initfs.img, made by
 * tools/mkinitfs.py from the user programs and rootfs/), read-only in the
 * kernel image. vfs_init unpacks it into the root ramfs. */
    .section .rodata.initfs, "a"
    .balign 16
    .globl initfs_start
initfs_start:
    .incbin "build/initfs.img"
    .globl initfs_end
initfs_end:
