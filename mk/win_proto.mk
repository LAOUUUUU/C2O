# c2o-win (G8): the window protocol's encoder and decoder, their host tests
# and the check that they build freestanding for C2O user space. Our own
# rules. (mk/win.mk is the Windows track's.)
#
# Works on its own:   make -f mk/win_proto.mk test-winproto
# and is included by the root Makefile after mk/gfx.mk (whose compiler
# settings it uses), so its tests also run in `make test-host`.
#
#   test-winproto    the host test (ASan/UBSan) + the freestanding check

ifndef GFX_DIR
include mk/gfx.mk
endif

WINPROTO_DIR   := user/lib/win
WINPROTO_SRC   := $(WINPROTO_DIR)/win_codec.c     # win_client.c makes system calls: mk/winserver.mk
WINPROTO_HDR   := $(wildcard $(WINPROTO_DIR)/*.h)
WINPROTO_TESTS := $(B)/host/test_win_codec

HOST_TESTS += $(WINPROTO_TESTS)

$(B)/host/test_win_codec: tests/host/win/test_win_codec.c tests/host/check.h $(WINPROTO_SRC) $(WINPROTO_HDR) \
                          mk/gfx.mk mk/win_proto.mk
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) -fno-sanitize-recover=all -I$(WINPROTO_DIR) $(filter %.c,$^) -o $@

# Freestanding: compile with the user-program flags and allow only memset
# and memcpy as outside symbols.
WINPROTO_UOBJ := $(WINPROTO_SRC:$(WINPROTO_DIR)/%.c=$(B)/user/winproto/%.o)
$(B)/user/winproto/%.o: $(WINPROTO_DIR)/%.c $(WINPROTO_HDR) mk/gfx.mk mk/win_proto.mk
	@mkdir -p $(dir $@)
	$(GFX_CC) $(GFX_UFLAGS) -I$(WINPROTO_DIR) -c $< -o $@
$(B)/user/winproto/freestanding.ok: $(WINPROTO_UOBJ)
	$(GFX_LD) -r -o $(B)/user/winproto/libwinproto.o $(WINPROTO_UOBJ)
	$(LLVM_NM) -u $(B)/user/winproto/libwinproto.o > $(B)/user/winproto/undefined.txt
	@bad=$$(awk '{print $$NF}' $(B)/user/winproto/undefined.txt | sort -u | grep -v -x -E 'memset|memcpy' || true); \
	if [ -n "$$bad" ]; then echo "winproto: outside symbols: $$bad"; exit 1; fi; touch $@

.PHONY: test-winproto
test-winproto: $(WINPROTO_TESTS) $(B)/user/winproto/freestanding.ok
	@for t in $(WINPROTO_TESTS); do $$t || exit 1; done
