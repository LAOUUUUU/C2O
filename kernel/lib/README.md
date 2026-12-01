# kernel/lib/

Freestanding helper functions used by the kernel.

## Files
| File | What |
|---|---|
| [string.c](string.c) | `memset`, `memcpy`, `memmove`, `memcmp`, `strlen`, `strcmp`: the functions the compiler may emit calls to. Declared in `kernel.h`. Plain loops; the Makefile checks after linking that `string.o` does not call any of them (a loop turned into a call to itself would hang). |
