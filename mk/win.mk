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
# lld-link's librarian mode (llvm-lib is often not on PATH).
LLVM_LIB     ?= $(LLD_LINK) /lib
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
PE_FREESTANDING := $(WIN_B)/pe-kernel.ok $(WIN_B)/pe-windows.ok $(WIN_B)/ntimage-kernel.ok

HOST_TESTS += $(B)/host/test_pe $(B)/host/test_ntimage $(B)/host/test_ntvm $(B)/host/test_ldr
NT_DIR   := packs/windows/nt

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

$(WIN_B)/c2o-crt0.lib: $(WIN_B)/crt0.o $(WIN_B)/tls.o $(WIN_B)/chkstk.o $(WIN_B)/delayhelper.o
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

# ---- W1: our ntdll v0 and the programs that run through it ----
NTDLL_OBJS := $(WIN_B)/ntdll/ldr.o $(WIN_B)/ntdll/ldr_core.o $(WIN_B)/ntdll/mem.o $(WIN_B)/ntdll/syscalls.o $(WIN_B)/ntdll/pe.o \
              $(WIN_B)/chkstk.o
# No outline atomics: the loader lock's compare-and-swap must not become a
# call into a runtime library we don't have.
NTFLAGS := $(WINFLAGS) -mno-outline-atomics -I$(PE_DIR)
$(WIN_B)/ntdll/%.o: packs/windows/ntdll/%.c mk/win.mk
	@mkdir -p $(dir $@)
	$(WINCC) $(NTFLAGS) -c $< -o $@
$(WIN_B)/ntdll/%.o: packs/windows/ntdll/%.S mk/win.mk
	@mkdir -p $(dir $@)
	$(WINCC) $(NTFLAGS) -c $< -o $@
$(WIN_B)/ntdll/pe.o: $(PE_DIR)/pe.c mk/win.mk
	@mkdir -p $(dir $@)
	$(WINCC) $(NTFLAGS) -c $< -o $@
# No DLL entry point: the NT personality starts processes at C2oLdrStart.
$(WIN_B)/ntdll.dll: $(NTDLL_OBJS) packs/windows/ntdll/ntdll.def
	$(WINLINK) /machine:arm64 /dll /noentry /def:packs/windows/ntdll/ntdll.def \
	  /out:$@ /implib:$(WIN_B)/ntdll-v0.lib $(NTDLL_OBJS)
$(WIN_B)/ntdll-v0.lib: $(WIN_B)/ntdll.dll

W1_PROGS := w1-hello w1-exit w1-tls w1-tlsbig w1-x18 w1-stack w1-calls w1-reloc-nt w1-reloc-zero w1-gate-nt \
            w1-gate-high w1-gate-native
W1_EXES  := $(W1_PROGS:%=$(WIN_B)/w1/%.exe)
W1_BAD   := $(foreach k,trunc wx x64 reloc dll sym noreloc,$(WIN_B)/w1/bad-$(k).exe)
W1FLAGS  := $(NTFLAGS) -Itools/win/w1
W1_LIBS  := $(WIN_B)/c2o-crt0.lib $(WIN_B)/ntdll-v0.lib
W1LINK   := $(WINLINK) /machine:arm64 /subsystem:console /entry:mainCRTStartup
$(WIN_B)/w1/%.o: tools/win/w1/%.c tools/win/w1/w1lib.h mk/win.mk
	@mkdir -p $(dir $@)
	$(WINCC) $(W1FLAGS) -c $< -o $@
$(WIN_B)/w1/%.exe: $(WIN_B)/w1/%.o $(W1_LIBS)
	$(W1LINK) /out:$@ $^
# Linked at ntdll's own base (ntdll must move) and at 0, below the lowest
# user address (the program must move; the kernel only slides upward).
$(WIN_B)/w1/w1-reloc-nt.o: tools/win/w1/w1-reloc.c tools/win/w1/w1lib.h mk/win.mk
	@mkdir -p $(dir $@)
	$(WINCC) $(W1FLAGS) -DLINK_BASE=0x180000000ull -c $< -o $@
$(WIN_B)/w1/w1-reloc-nt.exe: $(WIN_B)/w1/w1-reloc-nt.o $(W1_LIBS)
	$(W1LINK) /base:0x180000000 /out:$@ $^
$(WIN_B)/w1/w1-reloc-zero.o: tools/win/w1/w1-reloc.c tools/win/w1/w1lib.h mk/win.mk
	@mkdir -p $(dir $@)
	$(WINCC) $(W1FLAGS) -DLINK_BASE=0ull -c $< -o $@
