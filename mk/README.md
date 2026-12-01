# mk/

Make fragments kept outside the root `Makefile`, one per area that adds
its own rules, so parallel work doesn't keep editing the same Makefile lines.

## Files
| File | What |
|---|---|
| [mac.mk](mac.mk) | Mac track M1, included by the root Makefile: `make test-mac` (host tests `test_macho`, `test_macho_darwin`), `make mac-pack` (the darwin module as one relocatable, module API 2, the native helpers, the signed `mac` pack, which development builds put in the initfs through `INITFS_EXTRA_ARGS`), `make test-mac-boot` (only the Mac boot cases; they are also part of `make test-boot`). |
| [k7.mk](k7.mk) | K7 (modules, packs, signatures). Works on its own: `tools/box.sh -f mk/k7.mk test-k7` builds the five new kernel files with the kernel's aarch64 flags and checks what they call (`k7-kcheck`), runs the ld.lld oracle (`k7-oracle`), then `test_sha512`, `test_ed25519`, `test_field`, `test_c2pack`, `test_module` and `test_mkpack.py`. About a minute on the box. Once the root Makefile has `-include mk/k7.mk` (K7 part 2), the same targets work from there. |
| [win.mk](win.mk) | Windows track (W0): the ARM64 PE test kit (`make win-kit`, into `build/win/`), the check that `pe.c` compiles with no library calls under the kernel's flags and for Windows, and `test_pe`, added to `HOST_TESTS`. Included right after `HOST_TESTS`; it sets `.DEFAULT_GOAL := all` so a bare `make` still builds the OS. |
| [panic.mk](panic.mk) | Panic QR code: the host tests (`test_qr`, `test_deflate`, `test_klog`, `test_panic`, added to `HOST_TESTS`), the macOS CoreImage oracle build from `tools/qr-oracle.swift` (skipped elsewhere), and the generated `build/gen/buildid.h` (the git commit for the report's build field). Included from the root `Makefile`. |
