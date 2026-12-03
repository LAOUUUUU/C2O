# Persistent disk (decision 027): host tests for the pure parts of
# kernel/blk/. Included by the root Makefile after HOST_TESTS. Our own rules.
HOST_TESTS += $(B)/host/test_vblk

$(B)/host/test_vblk: tests/host/test_vblk.c kernel/blk/vblk_proto.c kernel/blk/blk_core.c \
                     kernel/include/blk.h kernel/include/c2o_abi.h
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) $(filter %.c,$^) -o $@
