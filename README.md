# C2O

An operating system written from scratch in C (core) and C++ (drivers), for
ARM64 and Apple Silicon Macs first. C2O's goal is to accept everything:
Windows `.exe` and `.msi`, Mac `.app`, Linux programs, and every common file
format, all through our own code.

The base system stays light: nothing foreign is built in. The **Hub** app
installs signed support packs (Windows, Mac and Linux support, the x86-64
translator, drivers, file formats) only when you need them.

Website: [getc2o.com](https://getc2o.com) (not live yet).

## Status
Planning. No kernel code yet. The plan is in [docs/roadmap.md](docs/roadmap.md);
the research behind it is in [research/](research/).

## Layout
| Folder | What's in it |
|---|---|
| `docs/` | roadmap, state, clean-room rules, decisions, module pages |
| `research/` | research briefs with their sources |
| `brand/` | logo and brand files |

## Rules
Everything is our own code, written from public specs. See
[docs/CLEANROOM.md](docs/CLEANROOM.md).
