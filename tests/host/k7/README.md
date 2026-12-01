# tests/host/k7/

Helpers for the K7 host tests (modules, packs, signatures). Run by
[mk/k7.mk](../../../mk/README.md): `tools/box.sh -f mk/k7.mk test-k7`.

## Files
| File | What |
|---|---|
| [gen_vectors.py](gen_vectors.py) | Writes the expected answers as C headers in `build/k7/`: SHA-512 digests from Python's hashlib (`sha512`); field arithmetic answers from big integers (`field`); Ed25519 cases (`ed25519`): OpenSSL signatures (also re-made by `tools/mkpack.py` and compared) and edge cases (mixed-order and small-order points, non-canonical R, S at or above L); packs (`packs DIR`): good and deliberately broken but validly signed packs, each with the error it must get, two test keys made from fixed strings, and a signed index. |
| [lld_oracle.py](lld_oracle.py) | Builds `mods/sample.c` six ways with clang for aarch64, links each with our loader (`build/k7/modlink`) and with `ld.lld -O0` at the same addresses (a linker script placing each section where ours did), and compares every region byte for byte plus `init`/`exit`. |
| [modlink.c](modlink.c) | Host tool for the oracle: runs `mod_layout` + `mod_link` on an object at given addresses and exports, writes the regions and prints where each section went. |
| [mods/sample.c](mods/sample.c) | The sample module: kernel calls, a jump table, function-pointer tables, strings, `.bss`, a personality and the `c2o_module` descriptor. Never runs on the host. |
| [test_mkpack.py](test_mkpack.py) | `tools/mkpack.py`'s command line: keygen, pubkey, build, show (right key, wrong key, tampered), `--openssl`, sign-index, a readable key refused. |
| [mutate.py](mutate.py) | Mutation checks (66 mutants over the five files): each edits one line, rebuilds and runs the covering tests, restores. Run only on a scratch copy on the box (see its header). |
| [kcheck.py](kcheck.py) | The aarch64 objects built with the kernel's flags may only call `mem*`, `strcmp` and each other. |
