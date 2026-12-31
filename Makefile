# C2O build. Runs on the minipc (tools/box.sh), not on the Mac.
CC      := clang
CXX     := clang++
LD      := ld.lld
OBJCOPY := llvm-objcopy
HOSTCC  := clang

TARGET  := --target=aarch64-none-elf
KFLAGS  := $(TARGET) -ffreestanding -fno-builtin -nostdlib -mgeneral-regs-only \
           -fno-stack-protector -fno-pic -mcmodel=small -mno-outline-atomics -DC2O_KERNEL \
           -mbranch-protection=pac-ret \
           -O2 -g -Wall -Wextra -Werror -MMD -MP -Ikernel/include \
           -DC2O_EARLY_UART=0x09000000
# Stack safety (K4): no frame can jump the 16 KiB stack guard (clang has no
# -fstack-clash-protection for bare-metal targets), no VLAs, and x18 stays
# free for the exception vectors' stack check (vectors.S).
KSTACK     := -Wframe-larger-than=4096 -Wvla -ffixed-x18
CFLAGS_K   := $(KFLAGS) $(KSTACK) -std=c11
CXXFLAGS_K := $(KFLAGS) $(KSTACK) -std=c++20 -fno-exceptions -fno-rtti -fno-threadsafe-statics \
              -fno-use-cxa-atexit
HOSTFLAGS  := -std=c11 -D_DEFAULT_SOURCE -O1 -g -Wall -Wextra -Werror -Wno-format-nonliteral -Wno-format-security -fsanitize=address,undefined \
              -Ikernel/include -Itests/host

B := build
# K7: development builds trust the build's own key and carry the signed
# test packs; `make C2O_DEV_KEYS=0` is a release build (release keys only).
C2O_DEV_KEYS ?= 1
CFLAGS_K += -I$(B)/gen -DC2O_DEV_KEYS=$(C2O_DEV_KEYS)

