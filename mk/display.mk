# Display and input drivers (G1-G3): host tests for the pure parts of
# kernel/drivers/ (drawing, fw_cfg, ramfb, split rings, virtio-gpu and
# virtio-input parsing), the golden-frame check and the display boot cases.
# Included by the root Makefile right after HOST_TESTS. Our own rules.

.DEFAULT_GOAL := all

HOSTCXX       ?= clang++
HOSTCXXFLAGS  := -std=c++20 -O1 -g -Wall -Wextra -Werror -fno-exceptions -fno-rtti -fno-sanitize-recover=all \
                 -fsanitize=address,undefined -Ikernel/include -Itests/host -DC2O_HOST_TEST
DISP_HB       := $(B)/host/display

HOST_TESTS += $(B)/host/test_display

$(DISP_HB)/%.o: kernel/drivers/%.cpp kernel/include/display.h mk/display.mk
	@mkdir -p $(dir $@)
	$(HOSTCXX) $(HOSTCXXFLAGS) -c $< -o $@
$(DISP_HB)/%.o: tests/host/%.c mk/display.mk
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) -c $< -o $@

$(B)/host/test_display: $(DISP_HB)/test_display.o $(DISP_HB)/display_draw.o
	$(HOSTCXX) -fsanitize=address,undefined $^ -o $@

# The boot frame and test pattern at the three golden sizes, as PPM files
# (QEMU's screendump format), checked against tests/boot/display/goldens.
.PHONY: display-goldens test-display-boot
display-goldens: $(B)/host/test_display
	@mkdir -p $(DISP_HB)/frames
	$(B)/host/test_display $(DISP_HB)/frames >/dev/null
	python3 tests/boot/display/frames.py check-host $(DISP_HB)/frames

test-display-boot: $(B)/c2o.img display-goldens
	sh tests/boot/cases.d/display.sh $(B)/c2o.img

HOST_TESTS += $(B)/host/test_fwcfg
$(B)/host/test_fwcfg: $(DISP_HB)/test_fwcfg.o $(DISP_HB)/fwcfg_dir.o $(DISP_HB)/ramfb_cfg.o
	$(HOSTCXX) -fsanitize=address,undefined $^ -o $@

HOST_TESTS += $(B)/host/test_virtq
$(DISP_HB)/virtio_ring.o: kernel/include/virtio.h
$(DISP_HB)/display_draw.o $(DISP_HB)/test_display.o: kernel/drivers/display_mark.h
$(B)/host/test_virtq: $(DISP_HB)/test_virtq.o $(DISP_HB)/virtio_ring.o
	$(HOSTCXX) -fsanitize=address,undefined $^ -o $@

HOST_TESTS += $(B)/host/test_virtio_gpu
$(DISP_HB)/virtio_gpu_proto.o: kernel/drivers/virtio_gpu.h
$(B)/host/test_virtio_gpu: $(DISP_HB)/test_virtio_gpu.o $(DISP_HB)/virtio_gpu_proto.o
	$(HOSTCXX) -fsanitize=address,undefined $^ -o $@

HOST_TESTS += $(B)/host/test_input
$(DISP_HB)/input_core.o: kernel/include/input.h
$(B)/host/test_input: $(DISP_HB)/test_input.o $(DISP_HB)/input_core.o
	$(HOSTCXX) -fsanitize=address,undefined $^ -o $@

# The tests' own objects depend on the headers they include.
$(DISP_HB)/test_display.o: kernel/include/display.h
$(DISP_HB)/test_fwcfg.o: kernel/drivers/fwcfg.h
$(DISP_HB)/test_virtq.o: kernel/include/virtio.h
$(DISP_HB)/test_virtio_gpu.o: kernel/drivers/virtio_gpu.h
$(DISP_HB)/test_input.o: kernel/include/input.h
$(DISP_HB)/fwcfg_dir.o $(DISP_HB)/ramfb_cfg.o: kernel/drivers/fwcfg.h

# G4: the text console core (and the panic screen), and the replay tool that
# turns a serial log into the frame the screen must show.
HOST_TESTS += $(B)/host/test_console
$(DISP_HB)/display_console_core.o: kernel/drivers/display_font.h
$(DISP_HB)/test_console.o: kernel/include/display.h kernel/drivers/display_font.h
$(DISP_HB)/qr.o: kernel/lib/qr.c kernel/include/qr.h mk/display.mk
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) -c $< -o $@
$(B)/host/test_console: $(DISP_HB)/test_console.o $(DISP_HB)/display_console_core.o $(DISP_HB)/display_draw.o $(DISP_HB)/qr.o
	$(HOSTCXX) -fsanitize=address,undefined $^ -o $@
$(DISP_HB)/console_replay.o: kernel/include/display.h
$(B)/host/console_replay: $(DISP_HB)/console_replay.o $(DISP_HB)/display_console_core.o $(DISP_HB)/display_draw.o $(DISP_HB)/qr.o
	$(HOSTCXX) -fsanitize=address,undefined $^ -o $@
test-display-boot: $(B)/host/console_replay
# The display cases in tests/boot/cases.d/display.sh run under plain test-boot too.
test-boot: $(B)/host/console_replay

# The panic screen's QR decoder (CoreImage, macOS only).
SCREEN_QR := $(B)/host/screen-qr
$(SCREEN_QR): tests/boot/display/screen_qr.swift
	@mkdir -p $(dir $@)
	$(SWIFTC) -O $< -o $@
ifeq ($(shell uname -s),Darwin)
test-display-boot: $(SCREEN_QR)
test-boot: $(SCREEN_QR)
endif
