# mk/

Make fragments the root `Makefile` includes, one per area that adds its
own rules, so parallel work doesn't keep editing the same Makefile lines.

## Files
| File | What |
|---|---|
| [win.mk](win.mk) | Windows track (W0): the ARM64 PE test kit (`make win-kit`, into `build/win/`), the check that `pe.c` compiles with no library calls under the kernel's flags and for Windows, and `test_pe`, added to `HOST_TESTS`. Included right after `HOST_TESTS`; it sets `.DEFAULT_GOAL := all` so a bare `make` still builds the OS. |
