# G7 T6: /bin/textdemo (c2o-text on the screen), the fonts it needs, its host
# replay and goldens, and its boot cases. Included by the root Makefile after
# mk/g5.mk (it uses that file's c2o-gfx objects). Our own rules.
#
#   make FONT_DIR=<dir>   also packs <dir>/inter/InterVariable.ttf and
#                         <dir>/jetbrains/JetBrainsMono[wght].ttf (and their
#                         licences) into /share/fonts. The fonts are never
#                         copied into the repository.
#   g7-goldens            draws the demo on the host and checks the frames
#                         (part of make test-host and test-boot)
#   test-g7-boot          the G7 boot cases alone (also part of test-boot)

G7_HB := $(B)/host/g7
G7_TEST_FONTS := $(G7_HB)/ui.ttf $(G7_HB)/mono.ttf
G7_UI := $(FONT_DIR)/inter/InterVariable.ttf
G7_MONO := $(FONT_DIR)/jetbrains/JetBrainsMono[wght].ttf

# ---- User space ----
# Built with c2o-gfx's flags (no fused multiply-add), as the host replay is,
# so both draw the same pixels; only what is called is linked.
G7_UFLAGS = $(UFLAGS) $(GFX_FLAGS) -I$(TEXT_DIR) -ffunction-sections -fdata-sections
G7_OBJ := $(B)/user/g7/textdemo.o $(B)/user/g7/textdemo_core.o $(TEXT_SRC:$(TEXT_DIR)/%.c=$(B)/user/g7/text/%.o)
$(B)/user/g7/%.o: user/%.c $(TEXT_HDR) $(GFX_HDR) user/textdemo_core.h mk/textdemo.mk
	@mkdir -p $(dir $@)
	$(CC) $(G7_UFLAGS) -c $< -o $@
$(B)/user/g7/text/%.o: $(TEXT_DIR)/%.c $(TEXT_HDR) $(GFX_HDR) mk/textdemo.mk
	@mkdir -p $(dir $@)
	$(CC) $(G7_UFLAGS) -c $< -o $@
$(B)/user/g7/textdemo.o: user/lib/heap.h
$(B)/user/textdemo.elf: $(G7_OBJ) $(HEAP_OBJ) $(G5_GFX_OBJ) $(G5_ULIB) user/user.ld
	$(ULD) --gc-sections -o $@ $(filter %.o,$^)
$(B)/initfs.img: $(B)/user/textdemo.elf
INITFS_EXTRA_ARGS += file:bin/textdemo=$(B)/user/textdemo.elf

# ---- The fonts ----
$(G7_HB)/mktestfonts: tests/host/g7/mktestfonts.c $(wildcard tests/host/text/font*.h) tests/host/text/layout_fonts.h \
                      mk/textdemo.mk
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) -Itests/host/text $< -o $@
$(G7_HB)/ui.ttf: $(G7_HB)/mktestfonts
	$< $(G7_HB)
$(G7_HB)/mono.ttf: $(G7_HB)/ui.ttf
# Development builds carry the boot case's own small fonts.
ifeq ($(C2O_DEV_KEYS),1)
$(B)/initfs.img: $(G7_TEST_FONTS)
INITFS_EXTRA_ARGS += dir:share/testfonts file:share/testfonts/ui.ttf=$(G7_HB)/ui.ttf \
                     file:share/testfonts/mono.ttf=$(G7_HB)/mono.ttf
endif

# FONT_DIR and the files in it: the initfs is made again when they change,
# also when FONT_DIR is given and then left out.
$(B)/gen/fonts.stamp: g7-fonts-always
	@mkdir -p $(dir $@)
	@if [ -n '$(FONT_DIR)' ]; then printf '%s\n' '$(FONT_DIR)' > $@.new && cksum '$(G7_UI)' '$(G7_MONO)' >> $@.new; \
	 else : > $@.new; fi
	@if cmp -s $@.new $@; then rm $@.new; else mv $@.new $@; fi
.PHONY: g7-fonts-always
$(B)/initfs.img: $(B)/gen/fonts.stamp
ifneq ($(FONT_DIR),)
ifneq ($(C2O_DEV_KEYS),1)
INITFS_EXTRA_ARGS += dir:share
endif
INITFS_EXTRA_ARGS += dir:share/fonts 'file:share/fonts/InterVariable.ttf=$(G7_UI)' \
                     'file:share/fonts/JetBrainsMono[wght].ttf=$(G7_MONO)'
# The fonts' licences (OFL) go with them.
ifneq ($(wildcard $(FONT_DIR)/inter/LICENSE.txt),)
INITFS_EXTRA_ARGS += 'file:share/fonts/Inter-LICENSE.txt=$(FONT_DIR)/inter/LICENSE.txt'
endif
ifneq ($(wildcard $(FONT_DIR)/jetbrains/OFL.txt),)
INITFS_EXTRA_ARGS += 'file:share/fonts/JetBrainsMono-OFL.txt=$(FONT_DIR)/jetbrains/OFL.txt'
endif
endif

# ---- Host: the demo's frames ----
$(G7_HB)/textdemo_replay: tests/host/g7/textdemo_replay.c user/textdemo_core.c user/textdemo_core.h $(TEXT_SRC) \
                          $(TEXT_HDR) $(GFX_SRC) $(GFX_HDR) mk/textdemo.mk
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) $(GFX_FLAGS) -I$(TEXT_DIR) -Iuser $(filter %.c,$^) -o $@
# The test fonts' frame is checked against the committed golden. With
# FONT_DIR, the real fonts' frame becomes this build's golden for g7-real.
.PHONY: g7-goldens test-g7-boot
g7-goldens: $(G7_HB)/textdemo_replay $(G7_TEST_FONTS)
	@rm -rf $(G7_HB)/frames $(G7_HB)/real-frames && mkdir -p $(G7_HB)/frames
	$(G7_HB)/textdemo_replay $(G7_HB)/ui.ttf $(G7_HB)/mono.ttf 1280 800 $(G7_HB)/frames/textdemo-1280x800.ppm
	$(G7_HB)/textdemo_replay $(G7_HB)/ui.ttf $(G7_HB)/mono.ttf 1024 768 $(G7_HB)/frames/textdemo-1024x768.ppm
	python3 tests/boot/g7/goldens.py check $(G7_HB)/frames
ifneq ($(FONT_DIR),)
	@mkdir -p $(G7_HB)/real-frames
	$(G7_HB)/textdemo_replay '$(G7_UI)' '$(G7_MONO)' 1280 800 $(G7_HB)/real-frames/textdemo-1280x800.ppm
	python3 tests/boot/g7/goldens.py record $(G7_HB)/real-frames $(G7_HB)/real-goldens
endif
test-host: g7-goldens
test-g7-boot: $(B)/c2o.img g7-goldens $(B)/host/console_replay
	sh tests/boot/cases.d/g7.sh $(B)/c2o.img
# The G7 cases in tests/boot/cases.d/g7.sh run under plain test-boot too.
test-boot: g7-goldens
