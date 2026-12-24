/* The initial file system archive (build/initfs.img, made by
 * tools/mkinitfs.py from the user programs and rootfs/). vfs_init unpacks it
 * into the root ramfs and then gives its pages back to the allocator, so it
 * has whole pages to itself, among the read-write ones (linker.ld). */
    .section .initfs, "aw"
    .balign 4096
    .globl initfs_start
initfs_start:
    .incbin "build/initfs.img"
    .globl initfs_end
initfs_end:
    .balign 4096
    .globl initfs_pages_end
initfs_pages_end:
