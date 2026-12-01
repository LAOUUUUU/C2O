# kernel/module/

Loadable modules and signed support packs (K7). Pure code: no allocation,
every read bounds-checked, host-tested and fuzzed. Not linked into the
kernel image until K7 part 2. See
[docs/modules/modules-packs.md](../../docs/modules/modules-packs.md) and
[decision 006](../../docs/decisions/006-modules-and-packs.md).

## Files
| File | What |
|---|---|
| [c2sig.c](c2sig.c) | C2O signature blocks (`c2sig.h`): the 80-byte block (magic `C2OSIG\0\1`, key id, Ed25519 signature), key ids (`SHA-512("C2O-KEYID-1\0" \|\| key)`, first 8 bytes), the domain strings for packs and indexes, `c2sig_check` against a keyring. |
| [c2pack.c](c2pack.c) | `.c2pack` format 1 (`c2pack.h`): `c2pack_open` checks the header, then the signature, then the manifest (name, version, files, dependencies, path rules and collisions, layout); `c2pack_file`, `c2pack_dep`; `c2pack_check_file` and `c2pack_check_payload` check SHA-512s and zero padding, and only then is a file's data handed out. |
| [modload.c](modload.c) | The module loader (`module.h`) for AArch64 ELF64 relocatable objects: `mod_layout` (three regions, veneer slots), `mod_link` (copy, imports from the export table only, 28 AAELF64 relocations with range checks, veneers for far calls, the `c2o_module` descriptor), `mod_section_place`. |
