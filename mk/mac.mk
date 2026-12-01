# Mac track (M1): the darwin pack's host tests, its kernel module, the
# signed mac pack and its boot cases. Included by the root Makefile
# (one line); `make test-mac` runs the host side, `make test-mac-boot`
# the boot cases. The Mach-O fixtures are committed (tests/fixtures/mac,
# built on a Mac by tools/mac/mkfixtures.sh): nothing here needs Apple's
# tools.
MAC_SRC  := packs/mac
MAC_FIX  := tests/fixtures/mac
MAC_HOSTFLAGS := $(HOSTFLAGS) -fno-sanitize-recover=undefined -I$(MAC_SRC)

MAC_TESTS := $(B)/host/test_macho

$(B)/host/test_macho: tests/host/test_macho.c $(MAC_SRC)/macho.c $(MAC_SRC)/macho.h $(wildcard $(MAC_FIX)/*.macho)
	@mkdir -p $(dir $@)
	$(HOSTCC) $(MAC_HOSTFLAGS) -DFIXDIR='"$(MAC_FIX)"' $(filter %.c,$^) -o $@

MAC_TESTS += $(B)/host/test_macho_darwin
$(B)/host/test_macho_darwin: tests/host/test_macho_darwin.c $(MAC_SRC)/darwin_sys.c $(MAC_SRC)/darwin_sys.h
	@mkdir -p $(dir $@)
	$(HOSTCC) $(MAC_HOSTFLAGS) $(filter %.c,$^) -o $@

.PHONY: test-mac
test-mac: $(MAC_TESTS)
	@for t in $(MAC_TESTS); do $$t || exit 1; done
