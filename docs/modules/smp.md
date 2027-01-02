# Threads, scheduler and SMP (K4)

## Kernel threads (`kernel/core/sched.c`, `kernel/include/thread.h`)
- `thread_create(name, fn, arg, cpu)` starts `fn(arg)` on any CPU
  (`THREAD_ANY_CPU`) or pinned to one online CPU; `thread_exit(code)`,
  `thread_join(t, &code)` (waits, takes the code, frees the stack; one
  joiner per thread), `thread_yield()`, `thread_sleep_ms(ms)`,
  `thread_current()`. A thread that is never joined keeps its stack.
- Every thread owns a **stack slot** (32 KiB of virtual space at
  `STACK_VBASE` = `0xffff700000000000`): a 16 KiB unmapped guard under a
  16 KiB stack (`vm_stack_alloc`/`vm_stack_free` in `vm.c`), with its
  `struct thread` at the top of the stack. No kernel heap is needed.
- States: ready (queued), running, sleeping, blocked (joining), dead.
- The boot path becomes the thread `boot`, pinned to CPU 0, on the boot
  stack. Each CPU has an idle thread (`idleN`).

## Scheduler
- Round robin over **one run queue** (`runq.c`, FIFO, a node may be pinned)
  and one sleep queue sorted by deadline, all under one lock
  (`sched_lock`). Fine for a handful of CPUs; per-CPU queues can come later.
- **Preemption:** every CPU's 100 Hz timer calls `sched_tick`: due sleepers
  are woken, and when a thread has used its slice (2 ticks, 20 ms) and
  another can run here, `need_resched` is set. At the end of the IRQ
  (`trap.c` → `sched_irq_exit`) the CPU switches threads from inside the
  interrupt; the interrupted thread's trap frame stays on its own stack
  until it runs again.