KSRC_S   := $(wildcard kernel/arch/arm64/*.S kernel/core/*.S)
KSRC_C   := $(wildcard kernel/core/*.c kernel/mm/*.c kernel/lib/*.c kernel/fs/*.c kernel/lib/crypto/*.c \
                       kernel/module/*.c kernel/blk/*.c kernel/net/*.c kernel/net/core/*.c)
KSRC_CXX := $(wildcard kernel/drivers/*.cpp)
KOBJ := $(KSRC_S:%.S=$(B)/%.o) $(KSRC_C:%.c=$(B)/%.o) $(KSRC_CXX:%.cpp=$(B)/%.o)

HOST_TESTS := $(B)/host/test_kfmt $(B)/host/test_kstring $(B)/host/test_fdt $(B)/host/test_pmm $(B)/host/test_pgtable \
              $(B)/host/test_sync $(B)/host/test_runq $(B)/host/test_elf $(B)/host/test_uaccess \
              $(B)/host/test_kmalloc $(B)/host/test_path $(B)/host/test_ldisc $(B)/host/test_initfs $(B)/host/test_mkinitfs \
              $(B)/host/test_vfs $(B)/host/test_cred $(B)/host/test_vfs_perm $(B)/host/test_registry $(B)/host/test_uvm $(B)/host/test_fold \
              $(B)/host/test_vfs_k10 $(B)/host/test_rng $(B)/host/test_clock
include mk/win.mk
include mk/panic.mk
include mk/gfx.mk
include mk/win_proto.mk
include mk/text.mk
include mk/ucd.mk
include mk/auth.mk
include mk/k9.mk
include mk/display.mk
include mk/k11a.mk
include mk/k11b.mk
include mk/g5.mk
include mk/textdemo.mk
include mk/winserver.mk
include mk/disk.mk
include mk/pci.mk
include mk/net.mk
include mk/cmd.mk

# User programs: freestanding static ELF64, our own sources. They go into
# /bin of the initial file system (build/initfs.img, embedded in the kernel
# by kernel/core/initfs_blob.S and unpacked into the RAM file system at
# boot). They may use FP/SIMD (the kernel saves it per thread).
UFLAGS := $(TARGET) -ffreestanding -nostdlib -fno-pic -fno-stack-protector -mcmodel=small \
          -mno-outline-atomics -O2 -Wall -Wextra -Werror -MMD -MP -Ikernel/include -Iuser/lib
UPROGS := hello syscalls gate fault badptr fp spin tpers hog regs sh fstest exectest ttytest orphan sleep args \
          pktest packcalls envtest pie k8main k8interp vmtest bigprog pacuser \
          thrtest futextest sigtest pipetest k9stress shmtest k10test timertest waittest chantest disktest hosttest c2fstest c2fsrw permtest \
          nettest tcptest
UELFS  := $(UPROGS:%=$(B)/user/%.elf)
ULIB   := $(B)/user/lib/crt0.o $(B)/user/lib/note_c2o.o $(B)/user/lib/lib.o $(B)/user/lib/thr.o
UTLIB  := $(B)/user/lib/tcrt0.o $(B)/user/lib/note_test.o
ULD    := $(LD) -T user/user.ld -nostdlib -static -z max-page-size=4096 --strip-all

.PHONY: all test test-host test-boot clean
all: $(B)/c2o.img

# K8: static position-independent programs (ET_DYN with only RELATIVE
# relocations): pie (native) and k8main/k8interp (the k8test personality of
# the K8 boot tests). Their objects live under build/user/pie/.
UPFLAGS := $(filter-out -fno-pic,$(UFLAGS)) -fPIE
PLD     := $(LD) -pie --no-dynamic-linker -nostdlib -z max-page-size=4096 --strip-all -e _start
$(B)/user/pie/%.o: user/%.c Makefile
	@mkdir -p $(dir $@)
	$(CC) $(UPFLAGS) -c $< -o $@
$(B)/user/pie/%.o: user/%.S Makefile
	@mkdir -p $(dir $@)
	$(CC) $(UPFLAGS) -c $< -o $@
$(B)/user/pie.elf: $(B)/user/pie/pie.o $(B)/user/pie/lib/crt0.o $(B)/user/pie/lib/lib.o $(B)/user/pie/lib/note_c2o.o
	$(PLD) -o $@ $^
$(B)/user/k8main.elf: $(B)/user/pie/k8crt0.o $(B)/user/pie/k8main.o $(B)/user/pie/lib/note_k8.o
	$(PLD) -o $@ $^
$(B)/user/k8interp.elf: $(B)/user/pie/k8interp.o $(B)/user/pie/lib/note_k8.o
	$(PLD) -o $@ $^

# User rules first: GNU make 3.81 (macOS) takes the first matching
# pattern rule; 4.x the most specific. Both pick these for user/.
$(B)/user/%.o: user/%.c Makefile
	@mkdir -p $(dir $@)
	$(CC) $(UFLAGS) -c $< -o $@
$(B)/user/%.o: user/%.S Makefile
	@mkdir -p $(dir $@)
	$(CC) $(UFLAGS) -c $< -o $@

$(B)/%.o: %.S
	@mkdir -p $(dir $@)
	$(CC) $(KFLAGS) -c $< -o $@
$(B)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_K) -c $< -o $@
$(B)/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS_K) -c $< -o $@
$(B)/user/fp.elf: $(B)/user/fp.o $(B)/user/fp_asm.o $(ULIB) user/user.ld
	$(ULD) -o $@ $(filter %.o,$^)
$(B)/user/regs.elf: $(B)/user/regs.o $(B)/user/regs_asm.o $(ULIB) user/user.ld
	$(ULD) -o $@ $(filter %.o,$^)
$(B)/user/sigtest.elf: $(B)/user/sigtest.o $(B)/user/sig_asm.o $(ULIB) user/user.ld
	$(ULD) -o $@ $(filter %.o,$^)
$(B)/user/tpers.elf: $(B)/user/tpers.o $(UTLIB) user/user.ld
	$(ULD) -o $@ $(filter %.o,$^)
# pktest speaks the pktest personality (svc #0x7D), which only exists while
# the pktest pack's module is loaded: the library is built for that gate.
PKLIB := $(B)/user/pk/crt0.o $(B)/user/pk/lib.o $(B)/user/lib/note_pktest.o
$(B)/user/pk/%.o: user/lib/%.c Makefile
	@mkdir -p $(dir $@)
	$(CC) $(UFLAGS) -DC2O_USER_SVC=0x7D -c $< -o $@
$(B)/user/pk/%.o: user/lib/%.S Makefile
	@mkdir -p $(dir $@)
	$(CC) $(UFLAGS) -DC2O_USER_SVC=0x7D -c $< -o $@
$(B)/user/pktest.o: user/pktest.c Makefile
	@mkdir -p $(dir $@)
	$(CC) $(UFLAGS) -DC2O_USER_SVC=0x7D -c $< -o $@
$(B)/user/pktest.elf: $(B)/user/pktest.o $(PKLIB) user/user.ld
	$(ULD) -o $@ $(filter %.o,$^)
$(B)/user/%.elf: $(B)/user/%.o $(ULIB) user/user.ld
	$(ULD) -o $@ $(filter %.o,$^)
# ---- K7: the keyring and the boot tests' packs ----
# The build's signing key: keys/dev.key if you made one, else one made once
# per build folder. Never committed (.gitignore). The kernel trusts it
# (kernel/module/keyring.c includes the generated keyring.inc).
K7_KEY := $(firstword $(wildcard keys/dev.key) $(B)/keys/dev.key)
$(B)/keys/dev.key $(B)/keys/other.key:
	@mkdir -p $(dir $@)
	python3 tools/mkpack.py keygen $@
$(B)/gen/keyring.inc: $(K7_KEY) tools/mkpack.py
	@mkdir -p $(dir $@)
	python3 tools/mkpack.py pubkey --c $< > $@.tmp && mv $@.tmp $@
ifeq ($(C2O_DEV_KEYS),1)
$(B)/kernel/module/keyring.o: $(B)/gen/keyring.inc
endif

# Test modules: the kernel's flags plus what the module loader asks for.
MODFLAGS := $(KFLAGS) $(KSTACK) -std=c11 -g0 -fno-common -fno-asynchronous-unwind-tables -fno-unwind-tables
$(B)/packs/pktest.o: tests/boot/packs/pktest_mod.c Makefile
	@mkdir -p $(dir $@)
	$(CC) $(MODFLAGS) -c $< -o $@
$(B)/packs/k8test.o: tests/boot/packs/k8test_mod.c Makefile
	@mkdir -p $(dir $@)
	$(CC) $(MODFLAGS) -c $< -o $@
$(B)/packs/pkbadinit.o: tests/boot/packs/pktest_mod.c Makefile
	@mkdir -p $(dir $@)
	$(CC) $(MODFLAGS) -DPK_INIT_FAIL -DPK_NAME='"pkbadinit"' -c $< -o $@
$(B)/packs/pkwrongname.o: tests/boot/packs/pktest_mod.c Makefile
	@mkdir -p $(dir $@)
	$(CC) $(MODFLAGS) -DPK_NAME='"other"' -c $< -o $@
MKPACK := python3 tools/mkpack.py build --key $(K7_KEY) --api 2
PKFILES := --exec $(B)/user/pktest.elf:bin/pktest --file tests/boot/packs/readme.txt:share/readme.txt
$(B)/packs/pktest-1.c2pack: $(B)/packs/pktest.o $(B)/user/pktest.elf $(K7_KEY) tools/mkpack.py
	$(MKPACK) --name pktest --version 1.0 --serial 1 --module $< $(PKFILES) -o $@
$(B)/packs/pktest-2.c2pack: $(B)/packs/pktest.o $(B)/user/pktest.elf $(K7_KEY) tools/mkpack.py
	$(MKPACK) --name pktest --version 2.0 --serial 2 --module $< $(PKFILES) -o $@
$(B)/packs/pkdep.c2pack: tests/boot/packs/readme.txt $(K7_KEY) tools/mkpack.py
	$(MKPACK) --name pkdep --version 1.0 --serial 1 --dep pktest:2 --file $<:share/dep.txt -o $@
$(B)/packs/pkbadinit.c2pack: $(B)/packs/pkbadinit.o $(K7_KEY) tools/mkpack.py
	$(MKPACK) --name pkbadinit --version 1.0 --serial 1 --module $< --file tests/boot/packs/readme.txt:a.txt -o $@
$(B)/packs/pkwrongname.c2pack: $(B)/packs/pkwrongname.o $(K7_KEY) tools/mkpack.py
	$(MKPACK) --name pkwrongname --version 1.0 --serial 1 --module $< -o $@
$(B)/packs/pktest-otherkey.c2pack: $(B)/packs/pktest.o $(B)/user/pktest.elf $(B)/keys/other.key tools/mkpack.py
	python3 tools/mkpack.py build --key $(B)/keys/other.key --api 2 --name pktest --version 3.0 --serial 3 \
	  --module $< $(PKFILES) -o $@
$(B)/packs/pktest-tampered.c2pack: $(B)/packs/pktest-2.c2pack tests/boot/packs/damage.py
	python3 tests/boot/packs/damage.py $< $@ payload
$(B)/packs/pktest-unsigned.c2pack: $(B)/packs/pktest-2.c2pack tests/boot/packs/damage.py
	python3 tests/boot/packs/damage.py $< $@ unsigned
TESTPACKS := pktest-1 pktest-2 pkdep pkbadinit pkwrongname pktest-otherkey pktest-tampered pktest-unsigned
TESTPACK_FILES := $(TESTPACKS:%=$(B)/packs/%.c2pack)

# The initial file system: /bin (the programs), /dev (devfs's mount
# point), /etc (rootfs/etc), /tmp, and for the K7 boot tests /share/packs
# (signed test packs) and /share/modules (the raw test module).
ROOTFS := $(wildcard rootfs/etc/*)
ifeq ($(C2O_DEV_KEYS),1)
K7_SHARE := $(TESTPACK_FILES) $(B)/packs/pktest.o $(B)/packs/k8test.o
K7_SHARE_ARGS := dir:share dir:share/packs $(foreach p,$(TESTPACKS),file:share/packs/$(p).c2pack=$(B)/packs/$(p).c2pack) \
  dir:share/modules file:share/modules/pktest.o=$(B)/packs/pktest.o file:share/modules/k8test.o=$(B)/packs/k8test.o
endif
# K8: mk/*.mk files add their own files without editing this rule: append
# mkinitfs arguments to INITFS_EXTRA_ARGS (the recipe reads it late) and
# give the files as prerequisites on a line of their own,
# `$(B)/initfs.img: <files>` (make merges prerequisite lines).
$(B)/initfs.img: tools/mkinitfs.py $(UELFS) $(ROOTFS) $(K7_SHARE) Makefile
	python3 tools/mkinitfs.py $@ dir:bin $(foreach p,$(UPROGS),file:bin/$(p)=$(B)/user/$(p).elf) \
	  dir:dev dir:etc $(foreach f,$(ROOTFS),file:etc/$(notdir $(f))=$(f)) dir:tmp $(K7_SHARE_ARGS) $(INITFS_EXTRA_ARGS)
# The kernel embeds the archive with .incbin.
$(B)/kernel/core/initfs_blob.o: $(B)/initfs.img

$(B)/c2o.elf: $(KOBJ) kernel/arch/arm64/linker.ld
	$(LD) -T kernel/arch/arm64/linker.ld -nostdlib -o $@ $(KOBJ)
$(B)/c2o.img: $(B)/c2o.elf
	$(OBJCOPY) -O binary $< $@
	python3 tools/check_image.py $@ $<
	@# The mem*/str* functions must not have been turned into calls to themselves.
	@! llvm-objdump -d $(B)/kernel/lib/string.o | grep -E "\sb(l)?\s.*<(memset|memcpy|memmove|memcmp|strlen|strcmp|strncmp)>$$" || \
	  { echo "string.o calls a library function"; exit 1; }

# Under other names, so they don't take the place of the test's own C library.
$(B)/host/test_kstring: tests/host/test_kstring.c kernel/lib/string.c
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) -fno-builtin -DSTRING_TEST -c kernel/lib/string.c -o $@.o
	$(HOSTCC) $(HOSTFLAGS) tests/host/test_kstring.c $@.o -o $@
