# packs/

Source code for the Hub support packs (`.c2pack` files, K7,
[decision 006](../docs/decisions/006-modules-and-packs.md)): the parts of
C2O that are not in the base image. Each pack has its own folder; nothing
here is built into the kernel (the kernel's Makefile wildcards only look
under `kernel/`). The make rules live in `mk/<pack>.mk`; packs are signed
with the build's key.

## Folders
| Folder | What |
|---|---|
| [mac/](mac/README.md) | Mac Support (`mac` pack): the Mach-O format and the Darwin personality (Mac track M1), and our dyld and libSystem for ordinary command-line programs (M2). |
| [windows/](windows/README.md) | Windows Support: the PE parser (W0), the `nt` kernel module and our ntdll (W1), DLLs (W2); runs ARM64 console `.exe` files. |
