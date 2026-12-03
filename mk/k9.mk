# K9 (threads, futex waits, signals, pipes): host tests. Included by the
# root Makefile after HOST_TESTS. Our own rules.
HOST_TESTS += $(B)/host/test_sigstate $(B)/host/test_pipebuf

$(B)/host/test_sigstate: tests/host/test_sigstate.c kernel/core/sigstate.c kernel/include/sigstate.h kernel/include/c2o_abi.h
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) tests/host/test_sigstate.c kernel/core/sigstate.c -o $@

$(B)/host/test_pipebuf: tests/host/test_pipebuf.c kernel/fs/pipebuf.c kernel/include/pipebuf.h
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) tests/host/test_pipebuf.c kernel/fs/pipebuf.c -o $@

# The k9test module (tests/boot/packs/k9test_mod.c: a personality with
# version 2 fault/signal/thread hooks, svc #0x7B) and its program
# (user/k9pers.c, its library built for that gate), in /share/modules and
# /bin of development builds, as K7/K8 put their test modules there.
ifeq ($(C2O_DEV_KEYS),1)
K9_ULIB := $(B)/user/k9/crt0.o $(B)/user/k9/lib.o $(B)/user/k9/thr.o $(B)/user/lib/note_k9.o
$(B)/user/k9/%.o: user/lib/%.c Makefile mk/k9.mk
	@mkdir -p $(dir $@)
	$(CC) $(UFLAGS) -DC2O_USER_SVC=0x7B -c $< -o $@
$(B)/user/k9/%.o: user/lib/%.S Makefile mk/k9.mk
	@mkdir -p $(dir $@)
	$(CC) $(UFLAGS) -DC2O_USER_SVC=0x7B -c $< -o $@
$(B)/user/k9/k9pers.o: user/k9pers.c Makefile mk/k9.mk
	@mkdir -p $(dir $@)
	$(CC) $(UFLAGS) -DC2O_USER_SVC=0x7B -c $< -o $@
$(B)/user/k9/k9pers_asm.o: user/k9pers_asm.S Makefile mk/k9.mk
	@mkdir -p $(dir $@)
	$(CC) $(UFLAGS) -c $< -o $@
$(B)/user/k9pers.elf: $(B)/user/k9/k9pers.o $(B)/user/k9/k9pers_asm.o $(K9_ULIB) user/user.ld
	$(ULD) -o $@ $(filter %.o,$^)
$(B)/packs/k9test.o: tests/boot/packs/k9test_mod.c Makefile mk/k9.mk
	@mkdir -p $(dir $@)
	$(CC) $(MODFLAGS) -c $< -o $@
$(B)/initfs.img: $(B)/packs/k9test.o $(B)/user/k9pers.elf
INITFS_EXTRA_ARGS += file:share/modules/k9test.o=$(B)/packs/k9test.o file:bin/k9pers=$(B)/user/k9pers.elf
endif
