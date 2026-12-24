# The network core (N0, decision 031) and N1's pure parts (034): host tests, the network simulator,
# the fuzzer, the tcpdump check and the freestanding check. Our own rules.
#
# Works on its own:   make -f mk/net.mk test-net
# and is included by the root Makefile after mk/text.mk, so its test
# programs also run in `make test-host`.
#
#   test-net       every network host test (ASan/UBSan, fatal), the tcpdump
#                  check of a capture, and the freestanding check
#
# The kernel image takes kernel/net/ through the root Makefile's lists (N1).

B        ?= build
HOSTCC   ?= clang
NET_CC   ?= clang
LLVM_NM  ?= llvm-nm
NET_LD   ?= ld.lld

# TCP (N2a, decision 036) is not in the kernel yet: NET_SRC is what the image
# has, NET_TSRC all of it, built with C2O_NET_TCP.
NET_TSRC := $(wildcard kernel/net/core/*.c)
NET_SRC  := $(filter-out kernel/net/core/tcp%.c,$(NET_TSRC))
NET_HDR  := kernel/include/net.h kernel/net/core/internal.h
NET_T    := tests/host/net
NET_HF   := -std=c11 -D_DEFAULT_SOURCE -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
            -fno-sanitize-recover=all -Ikernel/include -Itests/host -I$(NET_T)
NET_TESTS := $(patsubst %,$(B)/host/test_net_%,basic arp ip frag route review kernel heap) $(B)/host/test_netsim \
             $(B)/host/fuzz_net $(B)/host/net_pcap $(B)/host/test_vnet \
             $(B)/host/test_netabi $(B)/host/net_pcap_tcp
NET_TCP_TESTS := $(patsubst %,$(B)/host/%,test_tcp_state test_tcp_proto test_tcp_review test_tcp_loss test_tcp_cc test_tcp_mem fuzz_tcp)
NET_TESTS += $(NET_TCP_TESTS)

HOST_TESTS += $(NET_TESTS)

NET_THDR := $(NET_HDR) kernel/include/net_tcp.h kernel/net/core/tcp_int.h $(NET_T)/tcp_check.h $(NET_T)/tcp_pair.h \
            $(NET_T)/tcp_rig.h $(NET_T)/netsim.c $(NET_T)/netsim.h $(NET_T)/net_test.h
$(NET_TCP_TESTS): $(B)/host/%: $(NET_T)/%.c $(NET_THDR) $(NET_TSRC) mk/net.mk
	@mkdir -p $(dir $@)
	$(HOSTCC) $(NET_HF) -Wno-unused-function -DC2O_NET_TCP $< $(NET_TSRC) $(NET_TMORE) -lm -o $@
$(B)/host/test_tcp_mem: NET_TMORE := kernel/mm/kmalloc.c kernel/mm/pmm.c
$(B)/host/test_tcp_mem: kernel/mm/kmalloc.c kernel/mm/pmm.c kernel/include/kmalloc.h kernel/include/pmm.h
# The older tests again with TCP built in: what N2b will switch on.
NET_BOTH := $(patsubst %,$(B)/host/with_tcp/%,test_net_basic test_net_arp test_net_ip test_net_frag test_net_route \
              test_net_review test_net_kernel fuzz_net)
$(NET_BOTH): $(B)/host/with_tcp/%: $(NET_T)/%.c $(NET_THDR) $(NET_TSRC) mk/net.mk
	@mkdir -p $(dir $@)
	$(HOSTCC) $(NET_HF) -DC2O_NET_TCP $< $(NET_TSRC) -o $@

$(B)/host/test_net_%: $(NET_T)/test_net_%.c $(NET_T)/net_test.h $(NET_SRC) $(NET_HDR) mk/net.mk
	@mkdir -p $(dir $@)
	$(HOSTCC) $(NET_HF) $(filter %.c,$^) -o $@
# The pool on the kernel's real heap.
$(B)/host/test_net_heap: kernel/mm/kmalloc.c kernel/mm/pmm.c kernel/include/kmalloc.h kernel/include/pmm.h
$(B)/host/test_netsim: $(NET_T)/test_netsim.c $(NET_T)/netsim.c $(NET_T)/netsim.h $(NET_T)/net_test.h \
                       $(NET_SRC) $(NET_HDR) mk/net.mk
	@mkdir -p $(dir $@)
	$(HOSTCC) $(NET_HF) $(filter %.c,$^) -o $@
$(B)/host/fuzz_net: $(NET_T)/fuzz_net.c $(NET_T)/net_test.h $(NET_SRC) $(NET_HDR) mk/net.mk
	@mkdir -p $(dir $@)
	$(HOSTCC) $(NET_HF) $(filter %.c,$^) -o $@
# The virtio network driver's pure part (N1).
$(B)/host/virtio_net_core.o: kernel/drivers/virtio_net_core.cpp kernel/include/virtio_net.h mk/net.mk
	@mkdir -p $(dir $@)
	$(HOSTCC) -std=c++20 -fno-exceptions -fno-rtti $(filter-out -std=%,$(NET_HF)) -c $< -o $@
$(B)/host/test_vnet: $(NET_T)/test_vnet.c $(B)/host/virtio_net_core.o kernel/include/virtio_net.h mk/net.mk
	@mkdir -p $(dir $@)
	$(HOSTCC) $(NET_HF) $(filter %.c %.o,$^) -o $@
$(B)/host/test_netabi: $(NET_T)/test_netabi.c kernel/net/netabi.c kernel/include/netabi.h kernel/include/c2o_abi.h \
                       $(NET_HDR) mk/net.mk
	@mkdir -p $(dir $@)
	$(HOSTCC) $(NET_HF) $(filter %.c,$^) -o $@
# A program that writes a capture and has tcpdump read it (test-host runs
# every HOST_TESTS entry without arguments).
$(B)/host/net_pcap: $(B)/host/test_netsim $(NET_T)/check_pcap.py mk/net.mk
	@printf '#!/bin/sh\nset -e\n%s %s\nexec python3 -I %s %s\n' \
	  $(B)/host/test_netsim $(B)/host/net.pcap $(NET_T)/check_pcap.py $(B)/host/net.pcap > $@
	@chmod +x $@
$(B)/host/net_pcap_tcp: $(B)/host/test_tcp_loss $(NET_T)/check_pcap.py mk/net.mk
	@printf '#!/bin/sh\nset -e\n%s %s\nexec python3 -I %s %s tcp\n' \
	  $(B)/host/test_tcp_loss $(B)/host/net_tcp.pcap $(NET_T)/check_pcap.py $(B)/host/net_tcp.pcap > $@
	@chmod +x $@

# Freestanding: compiled with the kernel's flags, linked into one object;
# only the kernel's own memory functions may be left undefined.
NET_KFLAGS := --target=aarch64-none-elf -ffreestanding -fno-builtin -nostdlib -mgeneral-regs-only \
              -fno-stack-protector -fno-pic -mcmodel=small -mno-outline-atomics -mbranch-protection=pac-ret \
              -DC2O_KERNEL -O2 -std=c11 -Wall -Wextra -Werror -Wframe-larger-than=4096 -Wvla -ffixed-x18 \
              -Ikernel/include
NET_KOBJ := $(NET_SRC:kernel/net/core/%.c=$(B)/netcheck/%.o)
$(B)/netcheck/%.o: kernel/net/core/%.c $(NET_HDR) mk/net.mk
	@mkdir -p $(dir $@)
	$(NET_CC) $(NET_KFLAGS) -c $< -o $@
NET_KTOBJ := $(NET_TSRC:kernel/net/core/%.c=$(B)/netcheck-tcp/%.o)
$(B)/netcheck-tcp/%.o: kernel/net/core/%.c $(NET_HDR) kernel/include/net_tcp.h kernel/net/core/tcp_int.h mk/net.mk
	@mkdir -p $(dir $@)
	$(NET_CC) $(NET_KFLAGS) -DC2O_NET_TCP -c $< -o $@
$(B)/netcheck/freestanding.ok: $(NET_KOBJ) $(NET_KTOBJ)
	$(NET_LD) -r -o $(B)/netcheck/libnet.o $(NET_KOBJ)
	$(NET_LD) -r -o $(B)/netcheck/libnet_tcp.o $(NET_KTOBJ)
	@syms=$$($(LLVM_NM) -u $(B)/netcheck/libnet.o $(B)/netcheck/libnet_tcp.o) || { echo "net: $(LLVM_NM) failed"; exit 1; }; \
	bad=$$(printf '%s\n' "$$syms" | awk 'NF > 1 {print $$NF}' | sort -u | \
	  grep -v -x -E 'memset|memcpy|memmove|memcmp' || true); \
	if [ -n "$$bad" ]; then echo "net: outside symbols: $$bad"; exit 1; fi; touch $@

.PHONY: test-net test-net-both fuzz-tcp-long bench-tcp
# Speed on this machine, without sanitizers.
$(B)/host/bench_tcp: $(NET_T)/bench_tcp.c $(NET_THDR) $(NET_TSRC) mk/net.mk
	@mkdir -p $(dir $@)
	$(HOSTCC) $(filter-out -fsanitize% -fno-sanitize% -O1,$(NET_HF)) -O2 -Wno-unused-function -DC2O_NET_TCP $< $(NET_TSRC) -o $@
bench-tcp: $(B)/host/bench_tcp
	$(B)/host/bench_tcp
test-net-both: $(NET_BOTH)
	@for t in $(NET_BOTH); do $$t || exit 1; done
# A million segments; test-net runs fewer.
fuzz-tcp-long: $(B)/host/fuzz_tcp
	$(B)/host/fuzz_tcp 1000000 1
test-net: $(NET_TESTS) $(B)/netcheck/freestanding.ok
	@for t in $(NET_TESTS); do $$t || exit 1; done
	@# The freestanding check itself: without its symbol lister it must fail.
	@if $(MAKE) -f mk/net.mk B=$(B)/no-nm LLVM_NM=c2o-no-such-nm $(B)/no-nm/netcheck/freestanding.ok >/dev/null 2>&1; \
	then echo "net: the freestanding check passes without llvm-nm"; exit 1; fi
