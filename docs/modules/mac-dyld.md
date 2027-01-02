# c2o-dyld and libSystem v0 (Mac track M2)

M2 runs **ordinary Mac programs**: the `LC_MAIN` programs Xcode builds,
which ask for `/usr/lib/dyld` and link `/usr/lib/libSystem.B.dylib`. Both
of those are ours, written from the public Mach-O format and the C
standard, and shipped in the signed `mac` pack. The kernel side (mapping
the program and dyld, the start-up stack, the new Darwin calls) is in
[mac-darwin.md](mac-darwin.md); the choices are in
[decision 019](../decisions/019-dyld-and-libsystem-v0.md); the plan is
[research/mac-track/RESEARCH.md](../../research/mac-track/RESEARCH.md)
(recommendations 2, 3, 5, 6 and the M2 milestone).

## How a program starts
1. `exec` of a Mach-O with `LC_LOAD_DYLINKER` (`/usr/lib/dyld`) and
   `LC_MAIN`: the kernel maps the program at 0x1_0000_0000 + 64 MiB (the
   fixed M2 slide; `__PAGEZERO` is a reservation from the slide up).
2. The `darwin` personality's `exec_setup` maps **our** dyld
   (`/packs/mac/usr/lib/dyld`) through `exec_load_image`, at one of 16
   places 16 MiB apart from 0x6000_0000_0000 (a new one for each program),
   and starts there.
3. `build_stack` writes XNU's frame: `sp` → the program's `mach_header`,
   `argc`, `argv[]`, 0, `envp[]`, 0, `apple[]` (`executable_path=<path>`),
   0, then the strings. Every register is 0.
4. dyld (`packs/mac/dyld/`):
   - **rebases itself** (its own chained fixups, format 2) before using
     any pointer of its own, then checks a probe pointer;
   - reads the program's load commands in memory, maps every
     `LC_LOAD_DYLIB` / `LC_LOAD_WEAK_DYLIB` (recursively) with `mmap`
     from `/packs/mac` + the install name (`/usr/lib/<name>` only in M2);
   - resolves imports through each library's export trie (ordinals 1..n,
     0 self, -1 main, -2/-3 search all), writes every chained fixup
     (pointer formats 2 and 6, import formats 1-3, inline addends);
   - a missing **function** (an import only reached through a `__stubs`
     slot) is bound to a stub that names it and stops the program when
     called; dyld lists every missing function at start. A missing
     **data** symbol stops the launch. A missing weak import is NULL;
   - sets the final protections (`SG_READ_ONLY` segments read-only),
     runs initializers (`__mod_init_func`, `__init_offsets`) libraries
     first, calls `main(argc, argv, envp, apple)` and passes the result to
     libSystem's `exit`.
5. libSystem's initializer (first) keeps argv/envp for `_NSGetArgv` and
   friends, sets the thread's TSD base with the platform call and checks it
   reads back, records the read-only segments of the program and of
   itself (printf's `%n` is only allowed with a format there, as on macOS:
   a format built at run time stops the program), and seeds the stack
   guard from `getentropy` (it keeps its constant when that fails).

`C2O_DYLD_SHOW=1` in the environment makes dyld say where everything
went. Errors are one line on fd 2 starting `dyld:` and exit status 127.

## Files
| File | What |
|---|---|
| `packs/mac/dyld/fixups.h`, `fixups.c` | Pure: the chained-fixup walker (`cf_check`, `cf_import`, `cf_walk`) and the export-trie reader (`trie_find`). Bounds-checked, no static pointers (it runs before dyld is rebased). |
| `packs/mac/dyld/dyld.c` | dyld itself: self-rebase, mapping, binding, protections, initializers, missing-symbol policy. No library: its own tiny output and memory pool. |
| `packs/mac/dyld/start.S` | `__dyld_start` and the raw Darwin calls dyld makes. |
| `packs/mac/libsystem/ls.h` | libSystem's shared header: `LS(name)` (the C name in the dylib, `c2o_name` in host tests), our declarations of the layouts the SDK inlines (FILE's first fields, `struct stat`, the ctype table). |
| `packs/mac/libsystem/sys.S` | `svc #0x80` stubs (errno on carry), the platform call, Mach traps -3/-89, `___chkstk_darwin`. |
| `packs/mac/libsystem/init.c`, `exit.c` | The initializer, errno, `_NSGet*`, `getprogname`, the stack guard; `exit`/`atexit`/`abort`, `open` (variadic). |
| `packs/mac/libsystem/string.c`, `ctype.c` | Strings and memory with the fortify `_chk` variants; `_DefaultRuneLocale` and the ctype functions. |
| `packs/mac/libsystem/printf.c`, `stdio.c` | printf-style formatting (exact decimal floats), `FILE` and buffered I/O, `__srget`/`__swbuf`. |
| `packs/mac/libsystem/malloc.c`, `stdlib.c` | The allocator (size classes over `mmap`; a sorted table of its own mappings, so `free` of a foreign pointer is reported and `malloc_size` of one is 0, never a fault), `getenv`/`setenv`, `strto*`, `qsort`, `bsearch`. |
| `tools/mac/mkdylinker.py` | Turns lld's PIE into a dyld file (see below). |
| `tools/mac/mktbd.py` | Writes `libSystem.tbd` (TAPI v4) from our dylib's exports. |
| `tests/host/test_dyld.c` | The walker and trie reader: hand-made chains, real files against llvm-objdump at five slides, fuzz. |
| `tests/host/test_ls_*.c`, `ls_shim.c` | libSystem on the host next to the host's C library. |
| `tests/fixtures/mac/src/m2/`, `expected/` | Fixture sources and macOS's output for them. |

