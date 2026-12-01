# External research: Objective-C runtime, Foundation, AppKit (raw notes)

Read date for all sources: 2026-12-01. Clean-room rule: structures are described in our own words; no code is copied.
Status tags: CONFIRMED = seen in a source fetched/searched today. UNVERIFIED = recalled from general knowledge or a search snippet that did not confirm it; must be checked against a primary source before we build on it.

## 0. Source access log

| Source | URL | Result on 2026-12-01 |
|---|---|---|
| clang Block ABI | https://clang.llvm.org/docs/Block-ABI-Apple.html | Fetched OK (partial: no Block_descriptor_2/3 or refcount mask text) |
| clang ARC spec | https://clang.llvm.org/docs/AutomaticReferenceCounting.html | Fetched; first 100k chars read; runtime entry-point list NOT found in that part (tail unread) |
| objc4 repo | https://github.com/apple-oss-distributions/objc4 | Fetched OK: license APSL 2.0; top-level dirs: runtime/, objcrt/, test/, scripts/, ObjectiveC/ |
| objc4 runtime header (objc-runtime-new.h, objc4-818.2) | https://opensource.apple.com/source/objc4/objc4-818.2/runtime/objc-runtime-new.h.auto.html | 404 on the path used; retry with another objc4 release tag |
| objc4 objc-object.h, objc-abi.h (objc4-818.2) | same host | 404 on paths used; retry with other tags |
| Apple ObjC runtime reference | https://developer.apple.com/documentation/objectivec/objective-c-runtime | Only the page title came back (JS-rendered); no body text |
| Apple objc4 mirror | https://git.saurik.com/apple/objc4.git/ | Seen in search results only; not fetched |

Lesson for the team: opensource.apple.com paths for objc4 vary by tag. Find the right tag first (search results listed objc4-723, -750, -781, -818.x as existing).

## 1. ObjC 2 "modern" ABI on arm64 Mach-O

### 1a. Sections (names from general knowledge; UNVERIFIED as a complete list)
- __DATA (or __DATA_CONST) segment carries: __objc_classlist (pointers to non-lazy class_t), __objc_nlclslist (non-lazy classes, e.g. those with +load), __objc_catlist, __objc_nlcatlist (non-lazy categories), __objc_protolist, __objc_protorefs, __objc_classrefs, __objc_superrefs, __objc_selrefs (pointers to selector strings, uniqued by the loader), __objc_imageinfo, __objc_const (read-only class_ro_t and related data), __objc_data (class_t / class_rw-able data).
- __TEXT carries the strings: __objc_methname (selector names), __objc_methtype (type encodings), __objc_classname.
- __TEXT,__objc_stubs: selector stub code for objc_msgSend$<sel> (see section 2). CONFIRMED that this section name exists (search, Xcode 14 / LLVM commits).
- Exact segment placement of __DATA_CONST vs __DATA for these sections: UNVERIFIED.

### 1b. Structs (layouts from general knowledge; all UNVERIFIED until read from objc4 headers)
- class_t: isa, superclass, cache (buckets + mask + occupancy), vtable slot (historically unused), bits (pointer to class_rw_t with low-bit flags; on arm64 the pointer uses a mask, FAST_DATA_MASK, and a few low flag bits such as FAST_IS_SWIFT and FAST_HAS_DEFAULT_RR).
- class_ro_t: flags (RO_META, RO_ROOT, RO_HAS_CXX_STRUCTORS, etc.), instanceStart, instanceSize, reserved (64-bit only), ivarLayout, name, baseMethods, baseProtocols, ivars, weakIvarLayout, baseProperties.
- method_list_t: entsizeAndFlags (entry size in low bits, flags in high bits) + count, followed by entries. Big entries = {name, types, imp} as absolute pointers. "Small"/relative entries = three signed 32-bit offsets (name, types, imp) relative to their own field positions, selected by a high flag in entsizeAndFlags. The 0x80000000 relative-list flag: CONFIRMED in search snippets (LLVM lld/llvm-objdump relative method list commits, 2024). Exact value per header: UNVERIFIED.
- Selector in relative lists: CONFIRMED (search snippets) that the name offset can point to a selector reference (__objc_selrefs entry) instead of the name string, i.e. "selector indirection" from the small-method format; ld64 flag -fobjc-relative-method-lists per LLVM commit text.
- ivar_list_t, property_list_t, protocol_t, category_t: field lists UNVERIFIED (general knowledge).
- objc_image_info: version + flags (e.g. ARC/GC/Swift presence bits, class-properties). Bit meanings: UNVERIFIED.

