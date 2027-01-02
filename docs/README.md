# docs/

The project's written plan and records: what is done, what comes next, which sources may be used, and one page per module or subsystem and per design decision. [TABLEOFCONTENTS.md](TABLEOFCONTENTS.md) is the index; read [state.md](state.md) first when starting a session.

## Files
| File | What |
|---|---|
| [TABLEOFCONTENTS.md](TABLEOFCONTENTS.md) | Index of this folder, grouped, one line per page, plus links to `research/`. |
| [state.md](state.md) | Current status: where C2O stands, what is in progress (and not merged), done and parked work, what is next, open questions, notes on the repository and the tech-debt list. Updated at the end of each milestone. |
| [roadmap.md](roadmap.md) | The phases 0 to 10, the targets (boots to a GUI, image under 700 MB, base system under 200 MB RAM), and the key design choices (delivery from getc2o.com, light base plus Hub packs, personalities, one x86-64 translator, formats as plugins). |
| [CLEANROOM.md](CLEANROOM.md) | Clean-room rules: allowed sources (public specs, Microsoft and Apple public docs, RFCs, Asahi docs for hardware facts only, QEMU docs, our own observations) and what is not allowed (copying Wine, Darling, Linux, FEX and similar, leaked material, patent-pool codecs in the default build, any RAR code). |
| [LESSONS-from-MacxOS.md](LESSONS-from-MacxOS.md) | Traps from the old MacxOS codebase, which is not reused: HVF cache flushes and MMIO rules, GICv3 only under HVF, `-mgeneral-regs-only`, no shared syscall buffers, UTM and tooling notes. |

## Subfolders
- [decisions/](decisions/README.md): one file per design decision.
- [modules/](modules/README.md): one page per module or subsystem, from the boot path to the window server, the network and the Mac and Windows packs.