$(WIN_B)/w1/w1-reloc-zero.exe: $(WIN_B)/w1/w1-reloc-zero.o $(W1_LIBS)
	$(W1LINK) /base:0 /out:$@ $^
$(WIN_B)/w1/w1-gate-nt.o: tools/win/w1/w1-gate.c tools/win/w1/w1lib.h mk/win.mk
	@mkdir -p $(dir $@)
	$(WINCC) $(W1FLAGS) -DGATE=0x4E -c $< -o $@
# The same SVC from above ntdll (linked at 0x200000000, ntdll at 0x180000000).
$(WIN_B)/w1/w1-gate-high.exe: $(WIN_B)/w1/w1-gate-nt.o $(W1_LIBS)
	$(W1LINK) /base:0x200000000 /out:$@ $^
$(WIN_B)/w1/w1-gate-native.o: tools/win/w1/w1-gate.c tools/win/w1/w1lib.h mk/win.mk
	@mkdir -p $(dir $@)
	$(WINCC) $(W1FLAGS) -DGATE=0xC2 -c $< -o $@

.PHONY: win-w1
win-w1: $(WIN_B)/ntdll.dll $(W1_EXES) $(W1_BAD)

# Damaged copies of w1-hello.exe (and of w1-reloc-zero.exe, which must
# move): each must be refused with ENOEXEC.
$(WIN_B)/w1/bad-noreloc.exe: $(WIN_B)/w1/w1-reloc-zero.exe tools/win/damage_pe.py
	python3 tools/win/damage_pe.py $< $@ noreloc
# w1-hello has no relocations at all (no TLS directory, no pointers), so the
# unknown-relocation copy starts from w1-tls.
$(WIN_B)/w1/bad-reloc.exe: $(WIN_B)/w1/w1-tls.exe tools/win/damage_pe.py
	python3 tools/win/damage_pe.py $< $@ reloc
$(WIN_B)/w1/bad-%.exe: $(WIN_B)/w1/w1-hello.exe tools/win/damage_pe.py
	python3 tools/win/damage_pe.py $< $@ $*

# ---- W2: DLLs and programs that load them (tools/win/w2) ----
# Every DLL has a .def file; import libraries come from the .def files
# (llvm-dlltool), not from the links, so DLLs that import each other (a
# cycle) can be linked in any order. Bases: the diamond at its own bases;
# w2base at the programs' base and the rest at lld-link's default
# (0x180000000, ntdll's), so loading them moves them.
W2_DLLS  := w2a w2b w2c w2d w2e w2fwd w2-apihost w2tls w2tls2 w2fail w2cyc1 w2cyc2 w2base w2nest
W2_DLLF  := $(W2_DLLS:%=$(WIN_B)/w2/%.dll) $(WIN_B)/w2/sub/w2sub.dll $(WIN_B)/w2/w2bad.dll
W2_PROGS := w2-load w2-fwd w2-apiset w2-delay w2-delaymiss w2-base w2-dyn w2-vm \
            w2-missdll w2-misssym w2-missord w2-initfail w2-baddll w2-apimiss
W2_EXES  := $(W2_PROGS:%=$(WIN_B)/w2/%.exe)
W2FLAGS  := $(NTFLAGS) -Itools/win/w2
W2_RT    := $(WIN_B)/c2o-crt0.lib $(WIN_B)/ntdll-v0.lib
W2_HDR   := tools/win/w2/w2lib.h $(PE_DIR)/nt_layout.h
$(WIN_B)/w2/%.o: tools/win/w2/%.c $(W2_HDR) mk/win.mk
	@mkdir -p $(dir $@)
	$(WINCC) $(W2FLAGS) -c $< -o $@
$(WIN_B)/w2/%.lib: tools/win/w2/%.def
	@mkdir -p $(dir $@)
	$(LLVM_DLLTOOL) -m arm64 -d $< -l $@
W2_DLLLINK = $(WINLINK) /machine:arm64 /dll /entry:DllMainCRTStartup /def:tools/win/w2/$*.def /out:$@
$(WIN_B)/w2/%.dll: $(WIN_B)/w2/%.o tools/win/w2/%.def $(W2_RT)
	$(W2_DLLLINK) $(W2_BASE_$*) $(filter %.o %.lib,$^)
$(WIN_B)/w2/sub/w2sub.dll: $(WIN_B)/w2/w2sub.o tools/win/w2/w2sub.def $(W2_RT)
	@mkdir -p $(dir $@)
	$(WINLINK) /machine:arm64 /dll /entry:DllMainCRTStartup /def:tools/win/w2/w2sub.def /out:$@ $(filter %.o %.lib,$^)
