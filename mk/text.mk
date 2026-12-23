# c2o-text (G7): the text library's host tests and the check that it builds
# freestanding for C2O user space. Our own rules.
#
# Works on its own:   make -f mk/text.mk test-text
# and is included by the root Makefile after mk/gfx.mk (c2o-text draws into
# c2o-gfx paths and uses that file's compiler settings), so its tests also
# run in `make test-host`.
#
#   test-text      every text host test (ASan/UBSan) + the freestanding check

ifndef GFX_DIR
include mk/gfx.mk
endif

TEXT_DIR   := user/lib/text
TEXT_SRC   := $(wildcard $(TEXT_DIR)/*.c)
TEXT_HDR   := $(wildcard $(TEXT_DIR)/*.h)
TEXT_FLAGS := -I$(TEXT_DIR) -Itests/host/text
TEXT_TESTS := $(B)/host/test_text_font

HOST_TESTS += $(TEXT_TESTS)

$(B)/host/test_text_%: tests/host/text/test_text_%.c tests/host/text/font_build.h tests/host/gfx/gfx_test.h \
                       $(TEXT_SRC) $(TEXT_HDR) $(GFX_SRC) $(GFX_HDR) mk/gfx.mk mk/text.mk
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) -fsanitize=float-cast-overflow -fno-sanitize-recover=all $(GFX_FLAGS) $(TEXT_FLAGS) \
	    $(filter %.c,$^) -o $@

# Freestanding: compile with the user-program flags; linked with c2o-gfx's
# objects, only memset and memcpy may be left undefined.
TEXT_UOBJ := $(TEXT_SRC:$(TEXT_DIR)/%.c=$(B)/user/text/%.o)
$(B)/user/text/%.o: $(TEXT_DIR)/%.c $(TEXT_HDR) $(GFX_HDR) mk/gfx.mk mk/text.mk
	@mkdir -p $(dir $@)
	$(GFX_CC) $(GFX_UFLAGS) $(TEXT_FLAGS) -c $< -o $@
$(B)/user/text/freestanding.ok: $(TEXT_UOBJ) $(GFX_UOBJ)
	@mkdir -p $(dir $@)
	$(GFX_LD) -r -o $(B)/user/text/libtext.o $(TEXT_UOBJ) $(GFX_UOBJ)
	@bad=$$($(LLVM_NM) -u $(B)/user/text/libtext.o | awk '{print $$NF}' | sort -u | grep -v -x -E 'memset|memcpy' || true); \
	if [ -n "$$bad" ]; then echo "text: outside symbols: $$bad"; exit 1; fi; touch $@

.PHONY: test-text
test-text: $(TEXT_TESTS) $(B)/user/text/freestanding.ok
	@for t in $(TEXT_TESTS); do $$t || exit 1; done
