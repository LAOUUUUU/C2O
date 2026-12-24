# c2o-gfx (G6): the CPU drawing library's host tests, its benchmark and
# the check that it builds freestanding for C2O user space. Our own rules.
#
# Works on its own:   make -f mk/gfx.mk test-gfx
# and is included by the root Makefile after HOST_TESTS, so its tests also
# run in `make test-host`.
#
#   test-gfx       every gfx host test (ASan/UBSan) + the freestanding check
#   bench-gfx      the single-thread speed table (-O2, no sanitizers);
#                  run it on a quiet machine
#   gfx-goldens    writes every golden scene as PPM into build/gfx/ to look at

B        ?= build
HOSTCC   ?= clang
GFX_CC   ?= clang
LLVM_NM  ?= llvm-nm
GFX_LD   ?= ld.lld
HOSTFLAGS ?= -std=c11 -D_DEFAULT_SOURCE -O1 -g -Wall -Wextra -Werror -Wno-format-nonliteral -Wno-format-security \
             -fsanitize=address,undefined -Ikernel/include -Itests/host

GFX_DIR   := user/lib/gfx
GFX_SRC   := $(wildcard $(GFX_DIR)/*.c)
GFX_HDR   := $(wildcard $(GFX_DIR)/*.h)
# No contraction into fused multiply-add: the same pixels on every compiler.
GFX_FLAGS := -ffp-contract=off -fno-math-errno -I$(GFX_DIR) -Itests/host/gfx
GFX_TESTS := $(B)/host/test_gfx_math $(B)/host/test_gfx_color $(B)/host/test_gfx_path \
             $(B)/host/test_gfx_raster $(B)/host/test_gfx_canvas $(B)/host/test_gfx_glass

HOST_TESTS += $(GFX_TESTS)

$(B)/host/test_gfx_%: tests/host/gfx/test_gfx_%.c tests/host/gfx/gfx_test.h $(GFX_SRC) $(GFX_HDR) mk/gfx.mk
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) -fsanitize=float-cast-overflow -fno-sanitize-recover=all $(GFX_FLAGS) $(filter %.c,$^) -o $@

# The benchmark: release flags, no sanitizers.
$(B)/gfx/bench_gfx: tests/host/gfx/bench_gfx.c $(GFX_SRC) $(GFX_HDR) mk/gfx.mk
	@mkdir -p $(dir $@)
	$(HOSTCC) -std=c11 -O2 -Wall -Wextra -Werror $(GFX_FLAGS) $(filter %.c,$^) -o $@

# Freestanding: compile with the user-program flags and allow only memset
# and memcpy as outside symbols.
GFX_UFLAGS := --target=aarch64-none-elf -ffreestanding -nostdlib -fno-pic -fno-stack-protector \
              -mcmodel=small -mno-outline-atomics -O2 -Wall -Wextra -Werror -std=c11 $(GFX_FLAGS)
GFX_UOBJ   := $(GFX_SRC:$(GFX_DIR)/%.c=$(B)/user/gfx/%.o)
$(B)/user/gfx/%.o: $(GFX_DIR)/%.c $(GFX_HDR) mk/gfx.mk
	@mkdir -p $(dir $@)
	$(GFX_CC) $(GFX_UFLAGS) -c $< -o $@
# The objects are linked into one relocatable first, so only symbols from
# outside the library stay undefined.
$(B)/user/gfx/freestanding.ok: $(GFX_UOBJ)
	$(GFX_LD) -r -o $(B)/user/gfx/libgfx.o $(GFX_UOBJ)
	@syms=$$($(LLVM_NM) -u $(B)/user/gfx/libgfx.o) || { echo "gfx: $(LLVM_NM) failed"; exit 1; }; \
	bad=$$(printf '%s\n' "$$syms" | awk 'NF {print $$NF}' | sort -u | grep -v -x -E 'memset|memcpy' || true); \
	if [ -n "$$bad" ]; then echo "gfx: outside symbols: $$bad"; exit 1; fi; touch $@

.PHONY: test-gfx bench-gfx gfx-goldens
test-gfx: $(GFX_TESTS) $(B)/user/gfx/freestanding.ok
	@for t in $(GFX_TESTS); do $$t || exit 1; done
	@# The freestanding check itself: without its symbol lister it must fail.
	@if $(MAKE) -f mk/gfx.mk B=$(B)/no-nm LLVM_NM=c2o-no-such-nm $(B)/no-nm/user/gfx/freestanding.ok >/dev/null 2>&1; \
	then echo "gfx: the freestanding check passes without llvm-nm"; exit 1; fi

bench-gfx: $(B)/gfx/bench_gfx
	$(B)/gfx/bench_gfx

gfx-goldens: $(B)/host/test_gfx_canvas $(B)/host/test_gfx_glass
	@mkdir -p $(B)/gfx
	GFX_WRITE_PPM=$(B)/gfx $(B)/host/test_gfx_canvas
	GFX_WRITE_PPM=$(B)/gfx $(B)/host/test_gfx_glass
