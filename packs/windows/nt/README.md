# packs/windows/nt/

The Windows Support pack's kernel module (W1): the `pe` binary format and
the `nt` personality, built into `build/win/nt.o` and signed into
`windows-support.c2pack` by [mk/win.mk](../../../mk/win.mk). How it works:
[docs/modules/nt.md](../../../docs/modules/nt.md); why:
[decision 014](../../../docs/decisions/014-nt-personality-w1.md).

## Files
| File | What |
|---|---|
| [nt_module.c](nt_module.c) | The module. Kernel services through K8's table (`services.h`). The `pe` format (load, fixup for moved images) and the `nt` personality: `exec_setup` (load ntdll, bind imports, map the PEB/TEB/parameters block), `build_stack` (x0 = PEB), `thread_start` (x18 = TEB), the dispatcher (SVCs only from ntdll's code; terminate, write, close). |
| [nt_image.h](nt_image.h), [nt_image.c](nt_image.c) | Pure image preparation shared with the host tests: bind a program's ntdll imports, find `C2oLdrStart`, UTF-8 to UTF-16, the Windows command line, build the block. No allocation, no library calls (checked under kernel flags). Tested by `tests/host/test_ntimage.c`. |
