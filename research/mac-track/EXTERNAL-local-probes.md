# Local probes on Lao's Mac (2026-12-01)

What the `mac` research session measured itself, on macOS 27.2.1 (build
26B131), Apple clang 21.0.0 (Command Line Tools, SDK 27.2) and Homebrew
LLD 23.1.6. Numbers below were checked against the **public SDK headers**
(`$(xcrun --show-sdk-path)/usr/include`: `mach-o/loader.h`, `fat.h`,
`fixup-chains.h`, `mach/machine.h`, `mach/arm/thread_status.h`,
`sys/syscall.h`, `sys/errno.h`, `mach/message.h`, the MIG headers in
`mach/`), read as specifications. Tables are ours; no header text is
copied. All test programs were our own few-line sources, built in the
session scratchpad and not committed.

These values supersede anything marked *unverified* in the other
`EXTERNAL-*.md` files where they overlap.

## 1. Experiments

| # | What was built | Result |
|---|---|---|
| 1 | `raw.S`: `write(1, msg, 14)` + `exit(0)` via `mov x16, #n; svc #0x80`, linked `ld -static -e _start` (Apple ld) | Builds. `MH_EXECUTE`, flags `NOUNDEFS` only, 8 load commands: `__PAGEZERO` (vmaddr 0, vmsize 4 GiB, prot 0), `__TEXT` at 0x100000000 (16 KiB, r-x), `__DATA` (16 KiB, rw-), `__LINKEDIT`, `LC_SYMTAB`, `LC_UUID`, `LC_SOURCE_VERSION`, `LC_UNIXTHREAD` (flavor 6, pc = entry, sp = 0). **No `LC_BUILD_VERSION`, no code signature.** |
| 2 | Run #1 on macOS | **Killed (SIGKILL, exit 137).** |
| 3 | Ad-hoc sign #1 (`codesign -s -`) and run | **Still killed.** Current macOS on Apple Silicon does not run a static arm64 executable from a third party. So static test binaries can only be checked on C2O, against expected output. |
| 4 | `raw.S` entry renamed `_main`, linked normally (Xcode clang, links libSystem but imports nothing) | **Runs on macOS**, prints `hello, darwin`. A raw-syscall program in normal dynamic form is a **differential oracle**: the same file must print the same bytes on macOS and on C2O. |
| 5 | Same with `-nostdlib` | Apple ld refuses: "dynamic executables or dylibs must link with libSystem.dylib". |
| 6 | `hello.c` (`printf`) with Xcode clang `-O1` | 17 load commands: `__PAGEZERO`, `__TEXT`, `__DATA_CONST`, `__LINKEDIT`, `LC_DYLD_CHAINED_FIXUPS`, `LC_DYLD_EXPORTS_TRIE`, `LC_SYMTAB`, `LC_DYSYMTAB`, `LC_LOAD_DYLINKER` `/usr/lib/dyld`, `LC_UUID`, `LC_BUILD_VERSION` (platform 1, minos 27.2, sdk 27.2), `LC_SOURCE_VERSION`, `LC_MAIN` (entryoff 1120, stacksize 0), `LC_LOAD_DYLIB` `/usr/lib/libSystem.B.dylib`, `LC_FUNCTION_STARTS`, `LC_DATA_IN_CODE`, `LC_CODE_SIGNATURE`. Flags `NOUNDEFS DYLDLINK TWOLEVEL PIE`. |
| 7 | `dyld_info -fixup_chains hello` | fixups_version 0, imports_format 1 (`DYLD_CHAINED_IMPORT`), symbols_format 0, one segment (`__DATA_CONST`), page_size 0x4000, **pointer_format 6 (`DYLD_CHAINED_PTR_64_OFFSET`)**; one bind in `__got` to `libSystem/_printf`. No `__la_symbol_ptr`, no `dyld_stub_binder`: everything is bound eagerly through the GOT. |
| 8 | Fat `-arch arm64 -arch arm64e` | `FAT_MAGIC`, 2 slices, each 16 KiB aligned (offsets 16384 and 65536); the arm64e slice has subtype `ARM64E` with capabilities `PTR_AUTH_VERSION USERSPACE 0`. |
| 9 | Our own dylib + exe with **ld64.lld 23 and no Apple SDK** (`clang -target arm64-apple-macos13 -ffreestanding -c`, `ld64.lld -dylib -install_name /usr/lib/libSystem.B.dylib`, then `ld64.lld -fixup_chains -e _main exe.o libSystem.B.dylib`) | Both link. The exe has the same load commands as #6 (dyld, chained fixups, exports trie, `LC_MAIN`, `LC_LOAD_DYLIB /usr/lib/libSystem.B.dylib` pointing at **our** dylib, `LC_CODE_SIGNATURE` ad-hoc "linker-signed"). So our own libSystem and test programs can be built on the box with no Apple SDK at all. |
| 10 | `ld64.lld -static` / `-dylinker` | Both print "not yet implemented" and are ignored (output is a normal PIE with `LC_MAIN`). Static (`LC_UNIXTHREAD`) fixtures need Apple's `ld` on the Mac, or our own writer. |
| 11 | `minils.c` (getopt, opendir/readdir, stat, printf, malloc, strerror) | Imports: `___error ___stderrp _closedir _fprintf _free _getopt _malloc _opendir _optind _printf _puts _readdir _snprintf _stat _strerror`. **Plain names**: no `$INODE64`/`$UNIX2003` suffixes on arm64. |
| 12 | `objc_hello.m` (class with a copy property, `NSString stringWithFormat`, `NSLog`, `@[@1,@2]`, fast enumeration, ARC) | Imports: `_NSLog`, `OBJC_CLASS_$_` `NSConstantArray`, `NSConstantIntegerNumber`, `NSObject`, `NSString`, `OBJC_METACLASS_$_NSObject`, `___CFConstantStringClassReference`, `___stack_chk_fail`, `___stack_chk_guard`, `__objc_empty_cache`, `_objc_autoreleasePoolPop/Push`, `_objc_autoreleaseReturnValue`, `_objc_claimAutoreleasedReturnValue`, `_objc_enumerationMutation`, `_objc_getProperty`, `_objc_msgSend`, `_objc_opt_new`, `_objc_release`, `_objc_setProperty_atomic_copy`, `_objc_storeStrong`, `_printf`. Links Foundation (`Versions/C`), `libobjc.A.dylib`, libSystem, CoreFoundation. Sections: `__objc_stubs`, `__objc_methlist`, `__objc_classname`, `__objc_methname`, `__objc_methtype`, `__cfstring`, `__objc_classlist`, `__objc_imageinfo`, **`__objc_intobj`, `__objc_arraydata`, `__objc_arrayobj`** (compile-time constant `NSNumber`/`NSArray` literals), `__objc_const`, `__objc_selrefs`, `__objc_ivar`, `__objc_data`. |
| 13 | `win.m` (NSApplication, NSWindow, `[NSApp run]`) | Imports: `_NSApp`, `OBJC_CLASS_$_NSApplication`, `OBJC_CLASS_$_NSWindow`, `___CFConstantStringClassReference`, `_objc_alloc`, `_objc_autoreleasePoolPop/Push`, `_objc_msgSend`, `_objc_release`, `_objc_unsafeClaimAutoreleasedReturnValue`. Every AppKit method goes through `objc_msgSend` (via `__objc_stubs`), so the import list hides the real surface: it is the selectors in `__objc_selrefs`. |
| 14 | `sw.swift` (`print`) with swiftc 6.4.2 | Links `/usr/lib/libSystem.B.dylib` and `/usr/lib/swift/libswiftCore.dylib`; 12 imports. |

