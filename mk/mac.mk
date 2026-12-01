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

# ---- native helper programs for the boot cases (C2O ELF) ----
MAC_UPROGS := natgate macbusy
$(MAC_UPROGS:%=$(B)/mac/user/%.o): $(B)/mac/user/%.o: $(MAC_FIX)/src/%.c Makefile
	@mkdir -p $(dir $@)
	$(CC) $(UFLAGS) -c $< -o $@
$(MAC_UPROGS:%=$(B)/mac/user/%.elf): $(B)/mac/user/%.elf: $(B)/mac/user/%.o $(ULIB) user/user.ld
	$(ULD) -o $@ $(filter %.o,$^)

# ---- the signed mac pack: the module, the fixtures and the helpers ----
MAC_FIXTURES := hello errors unknown gate fault hello-fat hello-fat64 hello-signed lcmain intel hello-arm64e \
                intel-arm64e-fat
MAC_PACK := $(B)/packs/mac.c2pack
$(MAC_PACK): $(B)/mac/darwin.o $(MAC_FIXTURES:%=$(MAC_FIX)/%.macho) $(MAC_UPROGS:%=$(B)/mac/user/%.elf) \
             $(K7_KEY) tools/mkpack.py
	@mkdir -p $(dir $@)
	$(MKPACK) --name mac --version 0.1 --serial 1 --module $(B)/mac/darwin.o \
	  $(foreach f,$(MAC_FIXTURES),--exec $(MAC_FIX)/$(f).macho:test/$(f)) \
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
