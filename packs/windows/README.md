# packs/windows/

The Windows Support pack: an NT personality kernel module plus our own
ntdll and Win32 DLLs, built in milestones W0-W9
([plan](../../research/windows-track/RESEARCH.md)). W0 (the PE parser) and
W1 (console programs through our ntdll, [docs/modules/nt.md](../../docs/modules/nt.md))
exist so far. `make win-w1` builds the pack, `build/win/windows-support.c2pack`.

## Folders
| Folder | What |
|---|---|
| [common/](common/README.md) | Code both halves of the pack compile: the PE32+ parser, the PEB/TEB layout, the private call table. |
| [nt/](nt/README.md) | The kernel module: the `pe` binary format and the `nt` personality (W1). |
| [ntdll/](ntdll/README.md) | Our `ntdll.dll`: the system-call stubs and the loader `C2oLdrStart` (W1). |
