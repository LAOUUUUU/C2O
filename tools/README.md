# tools/

Scripts for building on the Linux build box, copying the image to the Mac and booting it. Builds and tests run on the box (over SSH), never on the Mac. The box address and key are set in `box.conf`, which is not committed.

## Files
| File | What |
|---|---|
| [box.sh](box.sh) | `tools/box.sh [make targets]` (default: `all`). Reads `box.conf`, rsyncs the repo to the box (leaving out `.git`, `build`, `dist`, `box.conf`, `node_modules`, `.wrangler`) and runs `nice -n 10 make ...` there. `tools/box.sh test` runs the host and boot tests. `C2O_BOX_WORK` picks the work folder, so parallel sessions don't collide. |
| [box.conf.example](box.conf.example) | Template for `box.conf`: `C2O_BOX_HOST`, `C2O_BOX_KEY`, optional `C2O_BOX_WORK`. Copy it and fill it in; never commit the real one or the box address. |
| [fetch-build.sh](fetch-build.sh) | Copies `build/c2o.img` and `build/c2o.elf` from the box to `build/` here. |
| [run-mac.sh](run-mac.sh) | Boots `build/c2o.img` in QEMU on the Mac. Options: `--hvf` (Apple's hypervisor, real CPU), `--el2` (start at EL2), `--smp N` (default 4), `--mem M` (default 512M), `--append ARGS` (kernel command line, e.g. `c2o.test=threads`). Needs `brew install qemu`. |
| [mkinitfs.py](mkinitfs.py) | Builds the initial file system archive (format in `kernel/include/initfs.h`): `mkinitfs.py OUT dir:NAME file:NAME=SOURCE ...`, parents before what's inside them. The Makefile runs it for `build/initfs.img` (/bin with every user program, /dev, /etc from `rootfs/etc`, /tmp). |
| [win/](win/README.md) | The ARM64 Windows test kit (W0): our own test programs and DLLs built with clang and lld-link, no Microsoft files; `make win-kit`. |
| [check_image.py](check_image.py) | Run by the Makefile after each build: `check_image.py c2o.img c2o.elf`. Checks the arm64 Image header (magic, branch in `code0`, `text_offset` 0x200000, flags 0x2), that `image_size` equals `__kernel_end - __kernel_start`, and that the ELF entry is the linked start. Exits non-zero with the reasons if not. |