## 2. Constants checked against the SDK headers

### Mach-O header and load commands
| Name | Value |
|---|---|
| `MH_MAGIC_64` / byte-swapped | 0xfeedfacf / 0xcffaedfe |
| `CPU_TYPE_ARM64` | `CPU_TYPE_ARM` (12) \| `CPU_ARCH_ABI64` (0x01000000) = 0x0100000c |
| subtypes | `ARM64_ALL` 0, `ARM64_V8` 1, `ARM64E` 2, `ARM64E_X1` 12; `CPU_SUBTYPE_PTRAUTH_ABI` 0x80000000 in the high bits |
| filetypes | `MH_EXECUTE` 2, `MH_DYLIB` 6, `MH_DYLINKER` 7, `MH_BUNDLE` 8 |
| flags | `NOUNDEFS` 0x1, `DYLDLINK` 0x4, `TWOLEVEL` 0x80, `PIE` 0x200000, `HAS_TLV_DESCRIPTORS` 0x800000 |
| `LC_REQ_DYLD` | 0x80000000 (a loader must refuse an unknown command with this bit) |
| commands | `SYMTAB` 0x2, `UNIXTHREAD` 0x5, `DYSYMTAB` 0xb, `LOAD_DYLIB` 0xc, `ID_DYLIB` 0xd, `LOAD_DYLINKER` 0xe, `ID_DYLINKER` 0xf, `LOAD_WEAK_DYLIB` 0x18\|REQ, `SEGMENT_64` 0x19, `UUID` 0x1b, `RPATH` 0x1c\|REQ, `CODE_SIGNATURE` 0x1d, `REEXPORT_DYLIB` 0x1f\|REQ, `DYLD_INFO` 0x22, `DYLD_INFO_ONLY` 0x22\|REQ, `LOAD_UPWARD_DYLIB` 0x23\|REQ, `FUNCTION_STARTS` 0x26, `DYLD_ENVIRONMENT` 0x27, `MAIN` 0x28\|REQ, `DATA_IN_CODE` 0x29, `SOURCE_VERSION` 0x2a, `BUILD_VERSION` 0x32, `DYLD_EXPORTS_TRIE` 0x33\|REQ, `DYLD_CHAINED_FIXUPS` 0x34\|REQ, `FILESET_ENTRY` 0x35\|REQ |
| segment flags | `SG_PROTECTED_VERSION_1` 0x8, `SG_READ_ONLY` 0x10 |
| section types | `S_ZEROFILL` 0x1, `S_THREAD_LOCAL_REGULAR` 0x11, `_ZEROFILL` 0x12, `_VARIABLES` 0x13, `_VARIABLE_POINTERS` 0x14, `_INIT_FUNCTION_POINTERS` 0x15 |
| `PLATFORM_MACOS` | 1 |
| `ARM_THREAD_STATE64` | flavor 6 |
| fat | `FAT_MAGIC` 0xcafebabe, `FAT_MAGIC_64` 0xcafebabf, both big-endian on disk |
| bind special ordinals | self 0, main executable -1, flat lookup -2, weak lookup -3 |

