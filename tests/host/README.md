# tests/host/

Unit tests for kernel code that has no hardware dependency. Each test is one program with a `main`, built by the root `Makefile` from the test file plus the kernel source it covers, and run by `make test-host`. They use the `CHECK` macros from `check.h` and print `name: N checks, M failed`.

## Files
| File | What |
|---|---|
| [check.h](check.h) | The helpers: `CHECK(cond)`, `CHECK_STR(got, want)`, `CHECK_DONE(name)` (prints the count and returns non-zero on failure). |
| [test_kfmt.c](test_kfmt.c) | `kernel/core/kfmt.c`: every conversion and flag, edge cases found in review, widths clamped to 4096, truncation always terminated and returning the full length, unknown conversions printed as themselves. |
| [test_fdt.c](test_fdt.c) | `kernel/core/fdt.c`, against QEMU virt's own DTB (dumped by `make`) and damaged copies. Covers UART, memory, PSCI, four CPUs, GICv3 `reg`, interrupt entries, interrupt parent, `/memreserve/` (including a hand-built blob), refused bad headers, truncated trees in an exact-size buffer, random damage (ASan watching), and CPU ids. |
| [test_pmm.c](test_pmm.c) | `kernel/mm/pmm.c` on a malloc'd arena. Exact free counts with reserved pieces, alignment of every order, exhausting RAM page by page, merging back to 4 MiB, refused bad frees, 20,000 random operations with block contents checked, two RAM ranges with a hole, ranges wrapping past 2^64, held-back RAM, nothing-usable cases. |
| [test_pgtable.c](test_pgtable.c) | `kernel/mm/pgtable.c` (with `pmm.c` supplying table pages). Each permission set, W^X and Device+X refused, repeat mappings, unaligned requests, 2 MiB blocks and edges, raw descriptors checked against hand-computed values, non-canonical addresses, `pt_unmap`, user pages (descriptors by hand, W^X, no user device pages), `pt_free` with and without leaves, and running out of table memory. |
| [test_elf.c](test_elf.c) | `kernel/core/elf.c`, `binfmt.c`, `personality.c`: a hand-built good image, probe answers, every load error code, personality notes (other owners, conflicts, bad sizes), the format and personality registries, the real `build/user/hello.elf`, and 300,000 mutated images under ASan/UBSan, each accepted one checked against the rules the process code relies on. |
| [test_uaccess.c](test_uaccess.c) | `kernel/mm/uaccess.c`: read/write permissions, holes, kernel-only pages, the kernel half, wrap-around, `USER_TOP`, copies across a page boundary, nothing copied on a bad range. |
| [test_runq.c](test_runq.c) | `kernel/core/runq.c`: round-robin order, CPU pinning, removal of queued and unqueued nodes, and the sleep queue (due nodes in deadline order, the rest kept). |
| [test_sync.c](test_sync.c) | `ticket.h`, `kernel/core/lockrank.c` and `gic_sgi.h`: FIFO fairness under four pthreads, 16-bit counter wrap, rank violations and too-deep nesting, out-of-order release, and the SGI register value for a known MPIDR. |
