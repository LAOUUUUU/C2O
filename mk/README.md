# mk/

Make fragments kept outside the root `Makefile`, one per area that adds
its own rules, so parallel work doesn't keep editing the same Makefile lines.

## Files
| File | What |
|---|---|
| [k7.mk](k7.mk) | K7 (modules, packs, signatures). Works on its own: `tools/box.sh -f mk/k7.mk test-k7` builds the five new kernel files with the kernel's aarch64 flags and checks what they call (`k7-kcheck`), runs the ld.lld oracle (`k7-oracle`), then `test_sha512`, `test_ed25519`, `test_field`, `test_c2pack`, `test_module` and `test_mkpack.py`. About a minute on the box. Once the root Makefile has `-include mk/k7.mk` (K7 part 2), the same targets work from there. |
| [win.mk](win.mk) | Windows track (W0): the ARM64 PE test kit (`make win-kit`, into `build/win/`), the check that `pe.c` compiles with no library calls under the kernel's flags and for Windows, and `test_pe`, added to `HOST_TESTS`. Included right after `HOST_TESTS`; it sets `.DEFAULT_GOAL := all` so a bare `make` still builds the OS. |
| [gfx.mk](gfx.mk) | G6 (c2o-gfx). `make -f mk/gfx.mk test-gfx` builds and runs the five gfx host tests under ASan/UBSan and checks the library compiles freestanding for C2O user space (only `memset` and `memcpy` called); `bench-gfx` prints the speed table; `gfx-goldens` writes the golden scenes as PPM. Once the root Makefile has `include mk/gfx.mk` after `HOST_TESTS`, the tests join `make test-host`. |