Action: fetch objc4 runtime headers from a working tag (try objc4-838 / 906 or the git.saurik.com mirror) to confirm bit values.

## 2. Message sending

- objc_msgSend: receiver, selector, args; loads isa, looks up method cache, falls back to slow path. UNVERIFIED wording details.
- objc_msgSendSuper2: takes a struct {receiver, current class}, used for [super ...] on modern ABI. UNVERIFIED.
- objc_msgSend_stret: struct-return variant; not used on arm64 (arm64 returns large structs via x8). CONFIRMED-level consensus, UNVERIFIED detail.
- objc_msgSend$<selector> stubs (Apple clang 14 / Xcode 14+): compiler leaves undefined _objc_msgSend$<sel> references; linker emits stubs in __TEXT,__objc_stubs. Two modes: fast (single br x16) and size-optimized (-objc_stubs_small, loads selector first). Sources: Apple developer forums thread 708597; LLVM commits (lld-macho objc_msgSend stubs 2022; clang "selector stubs" 2026 commit 5cffcc5, now default when linker supports). CONFIRMED in search snippets.
- Implication for us: our loader must resolve _objc_msgSend$<sel> symbols to a stub that loads the selector and tail-calls objc_msgSend. A linker/loader that only knows objc_msgSend will fail with "symbol(s) not found" (seen in forum reports with Xcode 14 vs 13). CONFIRMED (forum snippet).
- Workaround flag -fno-objc-msgsend-selector-stubs exists for clang; described as undocumented in one report. UNVERIFIED as supported.
- Caching expectations: method cache keyed by selector per class; cache bucket layout UNVERIFIED.

## 3. Entry points compiled code calls directly