### Chained fixups
- Header (`LC_DYLD_CHAINED_FIXUPS` payload): seven u32 fields in order:
  fixups_version (0), starts_offset, imports_offset, symbols_offset,
  imports_count, imports_format, symbols_format (0 plain, 1 zlib).
- Per segment: u32 size, u16 page_size (0x1000 or 0x4000), u16
  pointer_format, u64 segment_offset, u32 max_valid_pointer, u16
  page_count, then u16 page_start[page_count]; 0xFFFF = no fixups on the
  page; 0x8000 = "multi" (only some 32-bit formats).
- Pointer formats: `ARM64E` 1, `64` 2, `32` 3, `32_CACHE` 4,
  `32_FIRMWARE` 5, **`64_OFFSET` 6**, `ARM64E_KERNEL`/`ARM64E_OFFSET` 7,
  `64_KERNEL_CACHE` 8, `ARM64E_USERLAND` 9, `ARM64E_FIRMWARE` 10,
  `X86_64_KERNEL_CACHE` 11, `ARM64E_USERLAND24` 12, `ARM64E_SHARED_CACHE`
  13, `ARM64E_SEGMENTED` 14, `ARM64E_SHARED_CACHE_V3` 15,
  `SHARED_CACHE_V2` 16.
- `64` / `64_OFFSET` pointer, 64 bits, low to high:
  - rebase (bit 63 = 0): target 36 bits (vmaddr for `64`, offset from the
    image base for `64_OFFSET`), high8 8 bits (goes into the top byte),
    reserved 7, next 12 (in 4-byte units, 0 = end of chain), bind 1.
  - bind (bit 63 = 1): import ordinal 24, addend 8 (0-255), reserved 19,
    next 12, bind 1.
