# K11a (shared-memory objects): host tests. Included by the root Makefile
# after HOST_TESTS. Our own rules.
HOST_TESTS += $(B)/host/test_shm

$(B)/host/test_shm: tests/host/test_shm.c kernel/mm/shm.c kernel/mm/pmm.c kernel/mm/kmalloc.c \
                    kernel/include/shm.h kernel/include/c2o_abi.h
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) $(filter %.c,$^) -o $@
