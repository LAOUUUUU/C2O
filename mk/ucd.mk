# c2o-text's Unicode part (T4, T5): the generated tables, UTF-8, grapheme
# clusters, line breaking and the bidirectional algorithm: host tests and the check that it builds
# freestanding for C2O user space.
#
# Works on its own:   make -f mk/ucd.mk test-ucd
# and is included by the root Makefile after HOST_TESTS, so the tests that
# need no Unicode files also run in `make test-host`.
#
#   test-ucd               hand-written tests, the fuzz, the freestanding check
#   test-ucd UCD_DIR=...   the same, then Unicode's conformance tests and a
#                          check that ucd_tables.c matches the files
#   ucd-tables UCD_DIR=... writes user/lib/text/ucd_tables.c again

B        ?= build
HOSTCC   ?= clang
UCD_CC   ?= clang
LLVM_NM  ?= llvm-nm
UCD_LD   ?= ld.lld
HOSTFLAGS ?= -std=c11 -D_DEFAULT_SOURCE -O1 -g -Wall -Wextra -Werror -Wno-format-nonliteral -Wno-format-security \
             -fsanitize=address,undefined -Ikernel/include -Itests/host

UCD_DIR_SRC := user/lib/text
# By name, not by wildcard: other parts of c2o-text share the folder.
UCD_SRC   := $(addprefix $(UCD_DIR_SRC)/,ucd_tables.c utf8.c grapheme.c linebreak.c bidi.c)
UCD_HDR   := $(UCD_DIR_SRC)/ucd.h $(UCD_DIR_SRC)/bidi.h tests/host/text/ucd_test.h
UCD_FLAGS := -I$(UCD_DIR_SRC) -fno-sanitize-recover=all
UCD_TESTS := $(B)/host/test_ucd_utf8 $(B)/host/test_ucd_grapheme $(B)/host/test_ucd_linebreak \
             $(B)/host/test_ucd_bidi \
             $(B)/host/fuzz_ucd

HOST_TESTS += $(UCD_TESTS)

$(B)/host/test_ucd_%: tests/host/text/test_ucd_%.c $(UCD_SRC) $(UCD_HDR) mk/ucd.mk
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) $(UCD_FLAGS) $(filter %.c,$^) -o $@
$(B)/host/fuzz_ucd $(B)/host/conform_ucd: $(B)/host/%: tests/host/text/%.c $(UCD_SRC) $(UCD_HDR) mk/ucd.mk
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) $(UCD_FLAGS) $(filter %.c,$^) -o $@

# Freestanding: compile with the user-program flags and allow only memset
# and memcpy as outside symbols.
UCD_UFLAGS := --target=aarch64-none-elf -ffreestanding -nostdlib -fno-pic -fno-stack-protector \
              -mcmodel=small -mno-outline-atomics -O2 -Wall -Wextra -Werror -std=c11 -I$(UCD_DIR_SRC)
UCD_UOBJ   := $(UCD_SRC:$(UCD_DIR_SRC)/%.c=$(B)/user/ucd/%.o)
$(B)/user/ucd/%.o: $(UCD_DIR_SRC)/%.c $(UCD_DIR_SRC)/ucd.h $(UCD_DIR_SRC)/bidi.h mk/ucd.mk
	@mkdir -p $(dir $@)
	$(UCD_CC) $(UCD_UFLAGS) -c $< -o $@
$(B)/user/ucd/freestanding.ok: $(UCD_UOBJ)
	$(UCD_LD) -r -o $(B)/user/ucd/libucd.o $(UCD_UOBJ)
	@syms=$$($(LLVM_NM) -u $(B)/user/ucd/libucd.o) || exit 1; \
	bad=$$(printf '%s\n' "$$syms" | awk 'NF {print $$NF}' | sort -u | grep -v -x -E 'memset|memcpy' || true); \
	if [ -n "$$bad" ]; then echo "ucd: outside symbols: $$bad"; exit 1; fi; touch $@

.PHONY: test-ucd ucd-tables
test-ucd: $(UCD_TESTS) $(B)/user/ucd/freestanding.ok $(if $(UCD_DIR),$(B)/host/conform_ucd)
	@for t in $(UCD_TESTS); do $$t || exit 1; done
ifneq ($(UCD_DIR),)
	$(B)/host/conform_ucd "$(UCD_DIR)"
	@mkdir -p $(B)/ucd
	python3 -I tools/mkucd.py "$(UCD_DIR)" $(B)/ucd
	cmp $(B)/ucd/ucd_tables.c $(UCD_DIR_SRC)/ucd_tables.c
	cmp $(B)/ucd/UNICODE-LICENSE.txt $(UCD_DIR_SRC)/UNICODE-LICENSE.txt
else
	@echo "ucd: conformance tests skipped (give UCD_DIR=<folder of Unicode 18.0.0 files>)"
endif

ucd-tables:
	@test -n "$(UCD_DIR)" || { echo "usage: make ucd-tables UCD_DIR=<folder>"; exit 1; }
	python3 -I tools/mkucd.py "$(UCD_DIR)"
