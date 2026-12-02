# tests/

Two kinds of test. Host tests compile single kernel files with the host compiler (with AddressSanitizer and UBSan) and run them on the build box. Boot tests boot the real kernel image in QEMU and check the serial output. `make test` runs both; `tools/box.sh test` does so on the box.

## Subfolders
- [host/](host/README.md): unit tests of the pure parts (formatter, device tree, allocators, page tables, queues, locks, ELF loader and registries, user memory access, paths, the initial archive, the line discipline, the VFS and ramfs).
- [boot/](boot/README.md): QEMU boot cases.
- [fixtures/](fixtures/README.md): input files the build can't make (Mach-O programs).