- Imports: `IMPORT` 1 (u32: lib_ordinal 8 bits signed-ish, -15..240;
  weak 1; name_offset 23), `IMPORT_ADDEND` 2, `IMPORT_ADDEND64` 3.

### Darwin BSD system calls (`sys/syscall.h`, `SYS_MAXSYSCALL` = 558)
exit 1, fork 2, read 3, write 4, open 5, close 6, wait4 7, unlink 10,
chdir 12, getpid 20, getuid 24, access 33, kill 37, pipe 42, sigaction 46,
sigprocmask 48, ioctl 54, readlink 58, execve 59, munmap 73, mprotect 74,
madvise 75, dup2 90, fcntl 92, select 93, gettimeofday 116, writev 121,
rename 128, mkdir 136, rmdir 137, pread 153, pwrite 154, csops 169,
sigreturn 184, getrlimit 194, mmap 197, lseek 199, sysctl 202, getattrlist
220, posix_spawn 244, sysctlbyname 274, shared_region_check_np 294,
psynch_mutexwait 301, issetugid 327, `__pthread_kill` 328,
`__semwait_signal` 334, proc_info 336, stat64 338, fstat64 339, lstat64
340, getdirentries64 344, bsdthread_create 360, bsdthread_terminate 361,
kqueue 362, bsdthread_register 366, workq_open 367, workq_kernreturn 368,
kevent64 369, thread_selfid 372, openat 463, fstatat64 470, csrctl 483,
getentropy 500, ulock_wait 515, ulock_wake 516, terminate_with_payload
520, abort_with_payload 521.

### errno (`sys/errno.h`, `ELAST` = 107)
Differs from Linux above 34: EDEADLK 11, EAGAIN = EWOULDBLOCK 35, ENOTSUP
45, ELOOP 62, ENAMETOOLONG 63, ENOTEMPTY 66, ENOSYS 78, EOVERFLOW 84,
EILSEQ 92, EOPNOTSUPP 102, EQFULL 106. 1-34 match the classic Unix values
(EPERM 1, ENOENT 2, EINTR 4, EBADF 9, ENOMEM 12, EFAULT 14, EINVAL 22).

### Mach messages (`mach/message.h`) and MIG subsystem bases
- Options: `MACH_SEND_MSG` 0x1, `MACH_RCV_MSG` 0x2, `MACH_RCV_LARGE` 0x4,
  `MACH_SEND_TIMEOUT` 0x10, `MACH_RCV_TIMEOUT` 0x100.
- Header bit `MACH_MSGH_BITS_COMPLEX` 0x80000000.
- Dispositions: MOVE_RECEIVE 16, MOVE_SEND 17, MOVE_SEND_ONCE 18,
  COPY_SEND 19, MAKE_SEND 20, MAKE_SEND_ONCE 21.
- Returns: `MACH_SEND_INVALID_DEST` 0x10000003, `MACH_SEND_TIMED_OUT`
  0x10000004, `MACH_RCV_TIMED_OUT` 0x10004003, `MACH_RCV_TOO_LARGE`
  0x10004004.