$(B)/host/test_kfmt: tests/host/test_kfmt.c kernel/core/kfmt.c
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) $^ -o $@
$(B)/host/test_fdt: tests/host/test_fdt.c kernel/core/fdt.c $(B)/host/virt.dtb $(B)/host/virt-v2m.dtb
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) -DVIRT_DTB='"$(B)/host/virt.dtb"' -DVIRT_V2M_DTB='"$(B)/host/virt-v2m.dtb"' tests/host/test_fdt.c kernel/core/fdt.c -o $@
$(B)/host/test_pmm: tests/host/test_pmm.c kernel/mm/pmm.c
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) $^ -o $@
$(B)/host/test_pgtable: tests/host/test_pgtable.c kernel/mm/pgtable.c kernel/mm/pmm.c
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) $^ -o $@
$(B)/host/test_sync: tests/host/test_sync.c kernel/core/lockrank.c
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) -pthread $^ -o $@
$(B)/host/test_runq: tests/host/test_runq.c kernel/core/runq.c
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) $^ -o $@
$(B)/host/test_elf: tests/host/test_elf.c kernel/core/elf.c kernel/core/binfmt.c kernel/core/personality.c \
                    kernel/core/registry.c $(B)/user/hello.elf
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) -DHELLO_ELF='"$(B)/user/hello.elf"' $(filter %.c,$^) -o $@
$(B)/host/test_registry: tests/host/test_registry.c kernel/core/binfmt.c kernel/core/personality.c kernel/core/registry.c
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) $^ -o $@
$(B)/host/test_uaccess: tests/host/test_uaccess.c kernel/mm/uaccess.c kernel/mm/pgtable.c kernel/mm/pmm.c
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) $^ -o $@
$(B)/host/test_uvm: tests/host/test_uvm.c kernel/mm/uvm.c kernel/mm/shm.c kernel/mm/pgtable.c kernel/mm/pmm.c kernel/mm/kmalloc.c
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) $^ -o $@
$(B)/host/test_kmalloc: tests/host/test_kmalloc.c kernel/mm/kmalloc.c kernel/mm/pmm.c
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) $^ -o $@
$(B)/host/test_path: tests/host/test_path.c kernel/fs/path.c
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) $^ -o $@
# K10: name folding; on macOS the test also checks the table against ICU.
FOLD_ORACLE := $(if $(filter Darwin,$(shell uname -s)),-licucore,)
$(B)/host/test_fold: tests/host/test_fold.c kernel/lib/fold.c kernel/lib/fold_table.h
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) $(filter %.c,$^) $(FOLD_ORACLE) -o $@
$(B)/host/test_ldisc: tests/host/test_ldisc.c kernel/core/ldisc.c
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) $^ -o $@
$(B)/host/test_initfs: tests/host/test_initfs.c kernel/fs/initfs.c $(B)/initfs.img
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) -DINITFS_IMG='"$(B)/initfs.img"' $(filter %.c,$^) -o $@
$(B)/host/test_mkinitfs: tests/host/test_mkinitfs.py tools/mkinitfs.py
	@mkdir -p $(dir $@)
	printf '#!/bin/sh\nexec python3 -I tests/host/test_mkinitfs.py\n' > $@ && chmod +x $@
