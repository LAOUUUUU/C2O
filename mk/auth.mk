# c2o-auth (U0): passwords, the user database and the audit log: host tests
# and the check that the library builds freestanding for C2O user space.
#
# Works on its own:   make -f mk/auth.mk test-auth
# and is included by the root Makefile after HOST_TESTS, so the tests also
# run in `make test-host`.
#
#   test-auth      every test under ASan/UBSan + the freestanding check
#   bench-auth     times one password check at -O2 with C2O's two costs

B        ?= build
HOSTCC   ?= clang
AUTH_CC  ?= clang
LLVM_NM  ?= llvm-nm
AUTH_LD  ?= ld.lld
HOSTFLAGS ?= -std=c11 -D_DEFAULT_SOURCE -O1 -g -Wall -Wextra -Werror -Wno-format-nonliteral -Wno-format-security \
             -fsanitize=address,undefined -Ikernel/include -Itests/host

AUTH_DIR   := user/lib/auth
AUTH_SRC   := $(wildcard $(AUTH_DIR)/*.c)
AUTH_HDR   := $(wildcard $(AUTH_DIR)/*.h) $(wildcard tests/host/auth/*.h) tests/host/check.h
AUTH_FLAGS := -I$(AUTH_DIR) -Itests/host/auth -I$(B)/auth -fno-sanitize-recover=all
AUTH_TESTS := $(B)/host/test_auth_hash $(B)/host/test_auth_phc $(B)/host/test_auth_db $(B)/host/test_auth_login \
              $(B)/host/test_auth_audit $(B)/host/fuzz_auth

HOST_TESTS += $(AUTH_TESTS)

# Answers from Python's hashlib, and Argon2id's from the `cryptography`
# module when this machine has it (else an empty table; argon2_known.h is
# always checked).
$(B)/auth/auth_hashes.h: tests/host/auth/gen_vectors.py
	@mkdir -p $(dir $@)
	python3 -I tests/host/auth/gen_vectors.py hashes > $@.tmp && mv $@.tmp $@
$(B)/auth/argon2_live.h: tests/host/auth/gen_vectors.py
	@mkdir -p $(dir $@)
	python3 -I tests/host/auth/gen_vectors.py argon2 9106 300 argon2_live > $@.tmp && mv $@.tmp $@

$(B)/host/test_auth_hash: $(B)/auth/auth_hashes.h $(B)/auth/argon2_live.h
$(B)/host/test_auth_%: tests/host/auth/test_auth_%.c $(AUTH_SRC) $(AUTH_HDR) mk/auth.mk
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) $(AUTH_FLAGS) $(filter %.c,$^) -o $@
$(B)/host/fuzz_auth: tests/host/auth/fuzz_auth.c $(AUTH_SRC) $(AUTH_HDR) mk/auth.mk
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) $(AUTH_FLAGS) $(filter %.c,$^) -o $@

# Freestanding: compile with the user-program flags and allow only memset
# and memcpy as outside symbols.
AUTH_UFLAGS := --target=aarch64-none-elf -ffreestanding -nostdlib -fno-pic -fno-stack-protector \
               -mcmodel=small -mno-outline-atomics -O2 -Wall -Wextra -Werror -std=c11 -I$(AUTH_DIR)
AUTH_UOBJ   := $(AUTH_SRC:$(AUTH_DIR)/%.c=$(B)/user/auth/%.o)
$(B)/user/auth/%.o: $(AUTH_DIR)/%.c $(wildcard $(AUTH_DIR)/*.h) mk/auth.mk
	@mkdir -p $(dir $@)
	$(AUTH_CC) $(AUTH_UFLAGS) -c $< -o $@
AUTH_FREE := tests/host/auth/freestanding.sh
$(B)/user/auth/freestanding.ok: $(AUTH_UOBJ) $(AUTH_FREE)
	$(AUTH_LD) -r -o $(B)/user/auth/libauth.o $(AUTH_UOBJ)
	sh $(AUTH_FREE) $(LLVM_NM) $(B)/user/auth/libauth.o
	@# The check itself: a missing, a failing and a silent nm, and an
	@# object with other symbols (one file of the library), are refused.
	@for nm in /nonexistent/nm false true; do \
	    if sh $(AUTH_FREE) $$nm $(B)/user/auth/libauth.o >/dev/null 2>&1; then echo "auth: the check passes with $$nm"; exit 1; fi; done
	@if sh $(AUTH_FREE) $(LLVM_NM) $(B)/user/auth/login.o >/dev/null; then echo "auth: the check misses outside symbols"; exit 1; fi
	@touch $@

.PHONY: test-auth bench-auth
test-auth: $(AUTH_TESTS) $(B)/user/auth/freestanding.ok
	@for t in $(AUTH_TESTS); do $$t || exit 1; done

$(B)/host/bench_auth: tests/host/auth/bench_auth.c $(AUTH_SRC) $(AUTH_HDR) mk/auth.mk
	@mkdir -p $(dir $@)
	$(HOSTCC) -std=c11 -D_DEFAULT_SOURCE -O2 -Wall -Wextra -Werror -I$(AUTH_DIR) $(filter %.c,$^) -o $@
bench-auth: $(B)/host/bench_auth
	$<
