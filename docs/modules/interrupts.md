# Exceptions, interrupts and the timer (K2)

## Exceptions
- `kernel/arch/arm64/vectors.S`: 16 vector entries. Each saves a
  `struct trap_frame` (`kernel/include/trap.h`, 288 bytes: x0-x30, sp_el0,
  elr, spsr, esr, far) on the current stack and calls
  `trap_entry(frame, vector)`; on return everything is restored from the
  frame and `eret` resumes. On an entry from EL0 the kernel's PAuth key is
  loaded (and an `ISB`) before `trap_entry`; on a return to EL0 the EL0 key
  goes back in before the `eret` ([hardening.md](hardening.md)).
- `kernel/core/trap.c`: IRQs from EL1 go to the IRQ layer. Anything else is
  a fault: it prints `C2O EXCEPTION: <kind> from <EL>`, ESR/ELR/FAR/SPSR, the
  decoded class (data abort with read/write and fault status) and all
  registers, then panics. EL0 faults arrive with user space (K5). A failed
  pointer authentication (EC 0x1C, or an instruction abort at a
  non-canonical address) and a kernel load from user memory under PAN get
  a one-line explanation.
- Self-tests (only active while `c2o.test=frame` runs, `trap_test_mode`):
  `BRK #0x77` makes the handler flip bits 31:16 of every saved register and
  of sp_el0, invert N Z C V, and step over it; `trap_frame_selftest` checks
  each came back changed, proving each is restored from the frame.
  `irq_frame_selftest` holds known values in the registers while spinning
  through 5 timer interrupts and checks none changed.

## Interrupts
- `kernel/core/irq.c`: one controller (`struct irq_chip`: ack, eoi, enable)
  and a handler table by INTID (0-1019). Handlers may register before the
  controller starts; they are enabled when it does. `irq_handle` acks until
  the controller reports nothing pending (INTID >= 1020), at most 64 per
  entry; an interrupt with no handler is disabled so it can't storm.
  `irq_register(intid, edge, handler, ctx)` fails if the controller can't
  enable that INTID.
- `kernel/drivers/gicv3.cpp` (order 10). Distributor from DTB reg 0: groups
  off, affinity routing on first (GICD_IROUTER only exists with ARE set),
  then every SPI Group 1, disabled, pending/active cleared, priority 0x80,
  routed to the boot CPU; groups on. Handles both a GIC with one security
  state (DS=1, QEMU) and the non-secure view of one with two (DS=0). This
  CPU's redistributor is found by MPIDR affinity in DTB reg 1 (128 KiB
  frames, 256 KiB with VLPIs) and woken through GICR_WAKER; SGIs/PPIs get the
  same setup. Every wait (RWP, WAKER) has a timeout that fails the driver.
  Trigger type (level/edge) comes from the DTB flags into GICD/GICR_ICFGR.
  CPU interface through ICC_* system registers: SRE, PMR 0xff, BPR1 0,
  EOImode 0 (EOI also deactivates), IGRPEN1.
- `kmain` panics if no interrupt controller started before turning
  interrupts on (for example `-machine virt` without `gic-version=3`).
- Interrupt numbers come from the DTB (`fdt_interrupt`: SPI n = 32 + n,
  PPI n = 16 + n).

## Timer
- `kernel/drivers/timer.cpp` (order 20): the EL1 virtual timer (DTB entry 2,
  INTID 27 on QEMU virt) at 100 Hz, driven by CNTV_CVAL. The handler counts
  every period that passed, so `timer_ticks()` tracks real time even when an
  interrupt comes late. It writes the next deadline and an `isb` before the
  EOI: without it, Apple's hypervisor delivered about 1.5 interrupts per tick.
  K11b: the same timer also fires at the first sleeper's deadline between
  ticks (`timer_program`, [smp.md](smp.md)); that is not a tick.
- At boot, `timer_selftest` waits about 300 ms by the counter with
  interrupts on and requires the ticks to match the time that really passed
  (± 1) and at least 5 interrupts (`c2o: timer ok`). The verdict is the pure
  `timer_check` (`include/timercheck.h`, host test `test_timercheck`): on a
  host that stops or slows the VM it looks again after the next interrupt,
  and it gives up after 3 s. Before 2026-12-23 it judged once, and a slow
  start in UTM (33 ticks, 4 interrupts) stopped the boot with a panic.

## Console input
- The PL011 driver registers its receive interrupt (DTB, SPI 1 = INTID 33)
  and pushes bytes into a 256-byte ring in `console.c`; `console_trygetc`
  reads it with IRQs masked.

## Driver order
Drivers carry an order: console 0, interrupt controller 10, timer 20
(default 50). `drivers_probe` starts them lowest first.

## What QEMU can't test
QEMU resets the GIC to friendly values (every SPI already routed to CPU 0,
nothing pending), so leaving out the IROUTER writes or the pending/active
clears still passes under QEMU. Those are checked by review and matter on
real hardware.

## Tests
- Host: `fdt_interrupt` against QEMU's DTB (UART 33, timer 27 and 30).
- Boot (`tests/boot/run.sh`): every normal case requires `c2o: timer ok`;
  `fault-report` (brk), `fault-udf`, `fault-abort` (FAR 0x0000ff0000000000)
  must print their reports; `trap-frame` and `uart-irq` (a byte typed into
  QEMU's serial input must arrive by interrupt) must pass and power off.
- Test hooks on the kernel command line: `c2o.test=brk|udf|abort|frame|uart-irq`.

## Per CPU (K4)
- The GIC driver's `cpu_init` (redistributor found by affinity, woken,
  SGIs/PPIs set up, ICC registers) runs on every CPU; `struct cpu` keeps
  each CPU's redistributor. `irq_cpu_init` on a starting CPU also enables
  every SGI/PPI handler registered so far there. `enable` accepts SGIs now
  (their trigger bits are read-only). `send_sgi` writes ICC_SGI1R_EL1 after
  a `dsb ish` (`gic_sgi.h` builds the value, host-tested).
- SGI 1 = wake (look at the run queue), SGI 2 = stop (panic elsewhere).
- Every CPU runs its own virtual timer at 100 Hz (`timer_cpu_init`); the
  deadline and interrupt count are per CPU, `timer_ticks()` is counted by
  CPU 0. The tick calls `sched_tick`; the IRQ path ends in
  `sched_irq_exit`, which may switch threads.
- See [smp.md](smp.md).
