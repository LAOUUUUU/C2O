# Windows track (W0): the PE32+ parser's host test and the ARM64 PE test
# kit. Included by the root Makefile right after HOST_TESTS. Our own rules.
#
# The test kit builds ARM64 Windows programs and DLLs with clang and
# lld-link, with no Microsoft headers or libraries: c2o-crt0.lib supplies
# what a CRT normally would, import libraries come from .def files
# (llvm-dlltool). -ffreestanding turns unwind tables off, so the flags ask
# for them again (.pdata/.xdata, which SEH needs). The tools are named by
# variables (override them, e.g. LLVM_READOBJ=llvm-readobj-21, where only
# versioned names exist); on the Mac they come from Homebrew llvm + lld.

# Included before the Makefile's first rule: keep `all` the default goal.
.DEFAULT_GOAL := all

WINCC        ?= clang
LLD_LINK     ?= lld-link
LLVM_DLLTOOL ?= llvm-dlltool
LLVM_LIB     ?= llvm-lib
LLVM_READOBJ ?= llvm-readobj
LLVM_NM      ?= llvm-nm

PE_DIR   := packs/windows/common
WIN_B    := $(B)/win
WINFLAGS := --target=aarch64-pc-windows-msvc -ffreestanding -fno-builtin -fno-stack-protector \
            -fasynchronous-unwind-tables -O2 -Wall -Wextra -Werror -MMD -MP
WINLINK  := $(LLD_LINK) /nologo /nodefaultlib
HELLO_IN := $(WIN_B)/hello.o $(WIN_B)/c2o-crt0.lib $(WIN_B)/ntdll.lib $(WIN_B)/testdll.lib $(WIN_B)/delaydll.lib
WIN_FIXTURES := $(WIN_B)/hello.exe $(WIN_B)/hello-align.exe $(WIN_B)/hello-stub.exe \
                $(WIN_B)/testdll.dll $(WIN_B)/delaydll.dll $(WIN_B)/hybrid-x.dll
WIN_FACTS    := $(WIN_FIXTURES:%=%.facts)
WIN_REFUSED  := $(WIN_B)/hybrid-ec.dll
# pe.c must build with no library calls for both of its homes.
PE_FREESTANDING := $(WIN_B)/pe-kernel.ok $(WIN_B)/pe-windows.ok

HOST_TESTS += $(B)/host/test_pe

.PHONY: win-kit
win-kit: $(WIN_FIXTURES) $(WIN_FACTS) $(WIN_REFUSED) $(PE_FREESTANDING)

$(WIN_B)/%.o: tools/win/crt0/%.c mk/win.mk
	@mkdir -p $(dir $@)
	$(WINCC) $(WINFLAGS) -c $< -o $@
$(WIN_B)/%.o: tools/win/crt0/%.S mk/win.mk
	@mkdir -p $(dir $@)
	$(WINCC) $(WINFLAGS) -c $< -o $@
$(WIN_B)/%.o: tools/win/progs/%.c mk/win.mk
	@mkdir -p $(dir $@)
	$(WINCC) $(WINFLAGS) -c $< -o $@

$(WIN_B)/c2o-crt0.lib: $(WIN_B)/crt0.o $(WIN_B)/chkstk.o $(WIN_B)/delayhelper.o
	$(LLVM_LIB) /nologo /machine:arm64 /out:$@ $^
$(WIN_B)/ntdll.lib: tools/win/def/ntdll.def
	@mkdir -p $(dir $@)
	$(LLVM_DLLTOOL) -m arm64 -d $< -l $@

# DLLs: their own entry point, exports from dllexport or a .def file.
$(WIN_B)/testdll.dll: $(WIN_B)/testdll.o tools/win/progs/testdll.def
	$(WINLINK) /machine:arm64 /dll /entry:DllMainCRTStartup /def:tools/win/progs/testdll.def \
	  /out:$@ /implib:$(WIN_B)/testdll.lib $(WIN_B)/testdll.o
$(WIN_B)/testdll.lib: $(WIN_B)/testdll.dll
$(WIN_B)/delaydll.dll: $(WIN_B)/delaydll.o
	$(WINLINK) /machine:arm64 /dll /entry:DllMainCRTStartup /out:$@ /implib:$(WIN_B)/delaydll.lib $<
$(WIN_B)/delaydll.lib: $(WIN_B)/delaydll.dll