$(B)/host/test_vfs: tests/host/test_vfs.c kernel/core/cred.c kernel/fs/vfs.c kernel/fs/ramfs.c kernel/fs/path.c kernel/fs/initfs.c kernel/lib/fold.c \
                    kernel/mm/kmalloc.c kernel/mm/pmm.c kernel/mm/uaccess.c kernel/mm/pgtable.c $(B)/initfs.img
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) -DINITFS_IMG='"$(B)/initfs.img"' $(filter %.c,$^) -o $@
# U1: the permission rules, and the VFS asking them for two users.
$(B)/host/test_cred: tests/host/test_cred.c kernel/core/cred.c kernel/include/cred.h kernel/include/c2o_abi.h
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) $(filter %.c,$^) -o $@
$(B)/host/test_vfs_perm: tests/host/test_vfs_perm.c kernel/core/cred.c kernel/fs/vfs.c kernel/fs/ramfs.c kernel/fs/path.c kernel/fs/initfs.c \
                         kernel/lib/fold.c kernel/mm/kmalloc.c kernel/mm/pmm.c kernel/mm/uaccess.c kernel/mm/pgtable.c
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) $^ -o $@
# K10: links, rename, metadata, folding mounts, overlays (decision 024).
$(B)/host/test_vfs_k10: tests/host/test_vfs_k10.c kernel/core/cred.c kernel/fs/vfs.c kernel/fs/ramfs.c kernel/fs/path.c kernel/fs/initfs.c \
                        kernel/lib/fold.c kernel/mm/kmalloc.c kernel/mm/pmm.c kernel/mm/uaccess.c kernel/mm/pgtable.c
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) $^ -o $@
# K10: the random number generator and the clock's arithmetic.
$(B)/host/test_rng: tests/host/test_rng.c kernel/core/random.c kernel/lib/crypto/chacha20.c kernel/lib/crypto/sha512.c
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) $^ -lm -o $@
$(B)/host/test_clock: tests/host/test_clock.c kernel/core/clock.c
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) $^ -o $@
$(B)/host/virt.dtb:
	@mkdir -p $(dir $@)
	qemu-system-aarch64 -machine virt,gic-version=3,dumpdtb=$@ -cpu cortex-a76 -smp 4 -m 512M -nographic -nic none >/dev/null