W2_BASE_w2a := /base:0x200000000
W2_BASE_w2b := /base:0x210000000
W2_BASE_w2c := /base:0x220000000
W2_BASE_w2d := /base:0x230000000
W2_BASE_w2base := /base:0x140000000
$(WIN_B)/w2/w2a.dll: $(WIN_B)/w2/w2b.lib $(WIN_B)/w2/w2c.lib
$(WIN_B)/w2/w2b.dll $(WIN_B)/w2/w2c.dll: $(WIN_B)/w2/w2d.lib
$(WIN_B)/w2/w2cyc1.dll: $(WIN_B)/w2/w2cyc2.lib
$(WIN_B)/w2/w2nest.dll: $(WIN_B)/w2/w2d.lib
$(WIN_B)/w2/w2cyc2.dll: $(WIN_B)/w2/w2cyc1.lib
# A damaged DLL (a section both writable and executable): refused.
$(WIN_B)/w2/w2bad.dll: $(WIN_B)/w2/w2d.dll tools/win/damage_pe.py
	python3 tools/win/damage_pe.py $< $@ wx
# Programs: c2o-crt0 + our ntdll + what each imports.
$(WIN_B)/w2/%.exe: $(WIN_B)/w2/%.o $(W2_RT)
	$(W1LINK) $(W2_LINK_$*) /out:$@ $(filter %.o %.lib,$^)
$(WIN_B)/w2/w2-load.exe: $(WIN_B)/w2/w2a.lib $(WIN_B)/w2/w2d.lib $(WIN_B)/w2/w2tls.lib
$(WIN_B)/w2/w2-fwd.exe: $(WIN_B)/w2/w2fwd.lib
$(WIN_B)/w2/w2-apiset.exe: $(WIN_B)/w2/apiset.lib
$(WIN_B)/w2/w2-delay.exe: $(WIN_B)/w2/w2d.lib
$(WIN_B)/w2/w2-delaymiss.exe: $(WIN_B)/w2/w2missing.lib
$(WIN_B)/w2/w2-base.exe: $(WIN_B)/w2/w2base.lib
W2_LINK_w2-delay := /delayload:w2d.dll
W2_LINK_w2-delaymiss := /delayload:w2missing.dll
# One source, six programs whose imports can't all be satisfied.
W2_IMPORT_w2-missdll := m_value
W2_IMPORT_w2-misssym := d_nope
W2_IMPORT_w2-missord := d_ghost
W2_IMPORT_w2-initfail := fail_value
W2_IMPORT_w2-baddll := d_value
W2_IMPORT_w2-apimiss := h_value
$(foreach p,w2-missdll w2-misssym w2-missord w2-initfail w2-baddll w2-apimiss,$(WIN_B)/w2/$(p).o): \
  $(WIN_B)/w2/%.o: tools/win/w2/w2-imports.c $(W2_HDR) mk/win.mk
	@mkdir -p $(dir $@)
	$(WINCC) $(W2FLAGS) -DIMPORT=$(W2_IMPORT_$*) -c $< -o $@
$(WIN_B)/w2/w2-missdll.exe: $(WIN_B)/w2/w2missing.lib
$(WIN_B)/w2/w2-misssym.exe $(WIN_B)/w2/w2-missord.exe: $(WIN_B)/w2/w2d-extra.lib
$(WIN_B)/w2/w2-initfail.exe: $(WIN_B)/w2/w2fail.lib
$(WIN_B)/w2/w2-baddll.exe: $(WIN_B)/w2/w2bad.lib
$(WIN_B)/w2/w2-apimiss.exe: $(WIN_B)/w2/apimiss.lib

.PHONY: win-w2
win-w2: $(W2_DLLF) $(W2_EXES)

# ---- W1: the Windows Support pack (the nt module + ntdll.dll) ----
# Needs the K8 personality services (kernel/include/services.h, module API
# 2); until they are in the tree, only the user-space parts above build.
ifneq ($(wildcard kernel/include/services.h),)
NT_MOD_SRC := $(NT_DIR)/nt_module.c $(NT_DIR)/nt_image.c $(NT_DIR)/nt_vm.c $(PE_DIR)/pe.c
NT_MOD_OBJ := $(NT_MOD_SRC:%.c=$(WIN_B)/mod/%.o)
$(WIN_B)/mod/%.o: %.c mk/win.mk Makefile
	@mkdir -p $(dir $@)
	$(CC) $(MODFLAGS) -I$(PE_DIR) -I$(NT_DIR) -c $< -o $@
# One relocatable object for the module loader.
$(WIN_B)/nt.o: $(NT_MOD_OBJ)
	$(LD) -r -o $@ $^
	@# Modules reach the kernel only through the service table: nothing
	@# else may be undefined (a compiler-made memset would fail at load).
	@test "$$($(LLVM_NM) -u $@ | awk '{print $$2}')" = "c2o_services" || \
	  { $(LLVM_NM) -u $@; echo "nt.o needs more than c2o_services"; exit 1; }
