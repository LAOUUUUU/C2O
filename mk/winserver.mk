# G9: the window server and what goes with it (decision 035,
# docs/modules/window-server.md): /bin/desk, /bin/winserver, /bin/winhello,
# /bin/wintest, the host tests, the host replay for the goldens, and the boot
# cases. Included by the root Makefile after mk/textdemo.mk (it uses
# mk/win_proto.mk's and mk/g5.mk's names). Our own rules.
#
#   test-ws        the host tests: the heap, the server, the program library,
#                  and that the server's pure parts need no outside symbol
#                  (also part of make test-host)
#   g9-goldens     draw the goldens' frames on the host and check them
#                  (part of test-host and test-boot)
#   test-g9-boot   the G9 boot cases alone (also part of test-boot)

G9_HB  := $(B)/host/g9
G9_UB  := $(B)/user/g9
WS_DIR := user/winserver
# Every part is pure but these two: a new one needs no line here.
WS_PURE := $(filter-out sys server,$(basename $(notdir $(wildcard $(WS_DIR)/*.c))))
WS_HDR := $(wildcard $(WS_DIR)/*.h) user/lib/heap.h $(WINPROTO_HDR)

# ---- User space ----
# A section per function, and only what is called is linked: programs in /bin
# cost memory on the smallest machines. (UFLAGS is set after this file is
# included: =.) For the same reason small code: 16 KB less in all. Only what touches
# every pixel is built to be fast.
G9_UFLAGS = $(UFLAGS) -Os -I$(WINPROTO_DIR) -ffunction-sections -fdata-sections
$(G9_UB)/winserver/compose.o: G9_UFLAGS = $(UFLAGS) -I$(WINPROTO_DIR) -ffunction-sections -fdata-sections
$(G9_UB)/%.o: user/%.c $(WS_HDR) user/winhello_core.h user/wintest_core.h user/lib/c2o.h kernel/include/c2o_abi.h \
               mk/winserver.mk
	@mkdir -p $(dir $@)
	$(CC) $(G9_UFLAGS) -c $< -o $@
G9_CODEC  := $(G9_UB)/lib/win/win_codec.o
G9_CLIENT := $(G9_UB)/lib/win/win_client.o $(G9_CODEC)
G9_PURE := $(WS_PURE:%=$(G9_UB)/winserver/%.o) $(G9_UB)/lib/heap.o $(G9_CODEC)
$(B)/user/winserver.elf: $(G9_PURE) $(G9_UB)/winserver/sys.o $(G9_UB)/winserver/server.o
$(B)/user/desk.elf: $(G9_UB)/desk.o
$(B)/user/winhello.elf: $(G9_UB)/winhello.o $(G9_UB)/winhello_core.o $(G9_CLIENT)
$(B)/user/wintest.elf: $(G9_UB)/wintest.o $(G9_UB)/wintest_core.o $(G9_UB)/winhello_core.o $(G9_CLIENT)
G9_PROGS := desk winserver winhello wintest
$(G9_PROGS:%=$(B)/user/%.elf): $(G5_ULIB) user/user.ld
	$(ULD) --gc-sections -o $@ $(filter %.o,$^)
$(B)/initfs.img: $(G9_PROGS:%=$(B)/user/%.elf)
INITFS_EXTRA_ARGS += $(foreach p,$(G9_PROGS),file:bin/$(p)=$(B)/user/$(p).elf)

# ---- The test image ----
# /bin/winbad, the programs that misbehave (G9.2), must not cost every image
# memory. So its boot cases have an image of their own: the same kernel with
# another archive, with only what they need in it.
G9T := $(B)/g9test
G9T_PROGS := sh $(G9_PROGS) winbad
$(B)/user/winbad.elf: $(G9_UB)/winbad.o $(G9_UB)/winhello_core.o $(G9_CLIENT) $(G5_ULIB) user/user.ld
	$(ULD) --gc-sections -o $@ $(filter %.o,$^)
# Its server is the same but for one key that makes it hang: that the keyboard comes back
# then too has to be tried with something.
$(G9_UB)/winserver/sys_hang.o: user/winserver/sys.c $(WS_HDR) user/lib/c2o.h kernel/include/c2o_abi.h mk/winserver.mk
	@mkdir -p $(dir $@)
	$(CC) $(G9_UFLAGS) -DWS_TEST_HANG -c $< -o $@
$(G9T)/winserver.elf: $(G9_PURE) $(G9_UB)/winserver/sys_hang.o $(G9_UB)/winserver/server.o $(G5_ULIB) user/user.ld
	@mkdir -p $(dir $@)
	$(ULD) --gc-sections -o $@ $(filter %.o,$^)
$(G9T)/initfs.img: tools/mkinitfs.py $(G9T_PROGS:%=$(B)/user/%.elf) $(G9T)/winserver.elf $(ROOTFS) mk/winserver.mk
	@mkdir -p $(dir $@)
	python3 tools/mkinitfs.py $@ dir:bin $(foreach p,$(filter-out winserver,$(G9T_PROGS)),file:bin/$(p)=$(B)/user/$(p).elf) \
	  file:bin/winserver=$(G9T)/winserver.elf \
	  dir:dev dir:etc $(foreach f,$(ROOTFS),file:etc/$(notdir $(f))=$(f)) dir:tmp
$(G9T)/initfs_blob.S: kernel/core/initfs_blob.S mk/winserver.mk
	@mkdir -p $(dir $@)
	sed 's|"build/initfs.img"|"$(G9T)/initfs.img"|' $< > $@
	@grep -q '$(G9T)/initfs.img' $@
$(G9T)/initfs_blob.o: $(G9T)/initfs_blob.S $(G9T)/initfs.img
	$(CC) $(KFLAGS) -c $< -o $@
$(G9T)/c2o.img: $(KOBJ) $(G9T)/initfs_blob.o kernel/arch/arm64/linker.ld
	$(LD) -T kernel/arch/arm64/linker.ld -nostdlib -o $(G9T)/c2o.elf $(filter-out %/core/initfs_blob.o,$(KOBJ)) $(G9T)/initfs_blob.o
	$(OBJCOPY) -O binary $(G9T)/c2o.elf $@
	python3 tools/check_image.py $@ $(G9T)/c2o.elf
	@rm $(G9T)/c2o.elf

# The pure parts reach the system only through struct ws_sys: no outside symbol,
# and no system call in the code itself (sys_* are inline). The check is tried
# on something that has each.
LLVM_OBJDUMP ?= llvm-objdump
G9_PURE_SH := tests/host/g9/pure.sh
$(G9_UB)/pure_probe_%.o: tests/host/g9/pure_probe.c user/lib/c2o.h mk/winserver.mk
	@mkdir -p $(dir $@)
	$(CC) $(G9_UFLAGS) -DPROBE_$* -c $< -o $@
$(G9_UB)/pure.ok: $(G9_PURE) $(G9_UB)/pure_probe_CALL.o $(G9_UB)/pure_probe_SYMBOL.o $(G9_PURE_SH)
	$(GFX_LD) -r -o $(G9_UB)/pure.o $(G9_PURE)
	sh $(G9_PURE_SH) $(LLVM_NM) $(LLVM_OBJDUMP) $(G9_UB)/pure.o
	@for p in CALL SYMBOL; do if sh $(G9_PURE_SH) $(LLVM_NM) $(LLVM_OBJDUMP) $(G9_UB)/pure_probe_$$p.o >/dev/null; then \
	  echo "winserver: the check misses $$p"; exit 1; fi; done
	@touch $@

# ---- Host ----
G9_HSRC := tests/host/g9/fake.c $(WS_PURE:%=$(WS_DIR)/%.c) $(WINPROTO_DIR)/win_codec.c $(WINPROTO_DIR)/win_client.c \
           user/lib/heap.c user/winhello_core.c user/wintest_core.c
G9_HDEP := $(G9_HSRC) tests/host/g9/fake.h tests/host/g9/ws_prog.h tests/host/g9/c2o.h tests/host/check.h $(WS_HDR) user/winhello_core.h user/wintest_core.h \
           kernel/include/c2o_abi.h mk/winserver.mk
# tests/host/g9 comes first: its c2o.h stands in for user/lib's.
G9_HFLAGS := -Itests/host/g9 -Itests/host -Ikernel/include -I$(WINPROTO_DIR) -I$(WS_DIR) -Iuser -Iuser/lib
G9_WTESTS := $(patsubst tests/host/g9/%.c,$(B)/host/%,$(wildcard tests/host/g9/test_w*.c))
G9_TESTS := $(B)/host/test_heap $(G9_WTESTS)
HOST_TESTS += $(G9_TESTS)
$(B)/host/test_heap: tests/host/g9/test_heap.c user/lib/heap.c user/lib/heap.h tests/host/check.h mk/winserver.mk
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) -fno-sanitize-recover=all -Iuser/lib $(filter %.c,$^) -o $@
# The seat's test compares its keymap with the console's.
$(B)/host/test_ws_seat: $(DISP_HB)/input_core.o
$(G9_WTESTS): $(B)/host/%: tests/host/g9/%.c $(G9_HDEP)
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) -fno-sanitize-recover=all $(G9_HFLAGS) $(filter %.c %.o,$^) -o $@
$(G9_HB)/ws_replay: tests/host/g9/ws_replay.c $(G9_HDEP)
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) -fno-sanitize-recover=all $(G9_HFLAGS) $(filter %.c,$^) -o $@

.PHONY: test-ws g9-goldens test-g9-boot
test-ws: $(G9_TESTS) $(G9_UB)/pure.ok g9-goldens
	@for t in $(G9_TESTS); do $$t || exit 1; done
g9-goldens: $(G9_HB)/ws_replay tests/boot/g9/input.script
	@mkdir -p $(G9_HB)/frames
	$(G9_HB)/ws_replay 1280 800 $(G9_HB)/frames tests/boot/g9/input.script
	for t in input mouse type; do cmp $(G9_HB)/frames/$$t.log tests/boot/g9/$$t.expect || exit 1; done
	python3 tests/boot/g9/goldens.py check $(G9_HB)/frames
test-host: g9-goldens $(G9_UB)/pure.ok
test-g9-boot: $(B)/c2o.img $(G9T)/c2o.img g9-goldens $(B)/host/console_replay
	sh tests/boot/cases.d/g9.sh $(B)/c2o.img
# The G9 cases in tests/boot/cases.d/g9.sh run under plain test-boot too.
test-boot: g9-goldens $(G9T)/c2o.img
