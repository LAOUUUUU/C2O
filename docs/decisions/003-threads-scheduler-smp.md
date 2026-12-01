# 003: Threads, scheduler and SMP

**Date:** 2026-12-01 · **Status:** accepted (K4)

## Decision
- **One run queue, one lock**, round robin, 20 ms slices from the 100 Hz
  timer, preemption at the end of an IRQ. Threads may be pinned to a CPU.
- **The scheduler lock is held across the context switch** and released by
  the thread switched to. That one rule closes the SMP races of a shared
  queue: a thread can't run on two CPUs, and a dead thread's stack is free
  once its joiner holds the lock.
- **Ticket spinlocks** that always mask IRQ and FIQ (no lock is ever taken
  with interrupts on, so an interrupt handler can't deadlock on a lock its
  own CPU holds), with **lock ranks checked on every acquire** (lesson from
  MacxOS: they caught ordering bugs early).
- **Every kernel stack is a 32 KiB slot**: 16 KiB guard, 16 KiB stack. The
  kernel-mode vectors test bit 14 of where the trap frame would go, in x18
  (reserved with `-ffixed-x18`; AAPCS64 makes it the platform register),
  and move to a per-CPU exception stack before pushing anything into a
  guard.
- **`struct cpu` at the top of each CPU's exception stack**, found through
  `TPIDR_EL1`: per-CPU data and the overflow stack in one register.
- **Thread structs at the top of their own stack**: no heap needed yet.
- **Secondary CPUs via PSCI CPU_ON**, entering through the boot tables'
  identity map; device interrupts (SPIs) stay on CPU 0.

## Why
The simplest design that is correct on real SMP hardware (Apple's
hypervisor runs the vCPUs on real cores) and that K5 (user processes) can
build on. A single queue is enough at 4-8 CPUs; the queue code is separate
(`runq.c`) so per-CPU queues can replace it without touching the switch
logic.

## Alternatives not taken
- Kernel threads on SP_EL0 (EL1t), so every exception lands on SP_EL1:
  user space needs SP_EL0 for its own stack, and switching threads from an
  interrupt would mean copying frames between stacks.
- Freeing a register at vector entry with arithmetic tricks and parking
  values in EL0's thread registers: the first version did that, and review
  found it shaped like Linux's arm64 entry code. Under our clean-room rules
  it was replaced by the x18 design above, which follows from AAPCS64 and
  the Arm ARM alone. Cost: kernel code can't use x18, and x18 isn't
  preserved across exceptions taken in the kernel (EL0's x18 is, which
  matters for Windows programs, where x18 points at the thread block).

## Limits
- 8 CPUs (`MAX_CPUS`, the linker script's exception slots); 1024 thread
  stacks; 16 KiB per stack.
- The timer ticks 100 times a second on idle CPUs too (no tickless idle).
- A thread that is never joined keeps its stack.
- Sleep resolution is one tick (10 ms).
- RAM above 112 TiB physical isn't mapped (the stack area is there).
