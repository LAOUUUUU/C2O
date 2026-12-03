# K11a: external notes (shared memory prior art)

Collected 2026-12-01; facts and links only, no code copied.

Confidence tags: **[verified]** = read on the cited page; **[snippet]** = seen only in search-result text, not fetched; **[unverified]** = could not confirm from a source, needs a check before use.

## 1. macOS / XNU POSIX shm

- A second `ftruncate` on a POSIX shm object returns `EINVAL`. **[snippet]** XNU's `pshm_truncate()` rejects the call when the node is `PSHM_ALLOCATING` or `PSHM_ALLOCATED`. The XNU test `tests/testposixshm.c` reportedly asserts `EINVAL` on the second call. Source: https://opensource.apple.com/source/xnu/xnu-7195.81.3/bsd/kern/posix_shm.c.auto.html (search-indexed; direct fetch returned 404). Test: https://opensource.apple.com/source/xnu/xnu-6153.41.3/tests/testposixshm.c.auto.html
- `O_TRUNC` on `shm_open` of an already-allocated object also returns `EINVAL`. **[snippet]** Same XNU source family: https://opensource.apple.com/source/xnu/xnu-6153.61.1/bsd/kern/posix_shm.c.auto.html
- Whether `MAP_SHARED` can extend past the object size is **[unverified]**. The XNU `pshm_mmap` size check was not readable. Check `pshm_mmap` in the same file before designing on it.

## 2. Mach memory entries (macOS shared memory and Chromium)

- `mach_make_memory_entry_64` creates a named memory entry for a VM object, and `vm_map` / `mach_vm_map` maps it into a task. **[snippet]** Apple's legacy kernel programming guide describes this flow: https://developer.apple.com/library/prerelease/tvos/documentation/Darwin/Conceptual/KernelProgramming/vm/vm.html (prerelease copy, may be dated).
- Chromium's macOS `PlatformSharedMemoryRegion` creates its region with `mach_make_memory_entry_64`. **[snippet, older tags]** https://chromium.googlesource.com/chromium/src.git/+/refs/tags/69.0.3453.7/base/memory/platform_shared_memory_region_mac.cc . A later mirror shows `ConvertToReadOnly` building a read-only entry through the same call: https://cobalt.googlesource.com/cobalt/+/refs/heads/master/base/memory/platform_shared_memory_region_mac.cc (mirror; fetch returned 404).
- A 2022 Mojo commit proposes moving the macOS mapping path from `mach_vm_map` to `vm_map`, and says Mojo on iOS depends on the same region code. **[snippet]** https://chromium.googlesource.com/chromium/src/mojo/+/215c3a7cd2de645ae7f5f0027d40158c144895fa
- Which API Chromium uses on macOS **today** is **[unverified]**: the current upstream file did not fetch (404). Treat the answer as "`mach_make_memory_entry_64` plus `vm_map`/`mach_vm_map` as of the 2022 snapshots" until checked against `main`.
- Whether entry size is fixed at creation, and whether `copy=TRUE` (copy-on-write) is the common path, is **[unverified]**. The Apple reference page for `mach_make_memory_entry_64` did not fetch. The `mach_vm.defs` definitions did not fetch either. The XNU memory-entry header is the next source to read.

## 3. Windows pagefile-backed sections (`CreateFileMapping(INVALID_HANDLE_VALUE)`)

