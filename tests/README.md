# tests/

Two kinds of test. Host tests compile single kernel files with the host compiler (with AddressSanitizer and UBSan) and run them on the build box. Boot tests boot the real kernel image in QEMU and check the serial output. `make test` runs both; `tools/box.sh test` does so on the box.

## Subfolders
- [host/](host/README.md): unit tests of the pure parts (formatter, device tree, allocator, page tables, queues, locks, ELF loader and registries, user memory access).
- [boot/](boot/README.md): QEMU boot cases.
