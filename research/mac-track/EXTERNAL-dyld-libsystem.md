# EXTERNAL: dyld, libSystem and Mach-O loading (raw notes)

Read date for every source: 2026-12-01. Clean-room rule: these notes are paraphrased. No Apple code is reproduced. Facts without a source are marked *unverified* and come from background knowledge, not from a page read today.

## 0. Sources read

- S1 https://github.com/apple-oss-distributions/dyld (repo page; top-level dirs: dyld, libdyld, mach_o, mach_o_writer, cache_builder, shared_cache_linker, shared_cache_runtime, include, doc, dyld-vfs-overlay, lsl, configs; license APSL 2.0; no README shown on the page). Read 2026-12-01.
- S2 https://keith.github.io/xcode-man-pages/tapi-tbdv5.1.html (Xcode tapi-tbdv5 man page, mirror). Read 2026-12-01. Caveat: the man page has a copy-paste error in the target_info description (mentions Objective-C ivars).
- S3 https://llvm.org/docs/doxygen/TextStubV5_8cpp_source.html and llvm.googlesource.com TextStubV5Tests.cpp (LLVM TextAPI, v5 JSON spec comment). Read via search snippets 2026-12-01.
- S4 https://developer.apple.com/library/archive/releasenotes/Darwin/SymbolVariantsRelNotes (Symbol Variants release note). Read 2026-12-01.
- S5 https://wwdcnotes.com/documentation/wwdc22-110362-link-fast-improve-build-and-launch-times/ (summary of WWDC22 "Link fast"). Read 2026-12-01. Secondary source; the primary is the WWDC22 video 110362.
- S6 https://www.emergetools.com/blog/posts/iOS15LaunchTime and emergetools glossary (search snippets). Read 2026-12-01.
- S7 https://theapplewiki.com/wiki/Dev:Dyld_shared_cache, https://eclecticlight.co/2023/04/05/how-cryptexes-are-changing-macos-ventura/ (search snippets). Read 2026-12-01.
- S8 https://lists.llvm.org/pipermail/llvm-commits/ (lld-macho chained fixup patches, PR #79894, #99255, #149483, #188378). Read via search snippets 2026-12-01.
- S9 https://opensource.apple.com/source/dyld/dyld-852/include/mach-o/dyld_priv.h.auto.html and dyld.h (search snippets; dyld-852 is the newest dyld tag seen). Read 2026-12-01.
- S10 https://opensource.apple.com/source/xnu/... loader.h: FETCH FAILED (404). Load-command values in section 2 are therefore *unverified*.
- S11 https://github.com/keith/dyld-shared-cache-extractor (listed, not opened).
- S12 https://iossec.tech/articles/dyld-bug-jan2026.html (search snippet; dyld4 path on macOS 26.1 build 23B85, CVE-2026-20700).

## 1. How a dynamic Mach-O executable starts (current macOS)

- The Mach-O header carries LC_LOAD_DYLINKER with the path /usr/lib/dyld. The kernel reads it, maps the main executable and the dynamic linker, and starts the thread at the linker's entry point. The stack holds the main executable's mach_header address. (Kernel side: the Mach-O loader in XNU. Source for the exact kernel steps: *unverified* for this pass; S1 has the dyld side.)
- dyld4 (the "dyld3/dyld4" codebase that has been the default since about 2017-2021 and is what S1 ships as dyld-852 tags): it loads the dependency graph, maps segments, applies fixups, runs initializers, then calls main.
- Chained fixups: from iOS 13.4 / macOS 11-ish, binaries carry LC_DYLD_CHAINED_FIXUPS instead of the old LC_DYLD_INFO rebase/bind tables. Pointers in __DATA hold an offset to the next fixup. The __LINKEDIT part is smaller. (S5, S6, S8.) S5 says chained fixups need deployment to iOS 13.4+ / macOS 11+ style targets. S8: LLVM enables chained fixups by default only for recent targets (macOS 13.0+ in the LLVM 24-era note; iOS 13.4+; excludes arm64_32).
- Page-in linking (S5): dyld no longer applies fixups to all __DATA at launch. The kernel applies a __DATA page's fixups when the page is first read. It is used for OS dylibs in the shared cache and for apps from iOS 16 / macOS 13. It does not apply to dlopen(); dyld applies fixups during dlopen() (S5).
- Initializers: __mod_init_func and __init_offsets sections are run before main. Order: dependencies first. (*unverified* for exact sequencing; standard behaviour.)
- main is reached via LC_MAIN (entryoff) in modern binaries. Argument layout: argc, argv, envp, then the "apple" vector (executable path key "executable_path=..."). (*unverified*; layout is from memory of dyld behaviour.)
- Exit: when main returns, the C runtime path calls exit(); exit runs atexit handlers, then the libc teardown, then the _exit syscall. libSystem provides the start glue. (*unverified*.)

