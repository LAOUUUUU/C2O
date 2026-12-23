# K11b (channels, wait-many, timers): host tests. Included by the root
# Makefile after HOST_TESTS. Our own rules.
HOST_TESTS += $(B)/host/test_timerst

$(B)/host/test_timerst: tests/host/test_timerst.c kernel/include/timerst.h
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) $(filter %.c,$^) -o $@

HOST_TESTS += $(B)/host/test_chan
$(B)/host/test_chan: tests/host/test_chan.c kernel/core/chanq.c kernel/include/chanq.h kernel/include/c2o_abi.h
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) $(filter %.c,$^) -o $@

# The boot timer self-test's verdict.
HOST_TESTS += $(B)/host/test_timercheck
$(B)/host/test_timercheck: tests/host/test_timercheck.c kernel/include/timercheck.h
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) $(filter %.c,$^) -o $@
