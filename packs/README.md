# packs/

Source code for the Hub support packs (`.c2pack` files, see the K7 brief):
the parts of C2O that are not in the base image. Each pack has its own
folder; nothing here is built into the kernel (the kernel's Makefile
wildcards only look under `kernel/`).

## Folders
| Folder | What |
|---|---|
| [windows/](windows/README.md) | Windows Support: the PE parser (W0), the `nt` kernel module and our ntdll (W1); runs ARM64 console `.exe` files. |
