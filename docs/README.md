# docs/

The project's written plan and records: what is done, what comes next, which sources may be used, and one page per kernel module and per design decision. [TABLEOFCONTENTS.md](TABLEOFCONTENTS.md) is the index; read [state.md](state.md) first when starting a session.

## Files
| File | What |
|---|---|
| [TABLEOFCONTENTS.md](TABLEOFCONTENTS.md) | Index of this folder, one line per page, plus a link to `research/`. |
| [state.md](state.md) | Current status: what is done (K1 to K6 with test counts), what is in progress, what is next (K7), open questions (no licence file yet), the repo notes and a tech-debt list. Updated at the end of each milestone. |
| [roadmap.md](roadmap.md) | The phases 0 to 10, the targets (boots to a GUI, image under 700 MB, base system under 200 MB RAM), and the key design choices (delivery from getc2o.com, light base plus Hub packs, personalities, one x86-64 translator, formats as plugins). |
| [CLEANROOM.md](CLEANROOM.md) | Clean-room rules: allowed sources (public specs, Microsoft and Apple public docs, RFCs, Asahi docs for hardware facts only, QEMU docs, our own observations) and what is not allowed (copying Wine, Darling, Linux, FEX and similar, leaked material, patent-pool codecs in the default build, any RAR code). |
| [LESSONS-from-MacxOS.md](LESSONS-from-MacxOS.md) | Traps from the old MacxOS codebase, which is not reused: HVF cache flushes and MMIO rules, GICv3 only under HVF, `-mgeneral-regs-only`, no shared syscall buffers, UTM and tooling notes. |

## Subfolders
- [decisions/](decisions/README.md): one file per design decision.
- [modules/](modules/README.md): one page per kernel module (boot, interrupts, memory, smp, processes, files, modules and packs).
