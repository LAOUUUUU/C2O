# K11b (channels, wait-many, timers): host tests. Included by the root
# Makefile after HOST_TESTS. Our own rules.
HOST_TESTS += $(B)/host/test_timerst

$(B)/host/test_timerst: tests/host/test_timerst.c kernel/include/timerst.h
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) $(filter %.c,$^) -o $@
