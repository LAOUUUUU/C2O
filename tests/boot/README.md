# tests/boot/

Boot tests: start `build/c2o.img` in QEMU (emulated, `-nographic`, serial on stdio) and check what it prints.

## Files
| File | What |
|---|---|
| [run.sh](run.sh) | `tests/boot/run.sh build/c2o.img`. Each case (`run_case name machine smp lines...`) must print every expected line, power itself off before the timeout (20 s; 6 s for cases that expect a fault), and not print `PANIC` or `EXCEPTION` unless a fault is expected. Failing cases print their whole log. The cases below pass test names to the kernel through `-append c2o.test=...`. |

Cases: `el1`, `el2-drop`, `one-cpu`, `el2-max` (boot paths, CPU counts, EL2 with a `-cpu max`); `fault-report`, `fault-udf`, `fault-abort`, `fault-null` (deliberate faults are reported); `wx-text`, `wx-rodata`, `wx-data`, `stack-guard` (W^X and guard page faults); `trap-frame` (every register survives an exception); `threads`, `threads-1cpu`, `threads-el2`, `preempt`, `preempt-1cpu`, `smp-lock` (scheduler and locks across CPUs); `lock-order`, `stack-overflow` (panics that must name the right things); `uart-irq` (a typed byte arrives through the GIC); `small-ram` (8 MiB) and `big-ram` (4 GiB); `user-hello`, `user-syscalls`, `user-gate`, `user-fault`, `user-badptr`, `user-fp`, `user-fp-1cpu`, `user-two`, `user-pers`, `user-repeat`, `user-preempt-1cpu`, `user-regs-1cpu`, `user-limit`, `user-all-el2`, `user-all-max` (user processes, K5; a line `c2o: user: ... FAIL` from a program fails the case). `ONLY=regex` runs just the matching cases. Hardware behaviour under Apple's hypervisor is checked by hand with `tools/run-mac.sh --hvf`.
