#!/bin/sh
# Build the Mach-O fixtures (tests/fixtures/mac/*.macho) from their
# sources in tests/fixtures/mac/src: M1's static files and M2's ordinary
# programs (`sh tools/mac/mkfixtures.sh m2` rebuilds only M2's). Needs a Mac with the Command Line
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

if [ "${1:-all}" != m2 ]; then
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
fi

# ---- M2: ordinary programs (LC_MAIN, /usr/lib/dyld, libSystem) built by
# Xcode clang, run here on macOS once: their stdout and exit status are the
# oracle (tests/fixtures/mac/expected/) the boot cases compare C2O with.
# Run with a fixed environment (env -i), so nothing of this Mac's leaks in.
M2=$SRC/m2
OLDPWD_ABS=$(pwd)
EXP=$(pwd)/$OUT/expected
mkdir -p "$EXP"
m2() {  # name [extra clang flags]
  name=$1; shift
  clang -arch arm64 -O1 -mmacosx-version-min=13.0 -Wl,-S "$@" "$M2/$name.c" -o "$OUT/m2-$name.macho"
}
oracle() {  # name, then the program's arguments (after env NAME=VALUE ones)
  name=$1; shift
  ( cd "$T" && cp "$OLDPWD_ABS/$OUT/m2-$name.macho" "./m2-$name" && set +e && env -i "$@" > "$EXP/m2-$name.out"; echo $? > "$EXP/m2-$name.status" )
}
for p in hello printf malloc file tables raw args badptr; do m2 $p; done
m2 missfn
m2 missdata
m2 weak
m2 needlib -lz
clang -arch arm64 -O1 -mmacosx-version-min=11.0 -Wl,-S "$M2/hello.c" -o "$OUT/m2-old.macho"   # opcode tables
oracle hello ./m2-hello
oracle printf ./m2-printf
oracle malloc ./m2-malloc
oracle file ./m2-file
oracle tables ./m2-tables
oracle raw ./m2-raw
oracle badptr ./m2-badptr
oracle args M2_A=one M2_B=two-words OTHER=x ./m2-args x yz

# Nothing in a committed file may name this machine.
if grep -l "/Users/\|/private/\|/var/folders" "$OUT"/*.macho; then
  echo "a fixture holds a local path"; exit 1
fi
if grep -l "/Users/\|/private/\|/var/folders" "$EXP"/*; then
  echo "an expected output holds a local path"; exit 1
fi
ls -l "$OUT"/*.macho
