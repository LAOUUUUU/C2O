# tests/

Two kinds of test. Host tests compile single kernel files with the host compiler (with AddressSanitizer and UBSan) and run them on the build box. Boot tests boot the real kernel image in QEMU and check the serial output. `make test` runs both, with the module and pack tests (`make test-k7`) between them; `tools/box.sh test` does so on the box.

## Subfolders
- [host/](host/README.md): unit tests of the pure parts of the kernel, the libraries and the support packs, from the formatter and the allocators to the disk file system, the network core, the window server and the Mac and Windows code.
- [boot/](boot/README.md): QEMU boot cases.
- [fixtures/](fixtures/README.md): input files the build can't make (Mach-O programs).
