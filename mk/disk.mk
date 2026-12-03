# Persistent disk (decision 027): host tests for the pure parts of
# kernel/blk/. Included by the root Makefile after HOST_TESTS. Our own rules.
HOST_TESTS += $(B)/host/test_vblk

$(B)/host/test_vblk: tests/host/test_vblk.c kernel/blk/vblk_proto.c kernel/blk/blk_core.c \
                     kernel/include/blk.h kernel/include/c2o_abi.h
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) $(filter %.c,$^) -o $@

# D7: the 9P2000.L codec.
HOST_TESTS += $(B)/host/test_p9
$(B)/host/test_p9: tests/host/test_p9.c kernel/fs/p9_msg.c kernel/include/p9.h kernel/include/c2o_abi.h
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) $(filter %.c,$^) -o $@

# D2: GPT. test_gpt reads an image tools/mkdisk.py makes and, on a Mac,
# one macOS's diskutil makes (an independent writer: the layout checked by
# observation both ways).
HOST_TESTS += $(B)/host/test_gpt
$(B)/host/test_gpt: tests/host/test_gpt.c kernel/blk/gpt.c kernel/lib/crc32.c kernel/include/gpt.h \
                    kernel/include/c2o_abi.h $(B)/host/gpt/test.img $(B)/host/gpt/mac.img
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) $(filter %.c,$^) -o $@
$(B)/host/gpt/test.img: tools/mkdisk.py
	@mkdir -p $(dir $@)
	python3 tools/mkdisk.py $@ --size 64M --layout test --seed 1
$(B)/host/gpt/mac.img:
	@mkdir -p $(dir $@)
	@rm -f $@
	@diskutil image create blank --format RAW --size 16m --fs ExFAT --volumeName C2OTEST $@ >/dev/null 2>&1 || : >$@

# D3: the crash disk (a block device that knows what a power cut can lose).
HOST_TESTS += $(B)/host/test_crashdisk
$(B)/host/test_crashdisk: tests/host/test_crashdisk.c kernel/blk/crashdisk.c kernel/include/crashdisk.h
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) $(filter %.c,$^) -o $@

# D3: the buffer cache, over the crash disk.
HOST_TESTS += $(B)/host/test_bcache
$(B)/host/test_bcache: tests/host/test_bcache.c kernel/blk/bcache.c kernel/blk/crashdisk.c kernel/include/bcache.h \
                       kernel/include/crashdisk.h kernel/include/c2o_abi.h
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) -pthread $(filter %.c,$^) -o $@