## Building
`make mac-dyld` (part of `mac-pack`), clang + ld64.lld, no Apple SDK,
headers or libraries: `-target arm64-apple-macos13.0 -ffreestanding
-nostdinc` with clang's own `stddef.h`/`stdarg.h`, `-fixup_chains`.
- **dyld** is linked as an `MH_EXECUTE` PIE with no libraries
  (`-e __dyld_start -no_adhoc_codesign`) because ld64.lld can't write
  `MH_DYLINKER` files; `mkdylinker.py` then sets the file type to
  `MH_DYLINKER`, turns `LC_LOAD_DYLINKER` into `LC_ID_DYLINKER` and
  empties `__PAGEZERO` (lld can't move `__TEXT` off address 0 without it:
  `-image_base` isn't implemented). Built with `-fno-jump-tables`.
- **libSystem.B.dylib** is one dylib with Apple's install name and the
  plain arm64 names programs bind to (202 exports). `libSystem.tbd` lists
  them for linking without the SDK (`tests/fixtures/mac/src/m2/tbdhello.c`
  is built that way and runs on macOS and C2O alike).

## Tests
- `make test-mac`: `test_dyld` (hand chains for every edge and refusal,
  seven real files: every fixup where llvm-objdump says with the value it
  implies and no other byte changed, at slides 0, 16 KiB, 64 MiB,
  0x5fff_0000_0000 and an odd one; every export found at llvm-objdump's
  address; a mutation fuzz of blobs, chains and tries under ASan/UBSan),
  `test_ls_init`, `test_ls_string`, `test_ls_ctype`, `test_ls_printf`,
  `test_ls_stdio`, `test_ls_malloc`, `test_ls_stdlib` (each against the
  host's own functions, randomized), plus M1's `test_macho` and
  `test_macho_darwin` with the M2 rules.
- Boot (`tests/boot/cases.d/mac.sh`): `mac-m2-hello`, `-printf`,
  `-malloc`, `-file`, `-tables`, `-raw`, `-badptr`, `-args` (**differential**: every
  line macOS printed and the same exit status, from
  `tests/fixtures/mac/expected/`), `mac-m2-lcmain`, `mac-m2-tbd` (no SDK),
  `mac-m2-slides` (four programs, four dyld places), `mac-m2-slides-max`
  (`-cpu max`, EL2), `mac-m2-refusals` (a missing library, a missing data
  symbol, opcode tables, dyld run as a program), `mac-m2-missing` (a missing
  function, a missing weak import).
- Fixtures: `sh tools/mac/mkfixtures.sh m2` on a Mac rebuilds them with
  Xcode clang and records macOS's output.
- Mutation checks: `tools/mac/mutate.py` (see mac-darwin.md), 159 of 164
  caught. Found by them: an `atexit` fixture (dyld must exit through
  libSystem), a one-call read/write over 64 KiB, empty trie labels, a
  re-export name without its NUL, the uleb overflow, bind bit 32, `LC_MAIN`
  in a static file.

## Limits (M3 and later)
- Install names: `/usr/lib/<name>` only; no `@rpath`, `@executable_path`,
  `@loader_path`, frameworks, re-exports, `dlopen` or the dyld API.
- Chained fixups only: programs built for macOS 11 (opcode tables) are
  refused with a message. No thread-local variables, no arm64e.
- One thread (no locks in malloc or stdio; errno in one TSD block).
- stdout is line-buffered even when it isn't a terminal (no `isatty` yet);
  `getentropy` needs RNDR (EIO otherwise): the module does not use K10's
  CSPRNG yet.
- Fortify: `__strlcpy_chk`/`__strlcat_chk` stop when the size argument is
  bigger than the buffer, as macOS does; positional printf arguments up to
  64; `%.2147483647d` isn't refused (macOS gives EOVERFLOW); at most 64
  FILEs open at once.
- No Darwin path overlay: dyld maps library files by their pack path, and
  programs see C2O's real tree. M2 didn't need the overlay; K10 added it to
  the kernel, and the pack does not use it yet.