## 2. Two-level namespace and load commands

- Load command values (LC_LOAD_DYLIB, LC_ID_DYLIB, LC_LOAD_WEAK_DYLIB, LC_REEXPORT_DYLIB, LC_LOAD_UPWARD_DYLIB, LC_RPATH, LC_MAIN, LC_DYLD_CHAINED_FIXUPS, LC_DYLD_EXPORTS_TRIE): *unverified* today (S10 fetch failed). Use the xnu loader.h from a working mirror before coding the constants.
- dylib_command fields: name offset, timestamp, current_version, compatibility_version. Compatibility is checked by dyld as: the loaded library's current_version must be >= the client's recorded compatibility_version (*unverified*, standard behaviour).
- Bind ordinals index into the list of LC_LOAD_DYLIB-style dependencies in the order they appear (*unverified*).
- Re-exports: libSystem.B.dylib re-exports several subsystem libraries (S-zig copy of libSystem.tbd, read via search 2026-12-01): libsystem_c, libsystem_kernel, libsystem_malloc, libsystem_pthread; another version lists /usr/lib/system/libdyld.dylib. Full current list: *unverified*. Verify against the SDK's libSystem.tbd on a Mac with Xcode.
- Install names are the LC_ID_DYLIB value (S2: install_names in tbd v5).
- @rpath / @executable_path / @loader_path / LC_RPATH: standard, *unverified* today.
- Flat namespace (-flat_namespace): tbd v5 flags field includes flat_namespace marked deprecated (S2).

## 3. dyld shared cache

- Since macOS 11 Big Sur, system dylibs are not on disk as separate files; they live in the shared cache (S7, search 2026-12-01; Big Sur change also in Apple forum thread 655588, search 2026-12-01).
- Location: macOS 13+ (Ventura): /System/Volumes/Preboot/Cryptexes/OS/System/Library/dyld/ with a file like dyld_shared_cache_arm64e (S7). Conflicting variant noted: /System/Cryptexes/OS/System/Library/dyld/... (S7). Path is *unverified* on macOS 26; Apple says the format and location are not documented and change with releases (S7).
- Consequence for C2O: user programs reference paths like /usr/lib/libSystem.B.dylib and /System/Library/Frameworks/Foundation.framework/... The loader can map these path strings to C2O's own libraries; nothing on disk needs to exist at those paths for our loader.
- Do not ship or copy Apple's cache. C2O builds its own libraries.

## 4. Minimal symbol sets

- Current Xcode C hello world: imports typically _printf (or _puts), ___stack_chk_guard, ___stack_chk_fail. With chained fixups there is no dyld_stub_binder needed for lazy binding (lazy binding is disabled when chained fixups are used; S8 says ld64 and lld disable lazy binding with chained fixups). Exact import list on Xcode 26: *unverified*; run `otool -tv` / `nm` on a freshly built binary to confirm.
- coreutils-class program symbols (expected, *unverified* list): _malloc, _free, _realloc, _memcpy, _strlen, _strcmp, _fprintf, _fputs, ___error (errno), _getopt_long, _opendir, _readdir, _closedir, _stat$INODE64 (or _stat), _exit, _atexit, _environ / __NSGetEnviron (use _NSGetEnviron on arm64 as well), ___stderrp / ___stdoutp, _mh_execute_header, ___progname (*unverified*).
- Suffixes (S4): $UNIX2003 marks SUSv3 conformance variants (default since OS X 10.5 via _DARWIN_FEATURE_UNIX_CONFORMANCE=3). $INODE64 marks 64-bit ino_t variants (stat/readdir); the default for x86 is still the legacy 32-bit inode. $DARWIN_EXTSN marks BSD extension variants (enabled by _DARWIN_C_SOURCE). S4 says the 64-bit environment does not need $UNIX2003 because it was conforming from the start. A libc change restricted $INODE64 names to x86 / x86_64 (search snippet, 2026-12-01). Conclusion: arm64 binaries generally do not use $UNIX2003 or $INODE64 names; the arm64 stat/readdir use plain names with 64-bit inodes. Confirm on a real arm64 binary with nm.
- ___sF vs ___stdoutp: stdout/stderr are exposed as ___stdoutp / ___stderrp (pointers) in libc; ___sF is the internal FILE array. *unverified* today.

## 5. Text-based stubs (.tbd, TAPI YAML/JSON)