- MIG subsystem first ids: mach_host 200 (`host_info`), host_priv 400,
  clock 1000, mach_port 3200, task 3400, thread_act 3600, mach_vm 4800
  (`mach_vm_allocate`).
- The Mach **trap** numbers are not in the SDK (they live in xnu's
  `osfmk/kern/syscall_sw.c`); see `EXTERNAL-darwin-syscalls.md`.

## 3. Darwin system call ABI, observed on macOS 27.2.1

Probe programs (ours, inline `svc` with `cset` on the carry flag) run on
the Mac:

| Question | Observed |
|---|---|
| Error convention | `write(99, ...)` returns **carry set, x0 = 9** (EBADF, positive). `getpid` returns carry clear, x0 = pid. |
| Unknown BSD number (x16 = 9999) | The process is **killed by SIGSYS** (exit status 140 = 128 + 12), not an ENOSYS return. |
| Does the immediate matter? | `svc #0`, `#1`, `#0x7E`, `#0x80`, `#0x81` and `#0xC2` all ran `write` fine. **XNU ignores the immediate**; Apple's libraries and toolchains emit `#0x80`. |
| TLS registers | **TPIDRRO_EL0 = the thread's TSD base** (pthread_self + 0xe0 here; different per thread; low bits 0). TPIDR_EL0 held a small value that changed between runs (0x1004-0x1007 in this session's runs, 0x3 in the reviewer's): not something to rely on. Older write-ups (dyld masking TPIDRRO's low 3 bits for a CPU number) describe earlier releases. |
| `main(argc, argv, envp, apple)` | `apple` starts right after envp's NULL (`envp_end + 1 == apple`). Keys seen: `executable_path=`, three empty strings, `ptr_munge=`, `main_stack=`, `executable_file=0x…,0x…`, `dyld_file=0x…,0x…`, `executable_cdhash=`, `executable_boothash=`, `th_port=`, `security_config=0x0`. |

## 4. XNU source read as a specification (2026-12-01, via `gh api`, apple-oss-distributions/xnu default branch)

Read only for numbers and dispatch shape; nothing copied.

- `osfmk/arm64/sleh.c` `handle_svc`: the call number comes from the saved
  x16. `0x80000000` → platform call; negative → Mach trap (with -3 and -4
  handled inline as fast time traps); otherwise → BSD `unix_syscall`. The
  SVC immediate is not looked at (matches the probe above).
- `osfmk/arm64/machine_routines.c` `platform_syscall`: selector in **x3**:
  2 = set the thread's TSD base (`thread_set_cthread_self(x0)`, i.e.
  TPIDRRO_EL0), 3 = get it.
- `osfmk/mach/arm/traps.h`: `MACH_ARM_TRAP_ABSTIME` -3,
  `MACH_ARM_TRAP_CONTTIME` -4.
- `osfmk/kern/syscall_sw.c` Mach trap table (x16 = minus the number):
  -10 mach_vm_allocate, -11 vm_purgable_control, -12 mach_vm_deallocate,
  -13 task_dyld_process_info_notify_get, -14 mach_vm_protect, -15
  mach_vm_map, -16 mach_port_allocate, -18 mach_port_deallocate, -19
  mach_port_mod_refs, -20 move_member, -21 insert_right, -22
  insert_member, -23 extract_member, -24 mach_port_construct, -25
  mach_port_destruct, **-26 mach_reply_port, -27 thread_self, -28
  task_self, -29 host_self, -31 mach_msg, -32 mach_msg_overwrite**, -33..-39
  semaphore signal/signal_all/signal_thread/wait/wait_signal/timedwait/
  timedwait_signal, -40 mach_port_get_attributes, -41 guard, -42 unguard,
  -43 mach_generate_activity_id, -44 task_name_for_pid, -45 task_for_pid,
  -46 pid_for_task, **-47 mach_msg2**, -48..-53 swap/backing store, -58
  pfz_exit, -59 swtch_pri, -60 swtch, -61 thread_switch, -62
  clock_sleep, -63 mach_vm_reclaim accounting, -70
  host_create_mach_voucher, -72 voucher_extract_attr_recipe, -76
  mach_port_type, -77 mach_port_request_notification, -88 exclaves_ctl,
  **-89 mach_timebase_info, -90 mach_wait_until**, -91..-95 mk_timer
  create/destroy/arm/cancel/arm_leeway, -96 debug_control_port_for_pid,
  -100 iokit_user_client_trap. (The `_kernelrpc_` prefix and `_trap` suffix
  are dropped above.)
