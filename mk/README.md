# mk/

Make fragments kept outside the root `Makefile`, one per area that adds
its own rules, so parallel work doesn't keep editing the same Makefile lines.

## Files
| File | What |
|---|---|
| [mac.mk](mac.mk) | Mac track M1, included by the root Makefile: `make test-mac` (host tests `test_macho`, `test_macho_darwin`), `make mac-pack` (the darwin module as one relocatable, module API 2, the native helpers, the signed `mac` pack, which development builds put in the initfs through `INITFS_EXTRA_ARGS`), `make test-mac-boot` (only the Mac boot cases; they are also part of `make test-boot`). |
| [k7.mk](k7.mk) | K7 (modules, packs, signatures). Works on its own: `tools/box.sh -f mk/k7.mk test-k7` builds the five new kernel files with the kernel's aarch64 flags and checks what they call (`k7-kcheck`), runs the ld.lld oracle (`k7-oracle`), then `test_sha512`, `test_ed25519`, `test_field`, `test_c2pack`, `test_module` and `test_mkpack.py`. About a minute on the box. Once the root Makefile has `-include mk/k7.mk` (K7 part 2), the same targets work from there. |
| [win.mk](win.mk) | Windows track (W0, W1): the ARM64 PE test kit (`make win-kit`, into `build/win/`), the check that `pe.c` and `nt_image.c` compile with no library calls under the kernel's flags (and `pe.c` for Windows), `test_pe` and `test_ntimage`, added to `HOST_TESTS`; W1: ntdll, the W1 programs and damaged images (`make win-w1`), the `nt` module and the signed `windows-support.c2pack` (`--api 2`), and, in dev-key builds, the pack and programs in the initfs (`/share/packs`, `/share/win/w1`). Included right after `HOST_TESTS`; it sets `.DEFAULT_GOAL := all` so a bare `make` still builds the OS. |
| [panic.mk](panic.mk) | Panic QR code: the host tests (`test_qr`, `test_deflate`, `test_klog`, `test_panic`, added to `HOST_TESTS`), the macOS CoreImage oracle build from `tools/qr-oracle.swift` (skipped elsewhere), and the generated `build/gen/buildid.h` (the git commit for the report's build field). Included from the root `Makefile`. |
| [k11b.mk](k11b.mk) | K11b: the host tests `test_timerst` and `test_chan`, added to `HOST_TESTS`. Included from the root `Makefile`. |
| [k11a.mk](k11a.mk) | K11a (shared memory): the host test `test_shm` (`kernel/mm/shm.c`), added to `HOST_TESTS`. Included from the root `Makefile`. |
| [k9.mk](k9.mk) | K9 (threads, signals, pipes): the host tests `test_sigstate` (`kernel/core/sigstate.c`) and `test_pipebuf` (`kernel/fs/pipebuf.c`), added to `HOST_TESTS`. Included from the root `Makefile`. |
| [gfx.mk](gfx.mk) | G6 (c2o-gfx). `make -f mk/gfx.mk test-gfx` builds and runs the five gfx host tests under ASan/UBSan and checks the library compiles freestanding for C2O user space (only `memset` and `memcpy` called); `bench-gfx` prints the speed table; `gfx-goldens` writes the golden scenes as PPM. The root Makefile includes it after `HOST_TESTS`, so the tests also run in `make test-host`. |
| [display.mk](display.mk) | G1-G3: the host tests of the display, fw_cfg, virtqueue, virtio-gpu and input code (C++ sources built with `clang++` under ASan/UBSan) added to `HOST_TESTS`; `display-goldens` (the host frames against `tests/boot/display/goldens`); `test-display-boot` (the display and input boot cases alone); G4: `test_console`, `console_replay` and the CoreImage panic-screen decoder `screen-qr` (macOS). |
| [g5.mk](g5.mk) | G5: host tests `test_devctl` and `test_vfs_dev` (added to `HOST_TESTS`), `/bin/paint` (built with c2o-gfx's flags) and `/bin/g5test` in the initfs (`INITFS_EXTRA_ARGS`), `paint_replay`, `g5-goldens` (also run by `test-boot`), `test-g5-boot`, `test-g5-host`. Included after `mk/k11a.mk`. |
| [disk.mk](disk.mk) | Disk lane: the host test `test_vblk` for the pure parts of `kernel/blk/`. |