- Format versions: v1-v4 are YAML; v5 is JSON (S2). v5 requires tapi_tbd_version: 5 and a main_library dictionary (S2, S3).
- v5 top-level keys (S2): tapi_tbd_version; main_library; target_info (array of target + min_deployment, default 0); install_names; flags (flat_namespace deprecated, not_app_extension_safe); current_versions (default 1.0); compatibility_versions (default 1.0); swift_abi (default 0); parent_umbrellas; reexported_libraries; rpaths; exported_symbols; reexported_symbols; undefined_symbols (flat-namespace only); text; data; global; weak; thread_local; objc_class; objc_eh_type; objc_ivar; libraries.
- LLVM (S3): v5 reader and writer exist in LLVM TextAPI (TBD_V5). Min deployment is optional in tbd v5 (LLVM commit 2023, S3).
- Xcode links against .tbd stubs in the SDK instead of real dylibs (S-apple forum 655588, search 2026-12-01).
- Can C2O generate its own .tbd for its libSystem? Yes in principle: a .tbd is a description of exports, not code. Our libSystem would write its own tbd for our build. Caveat: Apple's SDK tbd files are Apple's; we must author our own from our own export list, not copy Apple's file. (Clean-room rule.)

## 6. Building Mach-O without Apple's toolchain

- LLVM lld Mach-O (S8): chained fixup emission added in 2022 (lld-macho). Chained fixups are enabled by default for recent targets since July 2024 (PR #99255, narrowed criteria). -init_offsets is default with chained fixups (S8). A 2025 cleanup (PR #149483) prepared for arm64e. arm64e pointer-auth linking patch series PR #188378 (2026-03 week) exists; merge state *unverified*.
- Status of arm64 executable / dylib output, ad-hoc signing, -static: *unverified* for LLVM 19-21 specifically. lld's Mach-O port is usable for arm64 in recent LLVM (*unverified* in this pass; check lld/docs/MachO and ReleaseNotes for LLVM 21 and 22).
- clang -target arm64-apple-macos on Linux with -nostdlib and our own headers: plausible with clang cross target; Mach-O code signing is required on arm64 (ad-hoc). *unverified* for a specific recipe.
- cctools-port and osxcross: they exist as community projects that build Apple's ld64/cctools on Linux (*unverified* today; not opened in this pass).

## 7. dyld public and semi-public APIs

- _dyld_register_func_for_add_image(void (*)(const struct mach_header*, intptr_t slide)): calls the callback for each existing image now, then for each new image (S9, man page; read 2026-12-01).
- _NSGetExecutablePath(char*, uint32_t*): returns the executable path (S9 via dyld3 APIs.h snippet; read 2026-12-01).
- dyld_get_program_sdk_version(): returns the SDK version the main executable was built against; exists since 10.8 / iOS 6 (S9). Newer header prefers dyld_program_sdk_at_least() (S9).
- Others real programs use (dlopen, dlsym, dladdr, _dyld_image_count, _dyld_get_image_header, _dyld_get_image_name): from the dyld man page and dyld.h (S9 index); per-function semantics *unverified* today.
- dyld_priv.h symbols are private-ish; App Store use is not a concern for C2O, but Apple API stability is not promised.

## 8. Thread-local variables

- TLV sections: __thread_vars (descriptors), __thread_data (initial values), __thread_bss (zero-init). Section type S_THREAD_LOCAL_REGULAR 0x11 and S_THREAD_LOCAL_ZEROFILL 0x12 (S-yuraiz / dyld threadLocalVariables.c, search 2026-12-01; exact values *unverified* for 0x12).
- Descriptor: thunk pointer (first field, points to __tlv_get_addr), key (pthread key index), offset. Access: code calls the thunk with the descriptor address in x0 on arm64; the thunk returns the variable address in x0 (S: yuraiz write-up, search 2026-12-01; offsets are illustrative only).
- dyld resolves TLVs: when an image with TLV sections is loaded, it allocates a pthread key; per-thread storage is allocated lazily via an allocate-and-initialize helper, then offset added (S dyld threadLocalVariables.c, search 2026-12-01). Teardown runs via a per-key destructor (tlv_free) (same source).
- A clean-room loader must provide: descriptor layout as the compiler emits, a thunk that returns per-thread addresses, lazy per-thread allocation seeded from __thread_data, zero-fill for __thread_bss, and a destructor on thread exit. Keys must be allocated before any TLV is instantiated.

## 9. Open items

- Verify S10 load command constants from a working xnu mirror.
- Verify the Xcode 26 hello-world import list with a real build on the Mac (nm / otool -L / dyld_info -imports).
- Verify libSystem re-export list from the current SDK's libSystem.tbd (read the SDK on a Mac; do not copy).
- Confirm arm64 stat/readdir symbol names with nm on a real arm64 binary.
- Confirm LLVM 21/22 lld-macho arm64 executable, dylib, -fixup_chains, ad-hoc signing status from lld/docs.
- Watch: macOS 26 cache path and dyld4 internals change every release.