# The test program three ways: lld-link's defaults; Microsoft-style
# alignment (4 KiB in the file, 64 KiB in memory; lld-link warns that
# /align is meant for drivers, kept in a log); a 512-byte DOS stub, so the
# PE header sits past the 256-byte probe window.
$(WIN_B)/hello.exe: $(HELLO_IN)
	$(WINLINK) /machine:arm64 /subsystem:console /entry:mainCRTStartup /delayload:delaydll.dll /out:$@ $^
$(WIN_B)/hello-align.exe: $(HELLO_IN)
	$(WINLINK) /machine:arm64 /subsystem:console /entry:mainCRTStartup /delayload:delaydll.dll \
	  /filealign:4096 /align:65536 /out:$@ $^ > $@.log 2>&1 || { cat $@.log; exit 1; }
$(WIN_B)/stub.bin: mk/win.mk
	@mkdir -p $(dir $@)
	python3 -c "import struct,sys; sys.stdout.buffer.write(b'MZ' + bytes(0x3a) + struct.pack('<I', 0x200) + b'\x90' * 0x1c0)" > $@
$(WIN_B)/hello-stub.exe: $(HELLO_IN) $(WIN_B)/stub.bin
	$(WINLINK) /machine:arm64 /subsystem:console /entry:mainCRTStartup /delayload:delaydll.dll \
	  /stub:$(WIN_B)/stub.bin /out:$@ $(HELLO_IN)

# ARM64EC and ARM64X builds of one DLL. With no CRT there is no load
# config, and lld-link warns that _load_config_used and __chpe_metadata are
# missing: kept in a log; a failed link still fails the build.
$(WIN_B)/ec/%.o: tools/win/progs/%.c mk/win.mk
	@mkdir -p $(dir $@)
	$(WINCC) $(subst aarch64-pc-windows-msvc,arm64ec-pc-windows-msvc,$(WINFLAGS)) -c $< -o $@
$(WIN_B)/hybrid-ec.dll: $(WIN_B)/ec/hybrid.o $(WIN_B)/ec/ec_stub.o
	$(WINLINK) /machine:arm64ec /dll /entry:DllMainCRTStartup /out:$@ $^ > $@.log 2>&1 || { cat $@.log; exit 1; }
$(WIN_B)/hybrid-x.dll: $(WIN_B)/hybrid.o $(WIN_B)/ec/hybrid.o $(WIN_B)/ec/ec_stub.o
	$(WINLINK) /machine:arm64x /dll /entry:DllMainCRTStartup /out:$@ $^ > $@.log 2>&1 || { cat $@.log; exit 1; }

# What llvm-readobj (the oracle) sees, as plain fact lines test_pe compares.
$(WIN_B)/%.facts: $(WIN_B)/% tools/win/readobj_facts.py
	LLVM_READOBJ=$(LLVM_READOBJ) python3 tools/win/readobj_facts.py $< > $@

# pe.c compiled as the kernel module will (kernel flags) and as ntdll will
# (the Windows target): no undefined symbols, so no hidden memset/memcpy.
$(WIN_B)/pe-kernel.ok: $(PE_DIR)/pe.c $(PE_DIR)/pe.h mk/win.mk Makefile
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_K) -I$(PE_DIR) -c $< -o $(WIN_B)/pe-kernel.o
	@test -z "$$($(LLVM_NM) -u $(WIN_B)/pe-kernel.o)" || { $(LLVM_NM) -u $(WIN_B)/pe-kernel.o; echo "pe.c calls a library function"; exit 1; }
	@touch $@
$(WIN_B)/pe-windows.ok: $(PE_DIR)/pe.c $(PE_DIR)/pe.h mk/win.mk
	@mkdir -p $(dir $@)
	$(WINCC) $(WINFLAGS) -I$(PE_DIR) -c $< -o $(WIN_B)/pe-windows.o
	@test -z "$$($(LLVM_NM) -u $(WIN_B)/pe-windows.o)" || { $(LLVM_NM) -u $(WIN_B)/pe-windows.o; echo "pe.c calls a library function"; exit 1; }
	@touch $@

$(B)/host/test_pe: tests/host/test_pe.c $(PE_DIR)/pe.c $(PE_DIR)/pe.h $(WIN_FIXTURES) $(WIN_FACTS) \
                   $(WIN_REFUSED) $(PE_FREESTANDING)
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) -I$(PE_DIR) -DWIN_DIR='"$(WIN_B)"' tests/host/test_pe.c $(PE_DIR)/pe.c -o $@

-include $(wildcard $(WIN_B)/*.d $(WIN_B)/ec/*.d)
