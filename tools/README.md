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
| [mkpack.py](mkpack.py) | Makes and signs `.c2pack` support packs (K7, decision 006): `keygen KEY` (mode 600, never overwrites), `pubkey [--c] KEY`, `build --key --name --version --serial [--module OBJ --api N] [--lib/--file/--exec SRC:PATH] [--dep NAME:SERIAL] [--openssl] -o OUT`, `show PACK --pub HEX`, `sign-index --key KEY INDEX` (writes `INDEX.sig`). Has its own pure-Python Ed25519 (RFC 8032; not constant-time, use it on your own machine; `--openssl` signs with `openssl pkeyutl`). Refuses a key file others can read. Keys go in `keys/` (gitignored). |
| [mac/](mac/README.md) | Mac track tools: fixture builder, llvm-objdump oracle, boot-case runner, mutation checks. |
| [win/](win/README.md) | The ARM64 Windows test kit (W0): our own test programs and DLLs built with clang and lld-link, no Microsoft files; `make win-kit`. |
| [ci/](ci/README.md) | CI and privacy tools: the private-values checker (`check-private.sh`), its self-tests, the wrangler config and workflow lints, the local pre-commit/commit-msg hooks. |
| [check_image.py](check_image.py) | Run by the Makefile after each build: `check_image.py c2o.img c2o.elf`. Checks the arm64 Image header (magic, branch in `code0`, `text_offset` 0x200000, flags 0x2), that `image_size` equals `__kernel_end - __kernel_start`, and that the ELF entry is the linked start. Exits non-zero with the reasons if not. |
| [fold_table.py](fold_table.py) | K10: writes `kernel/lib/fold_table.h` (the case-folding table) from the Mac's ICU; refuses any Unicode version but 17.0, at which the table is frozen. Run once; the output is committed. |
| [mkdisk.py](mkdisk.py) | Disk lane D2: makes a raw disk image with a GPT (`mkdisk.py IMG --size 4G` = C2O's layout; `--layout test`; `--part NAME:TYPE:SIZE`; `--seed N`) and lists one (`--list IMG`). Sparse; partitions on 1 MiB boundaries. See docs/modules/disk.md. |
| [panic-decode.py](panic-decode.py) | The reference decoder for the panic QR code's URL (standard library only): `panic-decode.py URL` prints the report like the kernel's serial report; `--json` for machines, `--batch` for one URL per line. Treats input as hostile (digit, inflate and field limits). The format is in [docs/modules/panic.md](../docs/modules/panic.md). |
| [qr-oracle.swift](qr-oracle.swift) | Test oracle for the QR code, macOS only (CoreImage): decodes matrix files or a serial log, and `generate` draws CoreImage's own symbol. Built by `mk/panic.mk` into `build/`. |