# The same key the Makefile's K7 rules sign test packs with (K7_KEY is
# set after this file is included, so it can't be a prerequisite here).
WIN_KEY = $(firstword $(wildcard keys/dev.key) $(B)/keys/dev.key)
$(WIN_B)/windows-support.c2pack: $(WIN_B)/nt.o $(WIN_B)/ntdll.dll $(WIN_KEY) tools/mkpack.py
	python3 tools/mkpack.py build --key $(WIN_KEY) --api 2 --name windows-support --version 0.1 --serial 1 \
	  --module $(WIN_B)/nt.o --lib $(WIN_B)/ntdll.dll:lib/ntdll.dll -o $@
win-w1: $(WIN_B)/windows-support.c2pack
# For the boot cases (dev-key builds only, like the K7 test packs: the
# pack is signed with the dev key, and /share/packs comes from K7's
# arguments): the pack in /share/packs, the programs in /share/win/w1.
ifeq ($(C2O_DEV_KEYS),1)
$(B)/initfs.img: $(WIN_B)/windows-support.c2pack $(W1_EXES) $(W1_BAD) $(W2_DLLF) $(W2_EXES)
INITFS_EXTRA_ARGS += file:share/packs/windows-support.c2pack=$(WIN_B)/windows-support.c2pack \
  dir:share/win dir:share/win/w1 $(foreach f,$(W1_EXES) $(W1_BAD),file:share/win/w1/$(notdir $(f))=$(f)) \
  dir:share/win/w2 dir:share/win/w2/sub \
  $(foreach f,$(filter-out %/w2sub.dll,$(W2_DLLF)) $(W2_EXES),file:share/win/w2/$(notdir $(f))=$(f)) \
  file:share/win/w2/sub/w2sub.dll=$(WIN_B)/w2/sub/w2sub.dll
endif
endif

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
$(WIN_B)/ntimage-kernel.ok: $(NT_DIR)/nt_image.c $(NT_DIR)/nt_image.h $(PE_DIR)/nt_layout.h mk/win.mk Makefile
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_K) -I$(PE_DIR) -I$(NT_DIR) -c $< -o $(WIN_B)/ntimage-kernel.o
	@test -z "$$($(LLVM_NM) -u $(WIN_B)/ntimage-kernel.o | grep -v ' pe_')" || { $(LLVM_NM) -u $(WIN_B)/ntimage-kernel.o; echo "nt_image.c calls a library function"; exit 1; }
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

$(B)/host/test_ntimage: $(PE_FREESTANDING) tests/host/test_ntimage.c $(NT_DIR)/nt_image.c $(NT_DIR)/nt_image.h $(PE_DIR)/pe.c \
                        $(WIN_B)/ntdll.dll $(W1_EXES) $(W1_BAD) $(WIN_FIXTURES)
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) -I$(PE_DIR) -I$(NT_DIR) -DWIN_DIR='"$(WIN_B)"' tests/host/test_ntimage.c \
	  $(NT_DIR)/nt_image.c $(PE_DIR)/pe.c -o $@

LDR_DIR := packs/windows/ntdll
$(B)/host/test_ldr: $(PE_FREESTANDING) tests/host/test_ldr.c $(LDR_DIR)/ldr_core.c $(LDR_DIR)/ldr_core.h $(PE_DIR)/pe.c \
                    $(WIN_B)/ntdll.dll $(W2_DLLF) $(W2_EXES)
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) -I$(PE_DIR) -I$(LDR_DIR) -DWIN_DIR='"$(WIN_B)"' tests/host/test_ldr.c \
	  $(LDR_DIR)/ldr_core.c $(PE_DIR)/pe.c -o $@

$(B)/host/test_ntvm: $(PE_FREESTANDING) tests/host/test_ntvm.c $(NT_DIR)/nt_vm.c $(NT_DIR)/nt_vm.h $(PE_DIR)/pe.c \
                     $(WIN_FIXTURES) $(W2_DLLF)
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) -I$(PE_DIR) -I$(NT_DIR) -DWIN_DIR='"$(WIN_B)"' tests/host/test_ntvm.c \
	  $(NT_DIR)/nt_vm.c $(PE_DIR)/pe.c -o $@

-include $(wildcard $(WIN_B)/*.d $(WIN_B)/ec/*.d $(WIN_B)/ntdll/*.d $(WIN_B)/w1/*.d $(WIN_B)/w2/*.d $(WIN_B)/mod/*/*/*/*.d)
