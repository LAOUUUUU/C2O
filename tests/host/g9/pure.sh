#!/bin/sh
# pure.sh NM OBJDUMP OBJECT: whether the object reaches nothing outside it: no
# undefined symbol but memset and memcpy, and no instruction that calls the
# kernel. The names of the system calls aren't enough: they are inline.
nm="$1"; dump="$2"; obj="$3"
syms=$("$nm" -u "$obj") || exit 1
code=$("$dump" -d --no-show-raw-insn "$obj") || exit 1
[ -n "$code" ] || { echo "winserver: $obj has no code"; exit 1; }
bad=$(echo "$syms" | awk 'NF {print $NF}' | sort -u | grep -v -x -E 'memset|memcpy')
[ -z "$bad" ] || { echo "winserver: outside symbols: $bad"; exit 1; }
bad=$(echo "$code" | grep -E '[[:space:]](svc|hvc|smc)[[:space:]]')
[ -z "$bad" ] || { echo "winserver: system calls in the pure parts:"; echo "$bad"; exit 1; }