# The MSI layout HVF gives (a GICv2m frame, no ITS), reproduced under TCG.
$(B)/host/virt-v2m.dtb:
	@mkdir -p $(dir $@)
	@# msi= is new (QEMU 11); an older QEMU leaves an empty file and test_fdt skips that tree.
	qemu-system-aarch64 -machine virt,gic-version=3,msi=gicv2m,dumpdtb=$@ -cpu cortex-a76 -smp 4 -m 512M -nographic -nic none >/dev/null 2>&1 || : > $@

test-host: $(HOST_TESTS)
	@# Tests feed huge sizes to malloc on purpose; ASan on Linux aborts on
	@# those unless told to return NULL like the real allocator.
	@for t in $(HOST_TESTS); do ASAN_OPTIONS=allocator_may_return_null=1$${ASAN_OPTIONS:+:$$ASAN_OPTIONS} $$t || exit 1; done

test-boot: $(B)/c2o.img
	sh tests/boot/run.sh $(B)/c2o.img

test: test-host test-k7 test-boot

clean:
	rm -rf $(B)

# Flags live here: a change must rebuild everything.
$(KOBJ): Makefile

-include $(KOBJ:.o=.d) $(wildcard $(B)/user/*.d $(B)/user/lib/*.d $(B)/user/pk/*.d $(B)/user/pie/*.d $(B)/user/pie/lib/*.d)

# K7: module, pack and signature tests (tools/box.sh test-k7).
include mk/k7.mk
# Mac track (M1): the darwin pack (mk/mac.mk).
include mk/mac.mk
