# Exceptions, interrupts and the timer (K2)

## Exceptions
- `kernel/arch/arm64/vectors.S`: 16 vector entries. Each saves a
  `struct trap_frame` (`kernel/include/trap.h`, 288 bytes: x0-x30, sp_el0,
  elr, spsr, esr, far) on the current stack and calls
  `trap_entry(frame, vector)`; on return everything is restored from the
  frame and `eret` resumes.
- `kernel/core/trap.c`: IRQs from EL1 go to the IRQ layer. Anything else is
  a fault: it prints `C2O EXCEPTION: <kind> from <EL>`, ESR/ELR/FAR/SPSR, the
  decoded class (data abort with read/write and fault status) and all
  registers, then panics. EL0 faults arrive with user space (K5).
- `BRK #0x77` is the self-test hook: the handler flips bits 31:16 of every
  saved register and steps over it; `trap_frame_selftest` checks each
  register came back flipped, proving each is restored from the frame.

## Interrupts
- `kernel/core/irq.c`: one controller (`struct irq_chip`: ack, eoi, enable)
  and a handler table by INTID (0-1019). Handlers may register before the
  controller starts; they are enabled when it does. `irq_handle` acks until
  the controller reports nothing pending (INTID >= 1020).
- `kernel/drivers/gicv3.cpp` (order 10): distributor from DTB reg 0, this
  CPU's redistributor found by MPIDR affinity in DTB reg 1 (128 KiB frames,
  256 KiB with VLPIs), woken through GICR_WAKER. Every interrupt is Group 1
  (IRQ at EL1), middle priority 0xa0, SPIs routed to the boot CPU. CPU
  interface through ICC_* system registers: SRE, PMR 0xff, BPR1 0,
  EOImode 0 (EOI also deactivates), IGRPEN1.
- Interrupt numbers come from the DTB (`fdt_interrupt`: SPI n = 32 + n,
  PPI n = 16 + n).

## Timer
- `kernel/drivers/timer.cpp` (order 20): the EL1 virtual timer (DTB entry 2,
  INTID 27 on QEMU virt) at 100 Hz, driven by CNTV_CVAL. The handler counts
  every period that passed, so `timer_ticks()` tracks real time even when an
  interrupt comes late. It writes the next deadline and an `isb` before the
  EOI: without it, Apple's hypervisor delivered about 1.5 interrupts per tick.
- At boot, `timer_selftest` waits 300 ms by the counter with interrupts on
  and requires 30 ± 1 ticks and at least 5 interrupts (`c2o: timer ok`).

## Console input
- The PL011 driver registers its receive interrupt (DTB, SPI 1 = INTID 33)
  and pushes bytes into a 256-byte ring in `console.c`; `console_trygetc`
  reads it with IRQs masked.

## Driver order
Drivers carry an order: console 0, interrupt controller 10, timer 20
(default 50). `drivers_probe` starts them lowest first.

## Tests
- Host: `fdt_interrupt` against QEMU's DTB (UART 33, timer 27 and 30).
- Boot (`tests/boot/run.sh`): every normal case requires `c2o: timer ok`;
  `fault-report` (brk), `fault-udf`, `fault-abort` (FAR 0x0000ff0000000000)
  must print their reports; `trap-frame` and `uart-irq` (a byte typed into
  QEMU's serial input must arrive by interrupt) must pass and power off.
- Test hooks on the kernel command line: `c2o.test=brk|udf|abort|frame|uart-irq`.