- `osfmk/kern/syscall_sw.c` `kern_invalid` (every empty trap slot) returns `KERN_INVALID_ARGUMENT` (4).

## 5. Found by the Sonnet review (its probes, 2026-12-01)
- `x16 = 0x1_0000_0014` with `svc #0x80` ran `getpid` (carry clear): XNU
  uses only the low 32 bits of x16, as a signed int.
- A `-mmacosx-version-min=11.0` arm64 build uses `LC_DYLD_INFO_ONLY` and
  binds `libSystem/dyld_stub_binder` through `__got`.
- `va_list` is 8 bytes (a `char *`) for `arm64-apple-macos`.
- Platform 6 in `LC_BUILD_VERSION` is `PLATFORM_MACCATALYST`.
- (M1, 2026-12-01, own probe) Indirect calls (`x16 = 0`) take the number
  from **x0's low 16 bits**: x0 = 0x10014 and x0 = 0x1_0000_0014 both ran
  `getpid`. After every BSD call x1 = 0 (success and error); x9 kept.

## M2 measurements (macOS 27.2, Xcode clang 21, 2026-12-01)
Our own probe programs, sizes and offsets printed with `sizeof`/`offsetof`:
- `struct stat` (64-bit inodes): 144 bytes; dev 0, mode 4 (16-bit), nlink 6
  (16-bit), ino 8, uid 16, gid 20, rdev 24, atime 32, mtime 48, ctime 64,
  birthtime 80, size 96, blocks 104, blksize 112, flags 116, gen 120.
- `FILE`: 152 bytes; `_p` 0, `_r` 8, `_w` 12, `_flags` 16, `_file` 18,
  `_bf` 24, `_lbfsize` 40. The SDK inlines `__sgetc`/`__sputc` (used by
  `getc_unlocked`/`putc_unlocked`), which fall into `__srget`/`__swbuf`.
- `_RuneLocale`: 3208 bytes, `__runetype` at 60, `__maplower` 1084,
  `__mapupper` 2108; `isalpha` and friends read the table inline for
  c < 128 and call `___maskrune` otherwise.
- `hw.pagesize` is 8 bytes (16384); `hw.ncpu` 4 bytes; a too-small buffer
  gives -1/ENOMEM; `oldp` NULL returns the size.
- `jmp_buf` is 192 bytes.
- Flags: `O_CREAT` 0x200, `O_TRUNC` 0x400, `O_EXCL` 0x800, `O_APPEND` 8,
  `O_CLOEXEC` 0x1000000, `O_NONBLOCK` 4, `O_NOFOLLOW` 0x100,
  `O_DIRECTORY` 0x100000; `MAP_ANON` 0x1000, `MAP_FIXED` 0x10,
  `MAP_PRIVATE` 2, `MAP_SHARED` 1, `MAP_JIT` 0x800, `MAP_NORESERVE` 0x40.
- Apple's `ld` ignores `-no_pie` for arm64: every arm64 program is PIE.
- A frame over a page calls `___chkstk_darwin` from libSystem with the
  frame's size in bytes in **x9** (via `blr x16`).
- An ordinary hello imports only `_puts`; with `_FORTIFY_SOURCE` (on by
  default with -O) programs import `___strcpy_chk` and friends, and
  `-fstack-protector` (default) `___stack_chk_guard`/`___stack_chk_fail`.
