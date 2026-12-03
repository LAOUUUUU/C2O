# Mac track (M1): the darwin pack's host tests, its kernel module (module
# API 2, built with the kernel's module flags), the signed mac pack and its
# boot cases. Included by the root Makefile (one line); `make test-mac`
# runs the host side, `make test-mac-boot` the boot cases. The Mach-O fixtures are committed (tests/fixtures/mac,
# built on a Mac by tools/mac/mkfixtures.sh): nothing here needs Apple's
# tools.
MAC_SRC  := packs/mac
MAC_FIX  := tests/fixtures/mac
MAC_HOSTFLAGS := $(HOSTFLAGS) -fno-sanitize-recover=undefined -I$(MAC_SRC)
MAC_KHDRS := $(wildcard kernel/include/*.h) tests/host/check.h

MAC_TESTS := $(B)/host/test_macho

# With the kernel's own image check (binfmt.c, and what it links with).
$(B)/host/test_macho: tests/host/test_macho.c $(MAC_SRC)/macho.c kernel/core/binfmt.c kernel/core/personality.c \
                      kernel/core/registry.c $(MAC_SRC)/macho.h $(wildcard $(MAC_FIX)/*.macho) $(MAC_KHDRS)
	@mkdir -p $(dir $@)
	$(HOSTCC) $(MAC_HOSTFLAGS) -DFIXDIR='"$(MAC_FIX)"' $(filter %.c,$^) -o $@

MAC_TESTS += $(B)/host/test_macho_darwin
$(B)/host/test_macho_darwin: tests/host/test_macho_darwin.c $(MAC_SRC)/darwin_sys.c $(MAC_SRC)/darwin_sys.h $(MAC_KHDRS)
	@mkdir -p $(dir $@)
	$(HOSTCC) $(MAC_HOSTFLAGS) $(filter %.c,$^) -o $@

# ---- M2: libSystem v0 on the host (every name prefixed c2o_, system
# calls from tests/host/ls_shim.c): tests/host/test_ls_*.c each link all of
# packs/mac/libsystem/*.c, so every file there must build on the host.
LS_SRC := $(MAC_SRC)/libsystem
LS_C := $(wildcard $(LS_SRC)/*.c)
LS_HOSTFLAGS := $(MAC_HOSTFLAGS) -DLS_HOST_TEST -I$(LS_SRC)
LS_TESTS := $(patsubst tests/host/%.c,$(B)/host/%,$(wildcard tests/host/test_ls_*.c))
$(LS_TESTS): $(B)/host/test_ls_%: tests/host/test_ls_%.c $(LS_C) tests/host/ls_shim.c $(LS_SRC)/ls.h $(MAC_KHDRS)
	@mkdir -p $(dir $@)
	$(HOSTCC) $(LS_HOSTFLAGS) $(filter %.c,$^) -o $@
MAC_TESTS += $(LS_TESTS)

# ---- M2: dyld's fixup walker and trie reader on the host, against
# llvm-objdump's reading of real files (Xcode-built fixtures, our dyld, our
# libSystem, the SDK-free program) at several slides, plus a fuzz.
LLVM_OBJDUMP ?= llvm-objdump
DYLD_REAL := lcmain=$(MAC_FIX)/lcmain.macho tables=$(MAC_FIX)/m2-tables.macho file=$(MAC_FIX)/m2-file.macho \
             printf=$(MAC_FIX)/m2-printf.macho dyld=$(B)/mac/dyld-obj/dyld.pie \
             libSystem=$(B)/mac/root/usr/lib/libSystem.B.dylib tbdhello=$(B)/mac/tbdhello
DYLD_ORACLE := $(foreach r,$(DYLD_REAL),$(B)/mac/oracle/$(firstword $(subst =, ,$(r))).fixups)
$(B)/mac/oracle/%.fixups: $(MAC_FIX)/m2-%.macho
	@mkdir -p $(dir $@)
	$(LLVM_OBJDUMP) --macho --dyld-info $< > $@
	$(LLVM_OBJDUMP) --macho --exports-trie $< > $(@:.fixups=.exports)
$(B)/mac/oracle/lcmain.fixups: $(MAC_FIX)/lcmain.macho
$(B)/mac/oracle/dyld.fixups: $(B)/mac/dyld-obj/dyld.pie
$(B)/mac/oracle/libSystem.fixups: $(B)/mac/root/usr/lib/libSystem.B.dylib
$(B)/mac/oracle/tbdhello.fixups: $(B)/mac/tbdhello
$(B)/mac/oracle/lcmain.fixups $(B)/mac/oracle/dyld.fixups $(B)/mac/oracle/libSystem.fixups $(B)/mac/oracle/tbdhello.fixups:
	@mkdir -p $(dir $@)
	$(LLVM_OBJDUMP) --macho --dyld-info $< > $@
	$(LLVM_OBJDUMP) --macho --exports-trie $< > $(@:.fixups=.exports)
MAC_TESTS += $(B)/host/test_dyld
$(B)/host/test_dyld: tests/host/test_dyld.c $(MAC_SRC)/dyld/fixups.c $(MAC_SRC)/dyld/fixups.h $(DYLD_ORACLE) tests/host/check.h
	@mkdir -p $(dir $@)
	$(HOSTCC) $(MAC_HOSTFLAGS) -I$(MAC_SRC)/dyld -DORACLE='"$(B)/mac/oracle"' -DDYLD_FILES='"$(DYLD_REAL)"' \
	  $(filter %.c,$^) -o $@

# Header dependencies of the module and helpers (-MMD from the kernel's and
# the user programs' flags): a changed kernel header rebuilds the module.
-include $(MAC_MOD_OBJ:.o=.d) $(wildcard $(B)/mac/user/*.d)

.PHONY: test-mac
test-mac: $(MAC_TESTS)
	@for t in $(MAC_TESTS); do $$t || exit 1; done

# ---- the kernel module: the three files linked into one relocatable ----
# Static pattern rules (not the root Makefile's $(B)/%.o, which make 3.81
# would pick first), with the module flags K7 uses for its test module.
MAC_MOD_SRC := macho darwin_sys darwin
MAC_MOD_OBJ := $(MAC_MOD_SRC:%=$(B)/mac/mod/%.o)
$(MAC_MOD_OBJ): $(B)/mac/mod/%.o: $(MAC_SRC)/%.c $(wildcard $(MAC_SRC)/*.h) Makefile mk/mac.mk
	@mkdir -p $(dir $@)
	$(CC) $(MODFLAGS) -I$(MAC_SRC) -c $< -o $@
$(B)/mac/darwin.o: $(MAC_MOD_OBJ)
	$(LD) -r -o $@ $^

# ---- M2: c2o-dyld and libSystem v0, Mach-O files built with clang +
# ld64.lld (no Apple SDK, headers or libraries). dyld is linked as a PIE with
# no libraries and turned into an MH_DYLINKER by tools/mac/mkdylinker.py
# (ld64.lld can't write one); -fno-jump-tables because it runs before its
# own pointers are rebased (packs/mac/dyld/fixups.h).
LD64 ?= ld64.lld
DARWIN_CLANG_RES := $(shell $(CC) -print-resource-dir)
DARWIN_CFLAGS := -target arm64-apple-macos13.0 -ffreestanding -nostdinc -isystem $(DARWIN_CLANG_RES)/include \
                 -fno-builtin -fvisibility=hidden -fno-stack-protector -fno-common -O2 -g0 -std=c11 \
                 -Wall -Wextra -Werror
DARWIN_LDFLAGS := -arch arm64 -platform_version macos 13.0 13.0 -fixup_chains
DYLD_SRC := $(MAC_SRC)/dyld
DYLD_COBJ := $(B)/mac/dyld-obj/fixups.o $(B)/mac/dyld-obj/dyld.o
$(DYLD_COBJ): $(B)/mac/dyld-obj/%.o: $(DYLD_SRC)/%.c $(DYLD_SRC)/fixups.h Makefile mk/mac.mk
	@mkdir -p $(dir $@)
	$(CC) $(DARWIN_CFLAGS) -fno-jump-tables -c $< -o $@
$(B)/mac/dyld-obj/start.o: $(DYLD_SRC)/start.S Makefile mk/mac.mk
	@mkdir -p $(dir $@)
	$(CC) -target arm64-apple-macos13.0 -c $< -o $@
$(B)/mac/dyld-obj/dyld.pie: $(DYLD_COBJ) $(B)/mac/dyld-obj/start.o
	$(LD64) $(DARWIN_LDFLAGS) -e __dyld_start -no_adhoc_codesign -o $@ $^
MAC_ROOT := $(B)/mac/root
$(MAC_ROOT)/usr/lib/dyld: $(B)/mac/dyld-obj/dyld.pie tools/mac/mkdylinker.py
	@mkdir -p $(dir $@)
	python3 tools/mac/mkdylinker.py $< $@

LS_OBJ := $(LS_C:$(LS_SRC)/%.c=$(B)/mac/ls-obj/%.o)
$(LS_OBJ): $(B)/mac/ls-obj/%.o: $(LS_SRC)/%.c $(LS_SRC)/ls.h Makefile mk/mac.mk
	@mkdir -p $(dir $@)
	$(CC) $(DARWIN_CFLAGS) -I$(LS_SRC) -c $< -o $@
$(B)/mac/ls-obj/sys.o: $(LS_SRC)/sys.S Makefile mk/mac.mk
	@mkdir -p $(dir $@)
	$(CC) -target arm64-apple-macos13.0 -c $< -o $@
$(MAC_ROOT)/usr/lib/libSystem.B.dylib: $(LS_OBJ) $(B)/mac/ls-obj/sys.o
	@mkdir -p $(dir $@)
	$(LD64) $(DARWIN_LDFLAGS) -dylib -install_name /usr/lib/libSystem.B.dylib -current_version 1.0 \
	  -compatibility_version 1.0 -o $@ $^
# What programs link against instead of Apple's .tbd: our own export list.
$(MAC_ROOT)/usr/lib/libSystem.tbd: $(MAC_ROOT)/usr/lib/libSystem.B.dylib tools/mac/mktbd.py
	python3 tools/mac/mktbd.py $< /usr/lib/libSystem.B.dylib $@

# A program linked without the Apple SDK: clang + ld64.lld against our .tbd.
$(B)/mac/tbdhello.o: $(MAC_FIX)/src/m2/tbdhello.c Makefile mk/mac.mk
	@mkdir -p $(dir $@)
	$(CC) -target arm64-apple-macos13.0 -O1 -c $< -o $@
$(B)/mac/tbdhello: $(B)/mac/tbdhello.o $(MAC_ROOT)/usr/lib/libSystem.tbd
	$(LD64) $(DARWIN_LDFLAGS) $^ -o $@

.PHONY: mac-dyld
MAC_LIBS := $(MAC_ROOT)/usr/lib/dyld $(MAC_ROOT)/usr/lib/libSystem.B.dylib $(MAC_ROOT)/usr/lib/libSystem.tbd
mac-dyld: $(MAC_LIBS) $(B)/mac/tbdhello

# ---- native helper programs for the boot cases (C2O ELF) ----
MAC_UPROGS := natgate macbusy macrun
$(MAC_UPROGS:%=$(B)/mac/user/%.o): $(B)/mac/user/%.o: $(MAC_FIX)/src/%.c Makefile
	@mkdir -p $(dir $@)
	$(CC) $(UFLAGS) -c $< -o $@
$(MAC_UPROGS:%=$(B)/mac/user/%.elf): $(B)/mac/user/%.elf: $(B)/mac/user/%.o $(ULIB) user/user.ld
	$(ULD) -o $@ $(filter %.o,$^)

# ---- the signed mac pack: the module, the fixtures and the helpers ----
MAC_FIXTURES := hello errors unknown gate fault hello-fat hello-fat64 hello-signed lcmain intel hello-arm64e \
                intel-arm64e-fat \
                m2-hello m2-args m2-printf m2-malloc m2-file m2-tables m2-raw m2-badptr m2-missfn m2-missdata m2-weak \
                m2-needlib m2-old
MAC_PACK := $(B)/packs/mac.c2pack
# M2: dyld and libSystem under usr/lib/ (the kernel maps /packs/mac/usr/lib/dyld;
# dyld maps /usr/lib/<name> from /packs/mac/usr/lib/<name>), the .tbd to
# link against, and the SDK-free program.
$(MAC_PACK): $(B)/mac/darwin.o $(MAC_FIXTURES:%=$(MAC_FIX)/%.macho) $(MAC_UPROGS:%=$(B)/mac/user/%.elf) \
             $(MAC_LIBS) $(B)/mac/tbdhello $(K7_KEY) tools/mkpack.py
	@mkdir -p $(dir $@)
	$(MKPACK) --name mac --version 0.2 --serial 2 --module $(B)/mac/darwin.o \
	  --lib $(MAC_ROOT)/usr/lib/dyld:usr/lib/dyld \
	  --lib $(MAC_ROOT)/usr/lib/libSystem.B.dylib:usr/lib/libSystem.B.dylib \
	  --file $(MAC_ROOT)/usr/lib/libSystem.tbd:usr/lib/libSystem.tbd \
	  $(foreach f,$(MAC_FIXTURES),--exec $(MAC_FIX)/$(f).macho:test/$(f)) \
	  --exec $(B)/mac/tbdhello:test/m2-tbdhello \
	  $(foreach p,$(MAC_UPROGS),--exec $(B)/mac/user/$(p).elf:test/$(p)) -o $@

# The pack goes into the development initfs as /share/packs/mac.c2pack
# (K8's INITFS_EXTRA_ARGS; dev-key builds only, like K7's test packs).
ifeq ($(C2O_DEV_KEYS),1)
INITFS_EXTRA_ARGS += file:share/packs/mac.c2pack=$(MAC_PACK)
$(B)/initfs.img: $(MAC_PACK)
endif

.PHONY: test-mac-boot mac-pack
mac-pack: $(MAC_PACK)
# Just the Mac boot cases (tests/boot/cases.d/mac.sh, also part of
# `make test-boot`). HVF: `HVF=1 sh tools/mac/boot.sh build/c2o.img`.
test-mac-boot: $(B)/c2o.img
	ONLY='^mac-' sh tests/boot/run.sh $(B)/c2o.img