- **Deadlines between ticks (K11b):** a sleeper doesn't wait for a tick.
  One CPU at a time owns the sleep queue's first deadline (`struct
  wakearm`, `runq.c`, checked against a model on the host): whoever adds an
  earlier one arms its own timer for it (`timer_program` takes the earlier
  of that and the next tick), and the owner looks at the new first deadline
  each time it fires. So one deadline costs one interrupt, not one per CPU;
  a deadline that was taken over or removed costs one for nothing. Only
  real ticks use up a thread's slice. A 1 ms sleep takes about 1.3 ms
  (before: up to 10 ms more). The boot test is `c2o.test=deadlines`.
- **The urgent class (K11b):** two run queues. An urgent thread runs before
  normal ones; waking it kicks an idle CPU, else makes a CPU that runs a
  normal thread switch (`preempt_for`; of several urgent threads woken at once, as many as there
  are idle CPUs go there). A normal thread that becomes ready makes a CPU
  look whose urgent thread has had its share. On each CPU urgent threads go first
  for at most half of each 16 ms window while normal ones wait there
  (`struct urgent_budget`; `budget_at` arms the timer for the moment that
  share ends, or comes back). With a hog on every CPU, an urgent thread
  woke 1-3 us late (median) on the M3 under HVF, a normal one 2-18 ms; with
  an urgent hog on every CPU, normal threads kept 44-50% (38-41% emulated).
  `thread_set_class`, call 71 `thread_class`; boot test `c2o.test=urgent`.
  No priority inheritance.
- **Context switch** (`switch.S` `cpu_switch`): saves x19-x30 and sp,
  loads the next thread's. It always runs with IRQs masked and the
  scheduler lock held; the thread switched *to* releases the lock (a new
  thread does so in `thread_start`). So no other CPU can pick up a thread
  until the CPU leaving it is off its stack, and a joiner can free a dead
  thread's stack as soon as it gets the lock.
- **Idle:** check the queue under the lock, mark the CPU idle, release the
  lock with IRQs still masked, then `wfi`: a pending interrupt ends WFI even
  while masked, so a wake-up between the check and the WFI isn't lost.
- **Wake-ups:** making a thread ready sends `SGI_WAKE` (INTID 1) to one idle
  CPU that may run it (its pinned CPU, or any other idle one).

## Spinlocks (`spinlock.c`, `ticket.h`, `lockrank.c`)
- Ticket locks: FIFO, 16-bit counters, C11 atomics (acquire on the owner
  load, release on unlock). `spin_lock_irqsave` masks IRQ and FIQ and
  returns DAIF for `spin_unlock_irqrestore`. Spinning more than 10 s panics
  with the holder's CPU.
- **Lock ranks** (`spinlock.h` has the full list): IRQ table 10 < VM 30 <
  PMM 40 < sched 50 < GIC 60 < console input 70 < console output 250. A CPU may only take a
  lock ranked above every lock it holds; anything else (including taking a
  held lock again) panics naming both locks. Each CPU records what it holds
  in its `struct cpu`.
- Now locked: the page allocator (`pmm.c`, kernel build only), `ioremap`
  and the kernel page tables, the console input ring, `kprintf` (one call's
  output stays together), the IRQ handler table and GIC read-modify-writes.

## Per-CPU data (`percpu.h`)
- `struct cpu` (current/idle thread, held locks, timer deadline, GIC
  redistributor, counters) sits at the top of the CPU's **exception stack
  slot** in `.stacks` (linker script: boot stack slot, then 8 exception
  slots). `TPIDR_EL1` points at it, so `this_cpu()` is one `mrs`. CPU 0's is
  set in `start.S` before any C code runs.

## Starting the other CPUs (`smp.c`, `start.S` `secondary_entry`)
- CPUs come from `/cpus` in the device tree (`fdt_cpu_ids`: `device_type =
  "cpu"`, enabled, `reg` = MPIDR affinity). Up to `MAX_CPUS` (8); more are
  reported and left off.
- For each: an idle thread and its stack, then a `struct smp_boot` (TTBR1,
  TCR with EPD0 clear, MAIR, stack top, `struct cpu`) cleaned to the point
  of coherency, because the new CPU reads it with its MMU and caches off.
  `PSCI CPU_ON` (0xC4000003) starts it at `secondary_entry` with x0 = the
  struct's physical address. It drops from EL2 if needed (shared
  `drop_to_el1`), turns the MMU on with TTBR0 = the boot tables' identity
  map, jumps high, turns TTBR0 walks off, sets `TPIDR_EL1`, runs
  `cpu_harden` (PAN, the same kernel PAuth key as every other CPU, so
  threads can move), then `secondary_main`: its GIC redistributor and CPU interface
  (`irq_cpu_init`, which also enables every SGI/PPI handler registered so
  far on this CPU), its own virtual timer, `online`, idle loop. The boot CPU
  waits up to 1 s for each.
- SPIs (devices) stay routed to the boot CPU.
- A panic sends `SGI_STOP` to the other CPUs and keeps the console.

## Exception stacks and stack overflow
- Every kernel stack (boot, exception, thread) is the upper half of a
  32 KiB-aligned slot whose lower half is an unmapped guard, so an address
  is in a guard exactly when its **bit 14** is clear.
- Kernel C and C++ code is built with `-ffixed-x18` (x18 is the AAPCS64
  platform register), so x18 is free at every exception taken from the
  kernel. The four EL1h vector entries compute `sp - 288` (where the trap
  frame would go) in x18 and test bit 14. If the frame would land in a
  guard, they park the old sp in SP_EL0 (this path never returns), move to
  this CPU's exception stack (which ends at `TPIDR_EL1`) and call
  `trap_overflow`, which prints `C2O EXCEPTION: kernel stack overflow on cpu
  N in thread 'name' (sp ..., stack ...)` and the usual report. Entries from
  EL0 (whose x18 belongs to the program) and the unused EL1t ones push the
  frame directly.
- No kernel function may have a frame over 4 KiB (`-Wframe-larger-than`),
  and VLAs are refused, so no single frame can step over a 16 KiB guard.

## TLB maintenance
- Freeing a thread stack unmaps it, then `tlbi vaae1is` per page and
  `dsb ish`, so no CPU keeps a translation before the pages are reused.
  New mappings need only `dsb ishst` (invalid entries aren't cached).
- Each secondary empties its own TLB (`tlbi vmalle1`) before turning the
  MMU on and after turning TTBR0 off.

## Tests
- Host: `test_sync` (ticket lock with 4 pthreads × 200,000 increments,
  FIFO order, 16-bit wrap; lock ranks incl. recursion, out-of-order release,
  depth; ICC_SGI1R_EL1 values), `test_runq` (FIFO, pins, removal, sleep
  queue order), `test_pgtable` (`pt_unmap`), `test_fdt` (`fdt_cpu_ids`).
- Boot (`c2o.test=`): `threads` (4 and 1 CPUs, and from EL2: one thread
  pinned per CPU must stay there, 8 roaming threads, a 50 ms sleep, wake
  IPIs seen, every stack page back), `preempt` (3 threads that never yield
  share one CPU: ≥ 10 switches in 300 ms; on 1 CPU the sleeping boot thread
  also needs preemption to come back; threads holding known values in
  every register through preemptions and CPU moves, and in x19-x28 through
  50 yields, must get them all back), `smp-lock` (all CPUs: 20,000 locked
  increments each, plus page allocations), `lock-order` (must panic naming
  both locks), `stack-overflow` (a recursing thread must be reported from
  the exception stack, at the first frame into the guard). Every normal case checks `c2o: smp: N cpus online`.
- Mutation checks (scratch copy on the box): 17 mutants, all caught:
  ticket take, equal ranks allowed, rank release, pins ignored, sleep order,
  no wake IPI, slices never end, no preemption at IRQ exit, join not
  waiting, wrong guard bit, secondaries without PPIs/SGIs, stack pages
  leaked, spinlock not waiting, SGIs refused, allocator unlocked, unmap
  short by a page, cpu_switch losing x21/x22. The last two of those needed
  stronger tests first (first-frame check, the yield register test).
- Checked under Apple's hypervisor on an M3: 4 and 8 CPUs, EL1 and EL2,
  512 MiB and 4 GiB, threads/preempt/smp-lock/lock-order/stack-overflow.