- **Size.** The maximum size is given at creation (`dwMaximumSizeHigh/Low`). Every view must lie within it. **[verified]** https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-createfilemappingw and https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-mapviewoffile
- **Mapping past the size.** Bytes beyond the maximum size are not allowed in a view, so the map fails. The MS doc states the rule; it does not name the error code. **[verified]** https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-mapviewoffile
- **Protection.** `flProtect` on the section limits the view: "All mapped views of the object must be compatible with this protection." A `PAGE_READWRITE` section allows read-only, copy-on-write, or read/write views. A stricter view on a looser section is allowed; a looser view on a stricter section is not. **[verified]** https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-createfilemappingw
- **Offset alignment.** The view offset must be a multiple of the VirtualAlloc allocation granularity, read at runtime with `GetSystemInfo`. The MS page does not state the number. 64 KiB is the commonly used value, but it is **[unverified]** from the fetched text. Read `dwAllocationGranularity` at runtime. **[verified]** https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-mapviewoffile
- **SEC_COMMIT vs SEC_RESERVE.** **[verified]** https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-createfilemappingw
  - `SEC_COMMIT` (the default when neither is given): the whole range is committed when a view is mapped. The system must have enough committable pages for the whole mapping, or `CreateFileMapping` fails. This is the charge-at-creation path.
  - `SEC_RESERVE`: pages are reserved on view mapping and committed later with `VirtualAlloc`. Committed pages cannot be decommitted with `VirtualFree`.
  - The pagefile must hold the whole mapping, or `MapViewOfFile` fails. Initial contents are zero. Source: https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-mapviewoffile
- Creation example with `INVALID_HANDLE_VALUE` and a fixed size: https://learn.microsoft.com/en-us/windows/win32/memory/creating-named-shared-memory

## 4. Linux memfd + seals (Wayland)

Seals restrict what a file descriptor's owner can do to the file. A compositor maps a client's shm pool and reads it. If the client truncates it after mapping, the compositor's reads past the new end raise SIGBUS and kill the compositor. `F_SEAL_SHRINK` forbids shrinking, and `F_SEAL_GROW` forbids growing. `F_SEAL_WRITE` forbids writes. With shrink sealed, the compositor can skip its SIGBUS handler. The fix is to check the claimed pool size against the memfd's real size, because a sealed but undersized pool still faults. **[snippet]** Libwayland MR on the size check: https://gitlab.freedesktop.org/wayland/wayland/-/merge_requests/185 . Earlier MR on unshrinkable fds: https://gitlab.freedesktop.org/wayland/wayland/merge_requests/29 . Kernel thread on sealed memfd and no-fault mmap: https://lkml.iu.edu/hypermail/linux/kernel/2104.3/02179.html

Seal definitions and the `F_ADD_SEALS` / `F_GET_SEALS` operations: https://man7.org/linux/man-pages/man2/memfd_create.2.html (names the seals and points to `fcntl(2)`) and https://man7.org/linux/man-pages/man2/fcntl.2.html (the sealing detail page was not reached; `F_ADD_SEALS(2const)` is linked from there). The exact `EBUSY` rule for `F_SEAL_WRITE` with writable shared mappings is **[unverified]** from the fetched text.

## 5. Fuchsia Zircon VMO handle rights

Give another process a read-only VMO by duplicating the handle with `ZX_RIGHT_READ` only (no `ZX_RIGHT_WRITE`) and transferring the copy. Rights can only be reduced; asking for rights the source lacks returns `ZX_ERR_INVALID_ARGS`. **[verified]** https://fuchsia.dev/reference/syscalls/handle_duplicate

Rights named on the VMO page: `ZX_RIGHT_READ`, `ZX_RIGHT_WRITE`, `ZX_RIGHT_MAP`, `ZX_RIGHT_DUPLICATE`, `ZX_RIGHT_TRANSFER`. **[snippet]** https://fuchsia.googlesource.com/zircon/+/1d0fa40b886bcff83b35c2b16544a211aeb57be7/docs/syscalls/vmo_create.md (older snapshot; the default-rights list may be stale). `zx_vmo_create_child` needs `ZX_RIGHT_DUPLICATE` and `ZX_RIGHT_READ`, so a read-only handle without `DUPLICATE` cannot make children. **[snippet]** Generated reference: https://fuchsia.googlesource.com/reference-docs/+show/4b556cea6e3b2be0f5750421b25f5f44643bfc3f/main/syscalls/vmo_create.md

## Open items before design use

- Confirm Chromium's current macOS path on `main`, and whether copy-on-write is used.
- Read XNU `pshm_mmap` for mapping past EOF, and the `mach_make_memory_entry_64` size and copy rules in the XNU memory-entry source.
- Pin the Windows allocation granularity at runtime rather than hard-coding 64 KiB.
