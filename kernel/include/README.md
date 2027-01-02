# kernel/include/

Headers shared by the C code, the C++ drivers and the host tests (the Makefile adds this folder with `-Ikernel/include`). Headers with `extern "C"` guards are callable from C++.

## Files
| File | What |
|---|---|
| [binfmt.h](binfmt.h) | `struct binfmt` (name, probe, load, K8 `fixup`), `struct exec_image` / `exec_seg` (`SEG_R/W/X`, `SEG_RESERVE`; up to 64 segments, `IMG_RELOC`, `maxflags`, stack sizes), `exec_image_check`, the registry functions. |
| [c2o_abi.h](c2o_abi.h) | The native ABI, shared with `user/`: `C2O_SVC_IMM` (0xC2), the `SYS_*` call numbers (`SYS_COUNT` bounds them; K8: `SYS_SPAWNX` 23, `SYS_EXECX` 24 with `struct c2o_spawnx` and its limits), the `C2O_E*` errors, open flags, seek whence, `C2O_WNOHANG`, `C2O_PATH_MAX`/`NAME_MAX`/`FD_MAX`/`IO_MAX`/`ARGS_MAX`/`ARGC_MAX`, `struct c2o_stat` and `struct c2o_dirent`, `C2O_STATUS_FAULT/GATE/BADSYS` (K8: -130, unknown call in a personality), the note type, the user address layout (`USER_MIN`, `USER_IMAGE_TOP`, `USER_STACK_TOP`, `USER_STACK_SIZE`, `USER_TOP`, `USER_IMAGE_MAX`). K8 part b: `SYS_MMAP` 25, `SYS_MUNMAP` 26, `SYS_MPROTECT` 27, `C2O_PROT_*`, `C2O_MAP_*` (FIXED, NOREPLACE, ANON, RESERVE, GUARD) and `struct c2o_vminfo`. |
| [c2pack.h](c2pack.h) | K7: `.c2pack` format 1: `c2pack_open`, `c2pack_file`, `c2pack_dep`, `c2pack_check_file`, `c2pack_check_payload`, `C2PACK_E*`. |
| [c2sig.h](c2sig.h) | K7: the 80-byte signature block, domains (pack, index), key ids, `c2sig_check` against a keyring. |
| [driver.h](driver.h) | Driver registry: `drivers_probe`, `driver_count`, and the C++ `Driver` base class (name, compatible, start order, virtual `start`). |
| [deflate.h](deflate.h) | The zlib compressor: `zlib_compress` and `adler32`. |
| [ed25519.h](ed25519.h) | K7: `ed25519_verify`, `ed25519_verify_pieces` (strict policy), `ED25519_E*`. |
| [elf.h](elf.h) | `elf_probe`, `elf_load`, `elf_binfmt` and the `ELF_E*` error codes. |
| [exec.h](exec.h) | K8: `struct exec_ctx` and the `exec_*` services hooks use during a build (`exec_map`, `exec_reserve`, `exec_write`, `exec_read`, `exec_push`, `exec_load_image`). |
| [fdt.h](fdt.h) | Device tree reader API: `struct fdt`, `fdt_open`, `fdt_find_compatible`, `fdt_find_path`, `fdt_prop`, `fdt_reg` (translated through `ranges`), `fdt_reg_raw`, `fdt_interrupt`, `fdt_memreserve`, `fdt_child`, `fdt_by_phandle`, `fdt_cpu_ids`, `fdt_be32`; PCI host bridges (G-utm P0): `fdt_pci_windows`, `fdt_pci_bus_range`, `fdt_pci_intx` (`interrupt-map`), `fdt_pci_msi` (`msi-map`/`msi-parent`). |
| [gic_sgi.h](gic_sgi.h) | Pure functions computing `ICC_SGI1R_EL1` values: `gic_sgi1r_value` (one CPU) and `gic_sgi1r_others`. Host-tested. |
| [initfs.h](initfs.h) | The initial archive format (`C2OINIT1`) and its iterator: `initfs_open`, `initfs_next`. |
| [irq.h](irq.h) | Interrupt layer: `struct irq_chip`, `irq_set_chip`, `irq_register`, `irq_handle`, `irq_cpu_init`, `irq_send_ipi`, `IRQ_MAX`, `IRQ_LEVEL`/`IRQ_EDGE`. |
| [kernel.h](kernel.h) | Core services: `kprintf`, console functions, `panic`, `early_panic`, `panic_begin`, `current_el`, and the `mem*`/`str*` declarations. |
| [klog.h](klog.h) | The log ring: `klog_putc`, `klog_head`, `klog_read` (the bytes before a mark, lock-free), `KLOG_SIZE` (16 KiB). |
| [kfmt.h](kfmt.h) | `kvfmt`, `ksnprintf`, `kvsnprintf` and the supported conversions. |
| [kmalloc.h](kmalloc.h) | `kmalloc`, `kfree`, `kmalloc_max`. |
| [kmodule.h](kmodule.h) | K7: `struct kmodule`, `kmodule_load` (link into the module window, W^X, I-cache sync, run `init` as the owner of its registrations), `kmodule_unload` (`C2O_EBUSY` while in use), `kmodule_find`, `kmodule_count`, the export table. |
| [kmutex.h](kmutex.h) | `struct kmutex`, `KMUTEX_INIT`, `kmutex_lock/unlock/held` (host builds get a plain struct for stubs). |
| [harden.h](harden.h) | PAN and PAuth: `pauth_state` (keys, in `start.S`'s `.rodata`), `pauth_make_keys`, `pan_level`, `pauth_level`, `pan_on`, `pauth_on`, `pac_sign`, `harden_report`, `ktest_el0_mode`/`ktest_el0_entry`, and the `C2O_PAC_*` constants shared with `user/pacuser.c`. |
| [ktest.h](ktest.h) | `ktest_sched`, `ktest_user`, `ktest_fs`, `ktest_pack`, `ktest_harden`, the entries for boot-time tests, and `run_init`. |
| [ldisc.h](ldisc.h) | The line discipline: `struct ldisc`, `ldisc_input`, `ldisc_read`, the key bindings. |
| [lockrank.h](lockrank.h) | `struct lockrank` and `lockrank_acquire/release/highest`; `LOCKRANK_DEPTH` is 8. |
| [memory.h](memory.h) | Boot memory setup: `memory_init`, `memory_selftest`, `memory_ram_ranges`, `memory_nomap_ranges`, `memory_finish`. |
| [mmio.h](mmio.h) | `mmio_read32/64` and `mmio_write32/64` as inline-asm plain LDR/STR. All device register access must use these, because Apple's hypervisor cannot emulate LDP/STP or indexed forms. |
| [module.h](module.h) | K7, API 2 in K8 (`MODULE_API_VERSION` 2): the ELF relocatable loader (`mod_layout`, `mod_link`), `struct c2o_module` (the descriptor every module defines), `struct ksym`, `MODULE_API_VERSION`, `MOD_E*`. |
| [pack.h](pack.h) | K7: `pack_install`, `pack_remove`, `pack_list` (files under `/packs/<name>/`, anti-rollback, dependencies) and the keyring `pack_keys`. |
| [panic.h](panic.h) | `panic_fault`, `panic_qr_init`, `panic_qr_mark`, `panic_qr_emit`, the test hook `console_test_panic_locked`, and `struct panic_screen` with `panic_screen_set` (the hook a display driver can use to show the code). |
| [panic_payload.h](panic_payload.h) | The panic report as data: `panic_payload_build` (record, zlib, digits, log fitting, symbol), `panic_payload_url`, `panic_qr_render` (text), `panic_digits`. |
| [path.h](path.h) | `path_resolve` (cwd + path → canonical absolute path), `path_split`, K10 `path_get`/`path_put` (page-sized path buffers). |
| [percpu.h](percpu.h) | `struct cpu` (lock ranks, current and idle thread, id, MPIDR, GIC redistributor, timer deadline, the sleeper deadline it is armed for, counters), `this_cpu()` through `TPIDR_EL1`, `MAX_CPUS` (8), stack slot constants. |
| [personality.h](personality.h) | `struct personality` (name, gate immediate, call-number register, dispatch; K8: `struct pers_ops` hooks `exec_setup`, `build_stack`, `thread_start`/`thread_exit`, `exit`, `PERS_RET_*`, `PERS_TPIDRRO_CPU`, `PERS_EXIT_*`), the registry, `native_personality`, `test_personality`. |
| [pgtable.h](pgtable.h) | Page-table API (`pt_map`, `pt_unmap`, `pt_translate`, `pt_free`) and `PT_R/W/X/DEVICE/BLOCKS/U` flags (`PT_U`: an EL0 page, ASID-tagged, never kernel-executable). Part b: `PT_UNONE`, `pt_prealloc`, `pt_next_page`. |
| [pmm.h](pmm.h) | Page allocator API, `PAGE_SIZE`, `PMM_MAX_ORDER`, `struct mem_range`. |
| [process.h](process.h) | `struct process` (with its descriptor table, working directory and children's wait queue), `struct fpstate`, `PROC_MAX` (64), spawn/exec/wait/exit, `process_args_check`, `process_set_init`, `proc_switch`, `syscall_entry`, `user_fault`, `fpsimd_save/load`. |
| [psci.h](psci.h) | `psci_init`, `psci_method`, `psci_version`, `psci_system_off`, `psci_cpu_on`. |
| [qr.h](qr.h) | The QR encoder: `qr_encode` over segments, `qr_module`, `qr_data_bits`, `qr_segments_bits`, `qr_penalty`, versions 1-40 at ECC L and M. |
| [registry.h](registry.h) | K7: what the binfmt and personality registries share: the lock, owners, `registry_count`/`in_use`/`drop`/`close`/`reopen`, `REG_ENOENT`/`REG_EBUSY`. |
| [runq.h](runq.h) | Run queue, sleep queue and `wakearm` (whose timer wakes the first sleeper) structures and functions. |
| [sha512.h](sha512.h) | K7: SHA-512 (`sha512_init/update/final`, `sha512`). |
| [services.h](services.h) | K8: `struct c2o_services` (versioned, grows only at its end) and `c2o_services(version)`. Part b: `vm_map`, `vm_unmap`, `vm_protect`, `vm_query`. |
| [smp.h](smp.h) | `smp_start`. |
| [spinlock.h](spinlock.h) | `struct spinlock`, `SPINLOCK_INIT`, the lock rank list (`LOCK_RANK_IRQ` 10, `PROC` 20, `VM` 30, `KMALLOC` 35, `PMM` 40, `SCHED` 50, `GIC` 60, `CONSOLE_IN` 70, `CONSOLE_OUT` 250, plus test ranks), and the lock functions. |
| [sysreg.h](sysreg.h) | `read_sysreg`, `write_sysreg`, `isb`, `irq_enable_local`, `irq_disable_local`, `wfi`. |
| [thread.h](thread.h) | `struct context`, `struct thread` (with `proc` for a user thread), `thread_create_proc`, `THREAD_USER_FRAME`, thread states, `SCHED_SLICE_TICKS` (2), `SGI_WAKE`, `SGI_STOP`, the thread and scheduler functions, and `struct waitq` with `waitq_seq/wait/wake_all`. |
| [ticket.h](ticket.h) | The ticket lock core with C11 atomics, shared by the kernel spinlock and the host tests. |
| [timer.h](timer.h) | `TIMER_HZ` (100) and the timer and counter functions. |
| [trap.h](trap.h) | `struct trap_frame` (288 bytes, shared with `vectors.S`), the `EC_*` exception classes (incl. `EC_FPAC`), `trap_entry`, `trap_overflow`. |
| [tty.h](tty.h) | `tty_read`, `tty_write`. |
| [uaccess.h](uaccess.h) | `uaccess_check`, `copy_from_user`, `copy_to_user` against a process's own tables. Part b: the fault hook for absent pages. K9: `uaccess_enter/leave` (the address-space lock around each check and copy). |
| [uthread.h](uthread.h) | K9: `struct uthread` and the thread calls (create, exit, join, terminate, single, return check). |
| [futex.h](futex.h) | K9: `futex_wait`, `futex_wake`. |
| [signal.h](signal.h) | K9: signal actions, masks, sending, delivery, `sigreturn`/`frame_restore`, `signal_exception`. |
| [sigstate.h](sigstate.h) | K9: the stateless signal rules (`sig_pick`, `sig_mask_apply`, `sig_action_check`, `sig_frame_addr`, `sig_uc_to_frame`, `sig_frame_sanitize`, ...). |
| [pipe.h](pipe.h), [pipebuf.h](pipebuf.h) | K9: `pipe_create`; the pipe ring (`pipebuf_*`, spans). |
| [uvm.h](uvm.h) | K8: `struct uvm`, a process's address space as page tables plus a region list (anon, file, reserved, guard); the one place user W^X is checked. Part b: `uvm_map/unmap/protect/fault/query`, `UVM_KERNEL` copies, guard flags and counters. |
| [vfs.h](vfs.h) | The VFS: `struct iobuf` and `io_*`, `struct vnode` and `vnode_ops` (`VOPS_UNLOCKED_IO`), `vfs_mount`, `struct file` and the `vfs_*` calls, `struct fdtable` and `fd_*`, `ramfs_new`, `initfs_unpack`, `vfs_init`. Part b: `vfs_pread`. K9: locked fd tables, `fd_get` returns a reference, `fd_dup2`, `fd_copy`, `fd_install2`, `vfs_file_new`, `vfs_lock_held`. G5: the optional `open`/`close`/`devctl` vnode hooks, `vfs_devctl`, `devfs_add`, `devfs_ino`. |
| [vm.h](vm.h) | Address-space constants (`KERNEL_VBASE`, `DEVICE_VBASE`, `STACK_VBASE`), `phys_to_virt`, `virt_to_phys`, `ioremap`, `vm_init`, `vm_stack_alloc/free`. Part b: the file view window (`vm_view_alloc/free`). |
| [display.h](display.h) | G1-G2: the display API (`display_get`, `display_surface_get`, `display_lock`, `display_flush`, `display_set_mode`, cursor, panic takeover), `struct display_dev`/`display_ops` for drivers, drawing (`display_c2o_mark`, the test pattern, the boot frame), the carve-out, `display_bootarg`; G4: the text console (`struct display_console`, `con_*`, `display_panic_screen`, `struct display_client`, `display_console_start`). |
| [virtio.h](virtio.h) | G2: split virtqueues (`virtq_*`), the transport ops table (`struct virtio_ops`, G-utm P3: MMIO and PCI) and the device core (`virtio_probe/find/begin/queue_setup/ready/add/get_used/kick/abandon`, config access, the panic restart; P4: `struct virtio_msi`, `virtio_interrupt`); `LOCK_RANK_VIRTIO` 45. |
| [virtio_pci.h](virtio_pci.h) | G-utm P3: virtio over PCI (virtio 1.3 4.1): device types, the capability types, common-structure offsets, `virtio_pci_find`, `virtio_pci_notify_at` (pure). |
| [msi.h](msi.h) | G-utm P4: MSI-X table and capability fields, GICv2m frame offsets (observed, CLEANROOM.md), `pci_msix_find/enable`, `v2m_range`, `msi_plan_make` (pure) and the frame API `msi_init/free/take`. |
| [pci.h](pci.h) | G-utm P1-P4: PCI configuration offsets (type 0 and bridges) and the observed bits (CLEANROOM.md), `struct pci_cfg/pci_func/pci_bar/pci_alloc`, the pure core (`pci_scan_bus/enumerate/size_bars/alloc_init/assign/program/cap_next/intx_route`) and the kernel API (bus mastering, shared INTx, MSI-X vectors). |
| [input.h](input.h) | G3: `struct input_event`, types and codes, lock-key LEDs, device kinds, the event ring, `input_register/report/read`; G4: modifiers and `input_key_char` (the US keymap). |
| [devctl.h](devctl.h) | G5: the devctl core's interface (`struct devdisp_env`, `devdisp_call`, `devinput_call`, `devctl_clip/copy/buffer_layout`) and `devices_init`. |
| [fold.h](fold.h) | K10: WTF-8 checks and the frozen fold rule for case-insensitive file systems (`fold_unit`, `fold_name`, `fold_equal`, `FOLD_OUT_MAX`). |
| [clock.h](clock.h) | K10: `clock_monotonic_ns`, `clock_realtime` (ENOENT without an RTC), `clock_file_ns`, `clock_set_wall`, `clock_ticks_to_ns`; K11b: `clock_ns_to_ticks` (rounds up). |
| [timerst.h](timerst.h) | K11b: a timer descriptor's arithmetic (pure, host-tested): pending expiries, taking them, the next one. |
| [chanq.h](chanq.h) | K11b: channel queues: `struct chan_end`, `struct chan_msg`, `chanq_push/pop/close/room`. |
| [chan.h](chan.h) | K11b: the channel calls, `chan_totals`. |
| [waitmany.h](waitmany.h) | K11b: `wait_many`. |
| [timerfd.h](timerfd.h) | K11b: `timerfd_create`, `timerfd_set`. |
| [random.h](random.h) | K10: the random number generator: `random_early`, `random_add`, `random_bytes`, `random_u64`, `random_below`, `random_wait_seeded`, sources `RNG_*`, the jitter estimate and health tests. |
| [chacha20.h](chacha20.h) | K10: `chacha20_block` (RFC 8439). |
| [net.h](net.h) | N0: the network core: packet buffers, checksums, interfaces, routes, input and time, sockets. |
| [net_tcp.h](net_tcp.h) | N2: TCP in the network core. |
| [netk.h](netk.h), [netabi.h](netabi.h) | N1: the core in the kernel (devices, thread, the socket calls); errors, addresses and `c2o.net=` (pure). |
| [virtio_net.h](virtio_net.h) | N1: the virtio network driver's pure part, with the specification's numbers. |
| [cred.h](cred.h) | U1: `struct cred` (user, groups, privileges, login session) and the permission rules (`cred_access`, `cred_remove`, `cred_setattr`, `cred_grant`, ...; decision 033). |
| [blk.h](blk.h) | Disk lane D1: block devices and the virtio-blk protocol: the pure parts (`vblk_proto.c`, `blk_core.c`) and the kernel's block I/O. |
| [bcache.h](bcache.h) | D3: the buffer cache (dirty and pinned blocks, write lists, sync); the device, the lock and the sleeping come from `bc_ops`. |
| [crashdisk.h](crashdisk.h) | D3: the crash disk: a block device in memory that can show what a power cut would leave. |
| [gpt.h](gpt.h) | D2: reading GPT partition tables. |
| [c2fs.h](c2fs.h) | D4: the c2fs reader (pure; the format is in [c2fs-format.md](../../docs/modules/c2fs-format.md)). |
| [c2fs_rw.h](c2fs_rw.h) | D5: the c2fs writer, its journal, the orphan list and the checker, over the buffer cache. |
| [disk_boot.h](disk_boot.h) | D6: `/data` at boot (`c2o.data=`) and the mount call. |
| [p9.h](p9.h) | D7: the 9P2000.L client for the shared folder; message building and checking (pure). |
| [shm.h](shm.h) | K11a: shared-memory objects: a fixed number of zeroed pages, reference counted, mapped through file descriptors. |
| [timercheck.h](timercheck.h) | The boot timer self-test's verdict, pure so the host tests can try it. |
