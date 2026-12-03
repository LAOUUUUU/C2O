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

# D4: c2fs, the reader, on volumes tools/c2fs.py makes.
C2FS_FIX := $(B)/host/c2fs
HOST_TESTS += $(B)/host/test_c2fs
$(B)/host/test_c2fs: tests/host/test_c2fs.c kernel/fs/c2fs_read.c kernel/lib/crc32.c kernel/lib/fold.c \
                     kernel/lib/crypto/sha512.c kernel/include/c2fs.h kernel/include/c2o_abi.h \
                     kernel/lib/fold_table.h $(C2FS_FIX)/fixture.img $(C2FS_FIX)/small.img $(C2FS_FIX)/layouts.txt
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) $(filter %.c,$^) -o $@
$(C2FS_FIX)/fixture.img: tests/host/c2fs_fixture.py tools/c2fs.py
	@mkdir -p $(dir $@)
	python3 tests/host/c2fs_fixture.py $@ $(C2FS_FIX)/fixture.manifest
	python3 tools/c2fs.py fsck $@
$(C2FS_FIX)/small.img: tests/host/c2fs_fixture.py tools/c2fs.py
	@mkdir -p $(dir $@)
	python3 tests/host/c2fs_fixture.py small $@
	python3 tools/c2fs.py fsck $@
# tools/c2fs.py's own reader and fsck (a Python test, run by a small script like the others).
HOST_TESTS += $(B)/host/test_c2fs_tool
$(B)/host/test_c2fs_tool: tests/host/test_c2fs_tool.py tools/c2fs.py $(C2FS_FIX)/small.img
	@mkdir -p $(dir $@)
	printf '#!/bin/sh\nexec python3 tests/host/test_c2fs_tool.py %s\n' $(C2FS_FIX)/small.img > $@ && chmod +x $@
$(C2FS_FIX)/layouts.txt: tests/host/c2fs_fixture.py tools/c2fs.py
	@mkdir -p $(dir $@)
	python3 tests/host/c2fs_fixture.py layouts $@
