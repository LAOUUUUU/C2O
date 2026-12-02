# tools/mac/

Tools for the Mac track (M1, M2). See [docs/modules/mac-darwin.md](../../docs/modules/mac-darwin.md).

## Files
| File | What |
|---|---|
| [mkfixtures.sh](mkfixtures.sh) | Rebuilds `tests/fixtures/mac/*.macho` from their sources and (M2) records macOS's output for the ordinary programs in `expected/`. Mac only (Apple's `ld -static`, `lipo`, `codesign`, Xcode clang); `mkfixtures.sh m2` does only M2's; refuses to finish if a fixture or output holds a local path. |
| [mkdylinker.py](mkdylinker.py) | M2: turns ld64.lld's PIE into our dyld file (`MH_DYLINKER`, `LC_ID_DYLINKER`, an empty `__PAGEZERO`). |
| [mktbd.py](mktbd.py) | M2: writes `libSystem.tbd` (TAPI v4) from our dylib's exports, for linking without the Apple SDK. |
| [macho_oracle.py](macho_oracle.py) | Compares the parser (`build/host/test_macho --show`) with `llvm-objdump --macho` on the fixtures and on seeded mutants (`--accepted N`, `--seed S`). |
| [boot.sh](boot.sh) | `sh tools/mac/boot.sh build/c2o.img`: only the boot cases in `tests/boot/cases.d/mac.sh` (which `run.sh` also runs), with `run_case` taken from `tests/boot/run.sh`. `HVF=1` runs them under Apple's hypervisor; `ONLY=regex` picks cases. |
| [mutate.py](mutate.py) | Mutation checks (parser, call layer, module; M2: dyld's walker and trie reader, dyld and libSystem on boots). Only in a scratch copy (it refuses a checkout): `python3 tools/mac/mutate.py SCRATCH [ids...]`. |
