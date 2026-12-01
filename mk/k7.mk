# K7 (modules and packs) host tests and kernel compile checks.
# Included by the root Makefile (`make test-k7`); also works on its own
# (`make -f mk/k7.mk test-k7`). Runs on the box, never the Mac.
K7_CC   ?= clang
K7_B    ?= build
K7_HOSTFLAGS := -std=c11 -O1 -g -Wall -Wextra -Werror -Wno-format-nonliteral -Wno-format-security \
                -fsanitize=address,undefined -fno-sanitize-recover=undefined \
                -Ikernel/include -Itests/host -I$(K7_B)/k7
# The kernel's own flags (Makefile KFLAGS + KSTACK), to prove the new files
# build freestanding for aarch64 before part 2 links them in.
K7_KFLAGS := --target=aarch64-none-elf -ffreestanding -fno-builtin -nostdlib -mgeneral-regs-only \
             -fno-stack-protector -fno-pic -mcmodel=small -mno-outline-atomics -DC2O_KERNEL \
             -O2 -Wall -Wextra -Werror -Ikernel/include -Wframe-larger-than=4096 -Wvla -ffixed-x18 -std=c11

# The pure files (no kernel services): the rest of kernel/module/ is
# kernel code built by the root Makefile.
K7_KSRC := $(wildcard kernel/lib/crypto/*.c) kernel/module/c2sig.c kernel/module/c2pack.c kernel/module/modload.c
K7_KOBJ := $(K7_KSRC:%.c=$(K7_B)/k7/kobj/%.o)

K7_TESTS := $(K7_B)/k7/test_sha512

$(K7_B)/k7/kobj/%.o: %.c mk/k7.mk
	@mkdir -p $(dir $@)
	$(K7_CC) $(K7_KFLAGS) -c $< -o $@

$(K7_B)/k7/sha512_vectors.h: tests/host/k7/gen_vectors.py
	@mkdir -p $(dir $@)
	python3 -I tests/host/k7/gen_vectors.py sha512 > $@

$(K7_B)/k7/test_sha512: tests/host/test_sha512.c kernel/lib/crypto/sha512.c $(K7_B)/k7/sha512_vectors.h
	@mkdir -p $(dir $@)
	$(K7_CC) $(K7_HOSTFLAGS) $(filter %.c,$^) -o $@

K7_TESTS += $(K7_B)/k7/test_ed25519
$(K7_B)/k7/ed25519_vectors.h: tests/host/k7/gen_vectors.py tools/mkpack.py
	@mkdir -p $(dir $@)
	python3 -I tests/host/k7/gen_vectors.py ed25519 > $@.tmp && mv $@.tmp $@

$(K7_B)/k7/test_ed25519: tests/host/test_ed25519.c kernel/lib/crypto/ed25519.c kernel/lib/crypto/sha512.c $(K7_B)/k7/ed25519_vectors.h
	@mkdir -p $(dir $@)
	$(K7_CC) $(K7_HOSTFLAGS) $(filter %.c,$^) -o $@

K7_TESTS += $(K7_B)/k7/test_field
$(K7_B)/k7/field_vectors.h: tests/host/k7/gen_vectors.py tools/mkpack.py
	@mkdir -p $(dir $@)
	python3 -I tests/host/k7/gen_vectors.py field > $@.tmp && mv $@.tmp $@

$(K7_B)/k7/test_field: tests/host/test_field.c kernel/lib/crypto/ed25519.c kernel/lib/crypto/sha512.c $(K7_B)/k7/field_vectors.h
	@mkdir -p $(dir $@)
	$(K7_CC) $(K7_HOSTFLAGS) tests/host/test_field.c kernel/lib/crypto/sha512.c -o $@

K7_TESTS += $(K7_B)/k7/test_c2pack
$(K7_B)/k7/pack_cases.h: tests/host/k7/gen_vectors.py tools/mkpack.py
	@mkdir -p $(dir $@)
	python3 -I tests/host/k7/gen_vectors.py packs $(K7_B)/k7/packs > $@.tmp && mv $@.tmp $@

$(K7_B)/k7/test_c2pack: tests/host/test_c2pack.c kernel/module/c2pack.c kernel/module/c2sig.c \
                        kernel/lib/crypto/ed25519.c kernel/lib/crypto/sha512.c $(K7_B)/k7/pack_cases.h
	@mkdir -p $(dir $@)
	$(K7_CC) $(K7_HOSTFLAGS) $(filter %.c,$^) -o $@

K7_TESTS += $(K7_B)/k7/test_module
$(K7_B)/k7/test_module: tests/host/test_module.c kernel/module/modload.c kernel/include/module.h kernel/include/kernel.h
	@mkdir -p $(dir $@)
	$(K7_CC) $(K7_HOSTFLAGS) -DK7_BUILD='"$(K7_B)"' $(filter %.c,$^) -o $@

# Real clang-built modules: our loader vs ld.lld, byte for byte.
$(K7_B)/k7/modlink: tests/host/k7/modlink.c kernel/module/modload.c kernel/include/module.h kernel/include/kernel.h
	@mkdir -p $(dir $@)
	$(K7_CC) $(K7_HOSTFLAGS) $(filter %.c,$^) -o $@
.PHONY: k7-oracle
k7-oracle: $(K7_B)/k7/modlink
	python3 -I tests/host/k7/lld_oracle.py $(K7_B)

k7-kcheck: $(K7_KOBJ)
	python3 -I tests/host/k7/kcheck.py $(K7_KOBJ)

# Last, so every K7_TESTS += above is in the list.
.PHONY: test-k7 k7-kcheck
# The oracle runs first: test_module also fuzzes the objects it builds.
test-k7: k7-kcheck $(K7_TESTS) $(K7_B)/k7/modlink
	python3 -I tests/host/k7/lld_oracle.py $(K7_B)
	@for t in $(K7_TESTS); do $$t || exit 1; done
	python3 -I tests/host/k7/test_mkpack.py $(K7_B)
