# /bin/c2o, the one command for everything typed (decision 038,
# docs/modules/commands.md), its library c2o-cmd (user/lib/cmd), its short
# names (links in the archive) and their host tests. Included by the root
# Makefile before the user programs' rules. Our own rules.
#
#   test-cmd       the host tests alone (also part of make test-host)

CMD_DIR  := user/lib/cmd
CMD_LIB  := $(wildcard $(CMD_DIR)/*.c)
CMD_HDR  := $(wildcard $(CMD_DIR)/*.h) kernel/include/c2o_abi.h
CMD_T    := tests/host/cmd
CMD_HB   := $(B)/host/cmd
CMD_UB   := $(B)/user/cmd

# The short names: links to it in the archive. test_c2o_table checks them
# against the table's.
CMD_SHORT := nc ping netinfo df hub mount umount sync

# ---- Host tests ----
CMD_HF    := -DCMD_SHORT='"$(CMD_SHORT)"' -I$(CMD_DIR) -I$(CMD_T) -fno-sanitize-recover=all
CMD_TESTS := $(B)/host/test_cmd_text $(B)/host/test_cmd_parse $(B)/host/fuzz_cmd $(B)/host/test_c2o_table $(B)/host/test_c2o_run
HOST_TESTS += $(CMD_TESTS)
$(B)/host/test_c2o_table: user/c2o/table.c user/c2o/run.h
$(B)/host/test_c2o_run: CMD_HF := -I$(CMD_T)/fake -Iuser -Iuser/c2o $(CMD_HF)
$(B)/host/test_c2o_run: CMD_MORE := $(filter-out user/c2o/main.c,$(wildcard user/c2o/*.c))
$(B)/host/test_c2o_run: $(wildcard user/c2o/*.[ch]) user/nets.h $(wildcard $(CMD_T)/fake/*.h)
$(CMD_TESTS): $(B)/host/%: $(CMD_T)/%.c $(CMD_T)/cmd_test.h $(CMD_LIB) $(CMD_HDR) mk/cmd.mk
	@mkdir -p $(dir $@)
	$(HOSTCC) $(HOSTFLAGS) $(CMD_HF) $< $(CMD_MORE) $(CMD_LIB) -o $@

.PHONY: test-cmd
test-cmd: $(CMD_TESTS)
	@for t in $(CMD_TESTS); do $$t || exit 1; done

# ---- /bin/c2o ----
# One file for all of it: small code (-Oz), a section for each function, and
# only what is called is linked (as mk/winserver.mk does; UFLAGS is set after
# this file is included: =).
CMD_SRC   := $(wildcard user/c2o/*.c)
CMD_OBJ   := $(CMD_SRC:user/%.c=$(CMD_UB)/%.o) $(CMD_LIB:user/%.c=$(CMD_UB)/%.o)
CMD_START := $(B)/user/lib/crt0.o $(B)/user/lib/note_c2o.o $(CMD_UB)/lib/lib.o
CMD_UFLAGS = $(UFLAGS) -Oz -Iuser -I$(CMD_DIR) -I$(B)/gen -DC2O_DEV_KEYS=$(C2O_DEV_KEYS) -ffunction-sections -fdata-sections
$(CMD_UB)/%.o: user/%.c $(CMD_HDR) user/c2o/run.h user/nets.h user/lib/c2o.h mk/cmd.mk Makefile
	@mkdir -p $(dir $@)
	$(CC) $(CMD_UFLAGS) -c $< -o $@
$(CMD_UB)/c2o/main.o: $(B)/gen/buildid.h
$(B)/user/c2o.elf: $(CMD_OBJ) $(CMD_START) user/c2o/c2o.ld
	$(subst user/user.ld,user/c2o/c2o.ld,$(ULD)) --gc-sections -o $@ $(filter %.o,$^)

$(B)/initfs.img: $(B)/user/c2o.elf mk/cmd.mk
INITFS_EXTRA_ARGS += file:bin/c2o=$(B)/user/c2o.elf $(foreach n,$(CMD_SHORT),link:bin/$(n)=c2o)
