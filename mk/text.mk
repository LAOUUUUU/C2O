# c2o-text (G7): the text library's host tests and the check that it builds
# freestanding for C2O user space. Our own rules.
#
# Works on its own:   make -f mk/text.mk test-text
# and is included by the root Makefile after mk/gfx.mk (c2o-text draws into
# c2o-gfx paths and uses that file's compiler settings), so its tests also
# run in `make test-host`.
#
#   test-text      every text host test (ASan/UBSan) + the freestanding check
#   test-text-fonts FONT_DIR=<dir> [STATIC_DIR=<dir>]
#                  the reader against real variable fonts, which aren't in
#                  the repository; not part of test-host

ifndef GFX_DIR
include mk/gfx.mk
endif

TEXT_DIR   := user/lib/text
TEXT_SRC   := $(wildcard $(TEXT_DIR)/*.c)
TEXT_HDR   := $(wildcard $(TEXT_DIR)/*.h)
TEXT_FLAGS := -I$(TEXT_DIR) -Itests/host/text
TEXT_TESTS := $(B)/host/test_text_font $(B)/host/test_text_var $(B)/host/test_text_shape \
              $(B)/host/test_text_layout $(B)/host/test_text_layout_model $(B)/host/test_text_draw \
              $(B)/host/test_text_fuzz $(B)/host/test_text_bounds

TEXT_FONTS := $(B)/host/test_text_fonts

HOST_TESTS += $(TEXT_TESTS)

$(B)/host/test_text_%: tests/host/text/test_text_%.c tests/host/text/font_build.h tests/host/text/font_var_build.h \
                       tests/host/text/font_layout_build.h tests/host/text/layout_fonts.h \
                       tests/host/gfx/gfx_test.h \
                       $(TEXT_SRC) $(TEXT_HDR) $(GFX_SRC) $(GFX_HDR) mk/gfx.mk mk/text.mk
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) -fsanitize=float-cast-overflow -fno-sanitize-recover=all $(GFX_FLAGS) $(TEXT_FLAGS) \
	    $(filter %.c,$^) -o $@

# Real fonts: the same flags, but not in TEXT_TESTS, as it needs files.
.PHONY: test-text-fonts
test-text-fonts: $(TEXT_FONTS)
	@if [ -z "$(FONT_DIR)" ]; then echo "usage: make test-text-fonts FONT_DIR=<dir> [STATIC_DIR=<dir>]"; exit 2; fi
	@$(TEXT_FONTS) "$(FONT_DIR)" "$(STATIC_DIR)"

# Freestanding: compile with the user-program flags; linked with c2o-gfx's
# objects, only memset and memcpy may be left undefined.
TEXT_UOBJ := $(TEXT_SRC:$(TEXT_DIR)/%.c=$(B)/user/text/%.o)
$(B)/user/text/%.o: $(TEXT_DIR)/%.c $(TEXT_HDR) $(GFX_HDR) mk/gfx.mk mk/text.mk
	@mkdir -p $(dir $@)
	$(GFX_CC) $(GFX_UFLAGS) $(TEXT_FLAGS) -c $< -o $@
$(B)/user/text/freestanding.ok: $(TEXT_UOBJ) $(GFX_UOBJ)
	@mkdir -p $(dir $@)
	$(GFX_LD) -r -o $(B)/user/text/libtext.o $(TEXT_UOBJ) $(GFX_UOBJ)
	@syms=$$($(LLVM_NM) -u $(B)/user/text/libtext.o) || exit 1; \
	bad=$$(printf '%s\n' "$$syms" | awk 'NF {print $$NF}' | sort -u | grep -v -x -E 'memset|memcpy' || true); \
	if [ -n "$$bad" ]; then echo "text: outside symbols: $$bad"; exit 1; fi; touch $@

.PHONY: test-text
test-text: $(TEXT_TESTS) $(B)/user/text/freestanding.ok
	@for t in $(TEXT_TESTS); do $$t || exit 1; done