Status: search did not return the documented list. The clang ARC spec tail (not read) and objc4 headers are the places to confirm.
- objc_retain / objc_release / objc_autorelease: ARC core. CONFIRMED that ARC references these (ARC spec and LLVM sources).
- objc_retainAutoreleasedReturnValue, objc_autoreleaseReturnValue, objc_unsafeClaimAutoreleasedReturnValue, objc_claimAutoreleasedReturnValue: CONFIRMED that LLVM uses attached-call bundles naming these (llvm-commits 2021; LLVM commit 4b794c8 "Support objc_claimAutoreleasedReturnValue", #139720). The mov x29, x29 marker before the bl: CONFIRMED in LLVM AArch64 test call-rv-marker.ll (snippet). The marker is the handshake the runtime uses to skip autorelease pool work on the return path.
- objc_storeStrong, objc_retainBlock, objc_initWeak, objc_storeWeak, objc_loadWeakRetained, objc_destroyWeak, objc_sync_enter/exit, objc_enumerationMutation, objc_getClass, objc_exception_throw, objc_alloc, objc_alloc_init, objc_opt_new, objc_opt_self, objc_opt_class, objc_opt_isKindOfClass, objc_opt_respondsToSelector, objc_autoreleasePoolPush/Pop: names are from general knowledge; the search did not confirm them. UNVERIFIED for signatures and availability.
- objc_retain_x0 .. objc_retain_x28 (register-specific ARC entry points): NOT confirmed by any source. Searches found nothing. Treat as UNVERIFIED; do not implement until a disassembly of an Xcode 16/26 binary shows them.
- Requirement check: each symbol Xcode emits must resolve in our runtime. Next step: disassemble a sample Xcode-built arm64 binary (otool -tV / nm -u) and list undefined _objc_* symbols; that list is the real minimum ABI. Recommended over relying on this note.

Tagged pointers and non-pointer isa (general knowledge, UNVERIFIED for exact bits):
- Tagged pointers: small values stored in the pointer itself; on arm64 the top bit marks them; class index is packed in other bits; obfuscation governed by objc_debug_taggedpointer_obfuscator (exported global). Compiled code may test the tag bit inline only for NSNumber-style boxing paths.
- Non-pointer isa: arm64 packs class pointer (ISA_MASK) plus flags (has_assoc, has_cxx_dtor, weakly_referenced, has_sidetable_rc, extra retain count) into isa. Compiled code does not read isa bits directly except via objc_* helpers, so a runtime that uses plain isa (no packed bits) and no tagged pointers should still run Xcode code, as long as it implements the retain/release helpers and does not hand out tagged pointers that compiled code assumes it can dereference. CONFIRMED-level reasoning only; UNVERIFIED against the spec. Risk: Foundation/CF toll-free bridging and NSNumber literal boxing expect tagged pointers to be possible; plain-isa runtime must still return real objects.

## 4. Blocks ABI (clang Block-ABI-Apple.html; fetched today)
- Block literal (called Block_literal_1 on the page): isa (void*), flags (int), reserved (int), invoke (function pointer taking block + args), descriptor (pointer to descriptor), then captured variables. CONFIRMED.
- Descriptor (Block_descriptor_1): reserved (unsigned long), size (unsigned long), optional copy/dispose helpers when BLOCK_HAS_COPY_DISPOSE, optional signature string when BLOCK_HAS_SIGNATURE. CONFIRMED.
- Flag bits CONFIRMED from the page: BLOCK_IS_NOESCAPE = 1<<23; BLOCK_HAS_COPY_DISPOSE = 1<<25; BLOCK_HAS_CTOR = 1<<26; BLOCK_IS_GLOBAL = 1<<28; BLOCK_HAS_STRET = 1<<29; BLOCK_HAS_SIGNATURE = 1<<30.
- Refcount mask and Block_descriptor_2/3 details: NOT on the page. UNVERIFIED (general knowledge: refcount lives in the flags word low bits in the runtime implementation).
- isa classes: _NSConcreteStackBlock (stack literals) and _NSConcreteGlobalBlock (non-capturing/static). CONFIRMED. A runtime must export these symbols and Block_copy / Block_release. Block_copy named on the ARC spec page (snippet from the partial read). CONFIRMED.
- The page says Block_copy copies to heap or bumps refcount. CONFIRMED.

## 5. Swift

- Swift 5 ABI stability on Apple platforms; Swift runtime shipped in macOS starting with 10.14.4 (Mojave). CONFIRMED (Apple support page DL1998 and forum threads, swift.org ABI stability blog).
- Apps with deployment target 10.14.4+ do not need to bundle the runtime. CONFIRMED (Apple developer forums snippet).
- Swift license: swift.org says Apache-2.0 with the Runtime Library Exception (SPDX identifier Swift-exception). The exception removes the attribution duties of sections 4(a), 4(b), 4(d) for binaries built and distributed with it. CONFIRMED (swift.org/legal/license, ScanCode DB, SPDX).
- Whether libswiftCore specifically carries the same header: UNVERIFIED (not stated in results; check the swift repo LICENSE and file headers).
- Implication for C2O: the Swift runtime source can be shipped under Apache-2.0 + Runtime Library Exception with notice obligations reduced for distributed binaries; we still keep the LICENSE text and attribution files for source distribution (exception covers binaries, not source redistribution). Counsel review recommended (sources say not legal advice). Also: Swift runtime ABI on macOS is stable only on Apple platforms; our OS would need its own port of the runtime's platform layer.
- Swift calling ObjC: Swift uses the same objc_msgSend / selector and class ABI for NSObject subclasses and @objc bridging; requires our ObjC runtime to be compatible with the metadata Swift emits (UNVERIFIED specifics).

## 6. CoreFoundation / Foundation options and licenses

- swift-corelibs-foundation: Apache-2.0 with Runtime Library Exception (CONFIRMED: Fuchsia mirror header, Debian copyright "Apache-2.0 with Library exception", SPDX Swift-exception). It includes a CoreFoundation directory; it builds for non-Darwin platforms. CONFIRMED that it is for non-Darwin builds. It is the most permissive large option.
- CF / CF-Lite (Apple, APSL 2.0): vendored copies cite CF-Lite 1153.18 (OS X 10.10.3) under APSL 2.0. CONFIRMED. Apple's apple-oss-distributions CF repo current status: UNVERIFIED. APSL 2.0 is a copyleft-ish license (source for modifications must be published when distributed). Using APSL code in a proprietary OS would be a licensing problem; read as spec only, as the brief says.
- OpenCFLite (neuhq/opencflite on GitHub, derived from CF-Lite): third-party extension. License: not checked; inherits APSL from CF-Lite. UNVERIFIED for its own additions.
- GNUstep base (libs-base): LGPL-2.1 (COPYING.LIB) per upstream and Debian (LGPL-2.1+); tools GPL-3+. One SourceForge listing says GPLv3; treated as inaccurate. CONFIRMED by repo and Debian. LGPL-2.1 means dynamic linking is fine with notice; static or statically-bundled copies need care. Also GNUstep's Foundation is an ObjC implementation: useful as a reference for runtime-agnostic Foundation behavior, but licensing is LGPL.
- Toll-free bridging: CFString and NSString share the isa-based dispatch model; CF_IS_OBJC historically tested whether isa is 0 (CF object) vs nonzero (ObjC object). A forum post says that no longer holds exactly. CONFIRMED that the historical rule is described as isa-based; the modern check: UNVERIFIED.
- Constant CFString literals in binaries: the symbol __CFConstantStringClassReference is referenced; Swift corelibs notes that on Darwin the class reference is set at link time to _NSCFConstantString. CONFIRMED (snippet). Per-string layout: a 4-field record of isa, flags, data pointer, length (the Swift shim describes isa, flags, str, length as layout-compatible with constant CFStrings on Darwin). CONFIRMED as a claim in a Swift shim snippet; field order and the flags value (GCC test suggests 1992 for constant strings, UNVERIFIED meaning) need a primary check. Historical forum proposals (2013 GNUstep, 2018) gave other layouts; not confirmed. Section name for these literals (__cfstring in __DATA): UNVERIFIED.
- Action: our CF layer should match the constant-string record exactly, since compiled binaries (Xcode) embed these records; verify by dumping a hello-world string with otool -s __DATA __cfstring.

## 7. AppKit

- Minimal app path (no nib): NSApplication shared (NSApplication sharedApplication) connects to the window server and display; set up an NSMenu as main menu; create NSWindow programmatically (initWithContentRect: style mask backing defer); set a delegate; call NSApp run. CONFIRMED by Cocoa-dev and developer forum snippets (older posts, 2005-2010, and a 2025/2026 forum thread on storyboard-free templates). Exact current recommended setup: UNVERIFIED against current NSApplication docs.
- NSApplicationMain: standard entry point used by Xcode templates; reads Info.plist principal class and MainMenu nib. UNVERIFIED for current behavior.
- Window server dependency: NSApplication needs the window server to consume events, so even a menu-only app depends on a WindowServer (Swift Forums snippet). CONFIRMED (snippet). Implication: C2O AppKit subset needs a window server before any "hello window".
- Nibs: compiled .nib files are NSKeyedArchiver binary plists (archives of object graphs with class names). Storyboards compile to .storyboardc bundles with nibs inside. UNVERIFIED (general knowledge); the format is worth reading from a real .nib before implementing a loader.
- Code-only UI: supported; nib loading is optional.
- SwiftUI: depends on closed frameworks (SwiftUI.framework, Combine parts, AttributeGraph). UNVERIFIED specifics for macOS 26; general claim that SwiftUI apps link closed system frameworks is well-known. Treat SwiftUI as out of scope for the first milestones.

## 8. Public docs list (URLs; read status)

- Apple Objective-C Runtime reference: https://developer.apple.com/documentation/objectivec/objective-c-runtime (title only; body not retrieved)
- Apple Objective-C Runtime Programming Guide: URL not fetched; UNVERIFIED that it is still current.
- clang ARC spec: https://clang.llvm.org/docs/AutomaticReferenceCounting.html (partial read)
- clang Block ABI: https://clang.llvm.org/docs/Block-ABI-Apple.html (read today)
- Apple objc4 source (APSL 2.0): https://github.com/apple-oss-distributions/objc4 (read today: license only)
- swift.org license: https://swift.org/legal/license.html (snippet)
- SPDX Swift-exception: https://spdx.org/licenses/Swift-exception.html (snippet)
- LLVM ARC runtime entry points (for the names list): https://llvm.org/doxygen/ARCRuntimeEntryPoints_8h_source.html (listed, not read)

## 9. Open items / next steps
1. Find a working objc4 tag on opensource.apple.com and read objc-runtime-new.h, objc-abi.h, objc-object.h to confirm section 1b, 2, 3 facts.
2. Read the tail of the clang ARC spec (offset 100000) for the runtime function list.
3. Dump undefined _objc_* / _NSConcreteStackBlock / __CFConstantStringClassReference symbols from a sample Xcode-built arm64 binary: that list is the real ABI surface we must provide.
4. Confirm libswiftCore license header and any Swift runtime files' headers.
5. Confirm current Apple CF repo status and license file in apple-oss-distributions.
6. Counsel check on APSL 2.0 (read-only spec use) and Apache+exception bundling.
