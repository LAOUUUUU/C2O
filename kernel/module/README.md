# kernel/module/

Loadable modules and signed support packs (K7), linked into the kernel. The
signature, pack and loader code (`c2sig.c`, `c2pack.c`, `modload.c`) is pure:
no allocation, every read bounds-checked, host-tested and fuzzed. The rest is
the kernel side: loaded modules, exports, installed packs and keys. See
[docs/modules/modules-packs.md](../../docs/modules/modules-packs.md) and
[decision 006](../../docs/decisions/006-modules-and-packs.md).

## Files
| File | What |
|---|---|
| [c2sig.c](c2sig.c) | C2O signature blocks (`c2sig.h`): the 80-byte block (magic `C2OSIG\0\1`, key id, Ed25519 signature), key ids (`SHA-512("C2O-KEYID-1\0" \|\| key)`, first 8 bytes), the domain strings for packs and indexes, `c2sig_check` against a keyring. |
| [c2pack.c](c2pack.c) | `.c2pack` format 1 (`c2pack.h`): `c2pack_open` checks the header, then the signature, then the manifest (name, version, files, dependencies, path rules and collisions, layout); `c2pack_file`, `c2pack_dep`; `c2pack_check_file` and `c2pack_check_payload` check SHA-512s and zero padding, and only then is a file's data handed out. |
| [kmodule.c](kmodule.c) | Loaded modules (`kmodule.h`): links an object into its own pages of the module window (written in place, mapped RW), remaps text R-X and rodata R, cleans to the PoU and invalidates every I-cache, then runs `init` with the registries' owner set to it; unload closes its entries (`C2O_EBUSY` if in use), runs `exit`, drops leftovers, frees the pages. One sleeping lock. |
| [exports.c](exports.c) | The kernel export table (module API 1): functions only, since modules run more than 4 GiB from kernel data and reach the kernel through veneers. Includes `syscall_native_dispatch` for personalities that reuse the native numbering. |
| [pack.c](pack.c) | Installed packs (`pack.h`): `pack_install` (read whole, up to 4 MiB; check with the keyring; anti-rollback against the highest serial seen this boot; dependencies; files under `/packs/<name>/`; the module loaded with the pack's name and API), `pack_remove` (refused while its module is in use or another pack needs it; removes the tree without recursion), `pack_list`. Disk lane D6: `pack_boot` (the store and serials under `/data/packs`, packs installed again at boot). |
| [keyring.c](keyring.c) | The keys the kernel trusts: release keys (none yet) plus the build's key from the generated `build/gen/keyring.inc`. |
| [modload.c](modload.c) | The module loader (`module.h`) for AArch64 ELF64 relocatable objects: `mod_layout` (three regions, veneer slots), `mod_link` (copy, imports from the export table only, 28 AAELF64 relocations with range checks, veneers for far calls, the `c2o_module` descriptor), `mod_section_place`. |
