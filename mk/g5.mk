# G5: display and input for one user process (decision 025,
# docs/modules/devices.md). Host tests of the devctl core, the paint demo
# (/bin/paint, drawn with c2o-gfx) and its host replay for the goldens,
# the g5test program, and the boot cases. Included by the root Makefile
# after mk/display.mk and mk/gfx.mk. Our own rules.
#
#   test-g5-host   the host tests (also part of make test-host)
#   g5-goldens     replay the paint scripts on the host, check the goldens
#   test-g5-boot   the G5 boot cases alone (also part of make test-boot)

G5_HB := $(B)/host/g5

# ---- Host: the devctl core (pure; ASan/UBSan) ----
HOST_TESTS += $(B)/host/test_devctl
$(DISP_HB)/devctl_core.o: kernel/include/devctl.h kernel/include/c2o_abi.h kernel/include/input.h
$(DISP_HB)/test_devctl.o: kernel/include/devctl.h kernel/include/c2o_abi.h
$(B)/host/test_devctl: $(DISP_HB)/test_devctl.o $(DISP_HB)/devctl_core.o
	$(HOSTCXX) -fsanitize=address,undefined $^ -o $@

# ---- Host: the VFS hooks (open/close/devctl) and devfs nodes added after boot ----
# vfs_init needs an initfs: a tiny one with only /dev.
$(G5_HB)/initfs_dev.img: tools/mkinitfs.py
	@mkdir -p $(dir $@)
	python3 tools/mkinitfs.py $@ dir:dev
$(G5_HB)/initfs_dev.o: tests/host/g5/initfs_dev.S $(G5_HB)/initfs_dev.img
	$(HOSTCC) -DINITFS_DEV_IMG='"$(G5_HB)/initfs_dev.img"' -c $< -o $@
HOST_TESTS += $(B)/host/test_vfs_dev
$(B)/host/test_vfs_dev: tests/host/test_vfs_dev.c $(G5_HB)/initfs_dev.o kernel/core/cred.c kernel/fs/vfs.c kernel/fs/devfs.c \
                        kernel/fs/ramfs.c kernel/fs/path.c kernel/fs/initfs.c kernel/lib/fold.c kernel/mm/kmalloc.c \
                        kernel/mm/pmm.c kernel/mm/uaccess.c kernel/mm/pgtable.c kernel/include/vfs.h mk/g5.mk
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) $(filter %.c %.o,$^) -o $@

# ---- User space: /bin/paint (c2o-gfx) and /bin/g5test ----
# paint's objects are built with the drawing library's flags (no fused
# multiply-add), as the host replay is, so both draw the same pixels.
# (UFLAGS and ULIB are set after this file is included: = and spelled out.)
G5_UFLAGS = $(UFLAGS) $(GFX_FLAGS)
G5_ULIB   := $(B)/user/lib/crt0.o $(B)/user/lib/note_c2o.o $(B)/user/lib/lib.o $(B)/user/lib/thr.o
# paint's own copy of c2o-gfx with a section per function, so the link
# keeps only what paint calls (the initfs is embedded in the kernel, and
# the small-RAM boot case has little room to spare).
G5_GFX_OBJ := $(GFX_SRC:$(GFX_DIR)/%.c=$(B)/user/g5/gfx/%.o)
$(B)/user/g5/gfx/%.o: $(GFX_DIR)/%.c $(GFX_HDR) mk/g5.mk
	@mkdir -p $(dir $@)
	$(GFX_CC) $(GFX_UFLAGS) -ffunction-sections -fdata-sections -c $< -o $@
$(B)/user/g5/%.o: user/%.c mk/g5.mk
	@mkdir -p $(dir $@)
	$(CC) $(G5_UFLAGS) -ffunction-sections -fdata-sections -c $< -o $@
# The heap paint, textdemo and the window server's programs draw with (G9).
HEAP_OBJ := $(B)/user/g5/lib/heap.o
$(B)/user/g5/paint.o $(HEAP_OBJ): user/lib/heap.h
$(B)/user/paint.elf: $(B)/user/g5/paint.o $(B)/user/g5/paint_core.o $(HEAP_OBJ) $(G5_GFX_OBJ) $(G5_ULIB) user/user.ld
	$(ULD) --gc-sections -o $@ $(filter %.o,$^)
$(B)/initfs.img: $(B)/user/paint.elf $(B)/user/g5test.elf
INITFS_EXTRA_ARGS += file:bin/paint=$(B)/user/paint.elf file:bin/g5test=$(B)/user/g5test.elf

# ---- Host: paint's frames for the goldens ----
$(B)/host/paint_replay: tests/host/g5/paint_replay.c user/paint_core.c user/paint_core.h $(GFX_SRC) $(GFX_HDR) mk/g5.mk
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) $(GFX_FLAGS) -Iuser $(filter %.c,$^) -o $@
G5_SESSIONS := $(wildcard tests/boot/g5/*.session)
.PHONY: g5-goldens test-g5-boot test-g5-host
g5-goldens: $(B)/host/paint_replay
	@rm -rf $(G5_HB)/frames && mkdir -p $(G5_HB)/frames
	@for s in $(G5_SESSIONS); do $(B)/host/paint_replay 1280 800 $$s $(G5_HB)/frames || exit 1; done
	python3 tests/boot/g5/goldens.py check $(G5_HB)/frames
test-g5-host: $(B)/host/test_devctl $(B)/host/test_vfs_dev g5-goldens
	$(B)/host/test_devctl
	$(B)/host/test_vfs_dev
test-g5-boot: $(B)/c2o.img g5-goldens $(B)/host/console_replay
	sh tests/boot/cases.d/g5.sh $(B)/c2o.img
# The G5 cases in tests/boot/cases.d/g5.sh run under plain test-boot too.
test-boot: g5-goldens
ifeq ($(shell uname -s),Darwin)
test-g5-boot: $(SCREEN_QR)
endif
