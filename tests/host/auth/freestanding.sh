#!/bin/sh
# Usage: freestanding.sh NM LIBRARY
# Fails when the library needs anything but memset and memcpy from outside,
# and also when NM can't say: it has to run without an error and has to list
# memcpy, which the library does use.
syms=$("$1" -u "$2") || { echo "auth: $1 failed on $2"; exit 1; }
names=$(printf '%s\n' "$syms" | awk 'NF { print $NF }' | sort -u)
printf '%s\n' "$names" | grep -q -x memcpy || { echo "auth: $1 doesn't list memcpy"; exit 1; }
bad=$(printf '%s\n' "$names" | grep -v -x -E 'memset|memcpy')
[ -z "$bad" ] || { echo "auth: outside symbols:" $bad; exit 1; }
