# Windows track (W0): the PE32+ parser's host test and the ARM64 PE test
# kit. Included by the root Makefile right after HOST_TESTS. Our own rules.
#
# The test kit builds ARM64 Windows programs and DLLs with clang and
# lld-link, with no Microsoft headers or libraries: c2o-crt0.lib supplies
# what a CRT normally would, import libraries come from .def files
# (llvm-dlltool). -ffreestanding turns unwind tables off, so the flags ask
# for them again (.pdata/.xdata, which SEH needs). Needs lld-link,
# llvm-dlltool, llvm-lib and llvm-readobj on PATH (Homebrew llvm + lld on
# the Mac, the llvm packages on the box).
PE_DIR   := packs/windows/common
WIN_B    := $(B)/win
WINCC    := clang
WINFLAGS := --target=aarch64-pc-windows-msvc -ffreestanding -fno-builtin -fno-stack-protector \
            -fasynchronous-unwind-tables \
            -O2 -Wall -Wextra -Werror -MMD -MP
WINLINK  := lld-link /nologo /nodefaultlib /machine:arm64
WIN_FIXTURES := $(WIN_B)/hello.exe $(WIN_B)/testdll.dll $(WIN_B)/delaydll.dll $(WIN_B)/hybrid-x.dll
WIN_FACTS    := $(WIN_FIXTURES:%=%.facts)
WIN_REFUSED  := $(WIN_B)/hybrid-ec.dll

HOST_TESTS += $(B)/host/test_pe

.PHONY: win-kit
win-kit: $(WIN_FIXTURES) $(WIN_FACTS) $(WIN_REFUSED)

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
	llvm-lib /nologo /machine:arm64 /out:$@ $^
$(WIN_B)/ntdll.lib: tools/win/def/ntdll.def
	@mkdir -p $(dir $@)
	llvm-dlltool -m arm64 -d $< -l $@

# DLLs: their own entry point, exports from dllexport or a .def file.
$(WIN_B)/testdll.dll: $(WIN_B)/testdll.o tools/win/progs/testdll.def
	$(WINLINK) /dll /entry:DllMainCRTStartup /def:tools/win/progs/testdll.def \
	  /out:$@ /implib:$(WIN_B)/testdll.lib $(WIN_B)/testdll.o
$(WIN_B)/testdll.lib: $(WIN_B)/testdll.dll
$(WIN_B)/delaydll.dll: $(WIN_B)/delaydll.o
	$(WINLINK) /dll /entry:DllMainCRTStartup /out:$@ /implib:$(WIN_B)/delaydll.lib $<
$(WIN_B)/delaydll.lib: $(WIN_B)/delaydll.dll

$(WIN_B)/hello.exe: $(WIN_B)/hello.o $(WIN_B)/c2o-crt0.lib $(WIN_B)/ntdll.lib $(WIN_B)/testdll.lib \
                    $(WIN_B)/delaydll.lib
	$(WINLINK) /subsystem:console /entry:mainCRTStartup /delayload:delaydll.dll /out:$@ $^

# ARM64EC and ARM64X builds of one DLL (no load config: we have no CRT, so
# lld-link warns that _load_config_used and __chpe_metadata are missing).
$(WIN_B)/ec/%.o: tools/win/progs/%.c mk/win.mk
	@mkdir -p $(dir $@)
	$(WINCC) $(subst aarch64-pc-windows-msvc,arm64ec-pc-windows-msvc,$(WINFLAGS)) -c $< -o $@
$(WIN_B)/hybrid-ec.dll: $(WIN_B)/ec/hybrid.o $(WIN_B)/ec/ec_stub.o
	$(subst arm64,arm64ec,$(WINLINK)) /dll /entry:DllMainCRTStartup /out:$@ $^ 2>&1 | grep -v "is missing" || true
	@test -f $@
$(WIN_B)/hybrid-x.dll: $(WIN_B)/hybrid.o $(WIN_B)/ec/hybrid.o $(WIN_B)/ec/ec_stub.o
	$(subst arm64,arm64x,$(WINLINK)) /dll /entry:DllMainCRTStartup /out:$@ $^ 2>&1 | grep -v "is missing" || true
	@test -f $@

# What llvm-readobj (the oracle) sees, as plain fact lines test_pe compares.
$(WIN_B)/%.facts: $(WIN_B)/% tools/win/readobj_facts.py
	python3 tools/win/readobj_facts.py $< > $@

$(B)/host/test_pe: tests/host/test_pe.c $(PE_DIR)/pe.c $(PE_DIR)/pe.h $(WIN_FIXTURES) $(WIN_FACTS) $(WIN_REFUSED)
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) -I$(PE_DIR) -DWIN_DIR='"$(WIN_B)"' tests/host/test_pe.c $(PE_DIR)/pe.c -o $@

-include $(wildcard $(WIN_B)/*.d $(WIN_B)/ec/*.d)
