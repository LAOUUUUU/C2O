#!/bin/sh
# Build the M1 Mach-O fixtures (tests/fixtures/mac/*.macho) from their
# sources in tests/fixtures/mac/src. Needs a Mac with the Command Line
# Tools (Apple's ld is the only linker that writes static LC_UNIXTHREAD
# files; ld64.lld ignores -static). The outputs are committed, so the
# box and Linux builds never run this. Our own sources only: nothing from
# Apple is linked into the static files; lcmain only refers to libSystem
# by name (it is never run on C2O in M1).
set -eu
cd "$(dirname "$0")/../.."
SRC=tests/fixtures/mac/src
OUT=tests/fixtures/mac
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT

static() {  # arch, source, output
  clang -arch "$1" -c -I"$SRC" "$SRC/$2" -o "$T/$3.o"
  ld -static -e _start -arch "$1" -o "$OUT/$3.macho" "$T/$3.o"
}
static arm64 hello.S hello
static arm64 errors.S errors
static arm64 unknown.S unknown
static arm64 gate.S gate
static arm64 fault.S fault
static x86_64 intel.S intel
static arm64e hello.S hello-arm64e

# An ad-hoc code signature (LC_CODE_SIGNATURE in __LINKEDIT): accepted,
# only bounds-checked by the kernel.
cp "$OUT/hello.macho" "$T/hello-signed"
codesign -s - -f "$T/hello-signed" 2>/dev/null
cp "$T/hello-signed" "$OUT/hello-signed.macho"

# Fat files: 32-bit and 64-bit tables; one with no arm64 slice to run.
lipo -create "$OUT/intel.macho" "$OUT/hello.macho" -output "$OUT/hello-fat.macho"
lipo -create -fat64 "$OUT/intel.macho" "$OUT/hello.macho" -output "$OUT/hello-fat64.macho"
lipo -create "$OUT/intel.macho" "$OUT/hello-arm64e.macho" -output "$OUT/intel-arm64e-fat.macho"

# An ordinary dynamic program (LC_MAIN): refused in M1. -S: no debug map
# (it would hold this machine's temporary paths).
clang -arch arm64 -O1 -mmacosx-version-min=14.0 -Wl,-S "$SRC/lcmain.c" -o "$OUT/lcmain.macho"

# Nothing in a committed file may name this machine.
if grep -l "/Users/\|/private/\|/var/folders" "$OUT"/*.macho; then
  echo "a fixture holds a local path"; exit 1
fi
ls -l "$OUT"/*.macho
