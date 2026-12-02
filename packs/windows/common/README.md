# packs/windows/common/

Code shared by the Windows Support pack's kernel module and its user-space
ntdll. It must compile in both places, so it allocates nothing and calls no
library function.

## Files
| File | What |
|---|---|
| [pe.h](pe.h) | The PE32+ parser's interface: the two views (file and image view), `struct pe_image`, the error codes, and the walkers for relocations, imports, delay-loads, exports, TLS and `.pdata`. |
| [pe.c](pe.c) | The parser (W2 added `pe_parse_head`, the one-field-at-a-time relocation walk and `pe_movable`). Written from Microsoft's "PE Format" and "ARM64 exception handling" pages. Rules and tests: [docs/modules/pe.md](../../../docs/modules/pe.md); why: [decision 007](../../../docs/decisions/007-pe-parser-and-test-kit.md). Tested by `tests/host/test_pe.c`. |
| [nt_layout.h](nt_layout.h) | W1. The PEB, TEB, `RTL_USER_PROCESS_PARAMETERS` and `UNICODE_STRING` at Windows' 64-bit offsets (static asserts), the console handles 0x10/0x14/0x18. |
| [ntcall.h](ntcall.h) | W1, W2. The private call table between our ntdll and the `nt` module: gate `svc #0x4E`, numbers in x8, `NT_ABI_VERSION`, the NTSTATUS values used ([MS-ERREF]). Assembly includes it too. |
