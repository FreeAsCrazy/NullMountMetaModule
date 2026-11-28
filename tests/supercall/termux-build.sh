#!/bin/sh
set -eu
cd "$(dirname "$0")"

CC=${CC:-cc}
OUT=${OUT:-supercall}

$CC -O2 -Wall -Wextra -s -o "$OUT" helper.c
case "$OUT" in
    /*) out_path=$OUT ;;
    *)  out_path="$(pwd)/$OUT" ;;
esac
echo "built: $out_path"
