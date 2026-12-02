# K9 (threads, futex waits, signals, pipes): host tests. Included by the
# root Makefile after HOST_TESTS. Our own rules.
HOST_TESTS += $(B)/host/test_sigstate $(B)/host/test_pipebuf

$(B)/host/test_sigstate: tests/host/test_sigstate.c kernel/core/sigstate.c kernel/include/sigstate.h kernel/include/c2o_abi.h
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) tests/host/test_sigstate.c kernel/core/sigstate.c -o $@

$(B)/host/test_pipebuf: tests/host/test_pipebuf.c kernel/fs/pipebuf.c kernel/include/pipebuf.h
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) tests/host/test_pipebuf.c kernel/fs/pipebuf.c -o $@
