# packs/windows/nt/

The Windows Support pack's kernel module (W1, W2): the `pe` binary format,
the `nt` personality, the memory calls and DLL mapping, built into `build/win/nt.o` and signed into
`windows-support.c2pack` by [mk/win.mk](../../../mk/win.mk). How it works:
[docs/modules/nt.md](../../../docs/modules/nt.md); why:
[decisions 014](../../../docs/decisions/014-nt-personality-w1.md) and
[020](../../../docs/decisions/020-dlls-and-the-ntdll-loader.md).

## Files
| File | What |
|---|---|
| [nt_module.c](nt_module.c) | The module. Kernel services through K8's table (`services.h`). The `pe` format (load, fixup for moved images: per field) and the `nt` personality: `exec_setup` (load ntdll, record both images, map the PEB/TEB/parameters block), `build_stack` (x0 = PEB), `thread_start` (x18 = TEB), the dispatcher (SVCs only from ntdll's code; terminate, write, close; W2: map image, unmap, the four memory calls, every pointer through uaccess). |
| [nt_image.h](nt_image.h), [nt_image.c](nt_image.c) | Pure image preparation shared with the host tests: find `C2oLdrStart`, UTF-8 to UTF-16, the Windows command line, build the block. No allocation, no library calls (checked under kernel flags). Tested by `tests/host/test_ntimage.c`. (Import binding moved to ntdll in W2.) |
| [nt_vm.h](nt_vm.h), [nt_vm.c](nt_vm.c) | W2. Pure: `NtAllocate/Free/Protect/QueryVirtualMemory` with Windows' rules, the per-process allocation list, and the map-image call (reserve, commit, read the file into place, relocate from a kernel copy of the table, protect). Kernel services through `struct nt_vm_ops`. Tested by `tests/host/test_ntvm.c` against a page model. |
