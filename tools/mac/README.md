# tools/mac/

Tools for the Mac track (M1). See [docs/modules/mac-darwin.md](../../docs/modules/mac-darwin.md).

## Files
| File | What |
|---|---|
| [mkfixtures.sh](mkfixtures.sh) | Rebuilds `tests/fixtures/mac/*.macho` from their sources. Mac only (Apple's `ld -static`, `lipo`, `codesign`); refuses to finish if a fixture holds a local path. |
| [macho_oracle.py](macho_oracle.py) | Compares the parser (`build/host/test_macho --show`) with `llvm-objdump --macho` on the fixtures and on seeded mutants (`--accepted N`, `--seed S`). |
| [boot.sh](boot.sh) | `sh tools/mac/boot.sh IMG`: the boot cases in `tests/boot/cases.d/mac.sh` with `run_case` taken from `tests/boot/run.sh`. `HVF=1` runs them under Apple's hypervisor; `ONLY=regex` picks cases. `make test-mac-boot` builds the image and runs this. |
| [mutate.py](mutate.py) | Mutation checks (parser, call layer, module). Only in a scratch copy: `python3 tools/mac/mutate.py SCRATCH [ids...]`. |
