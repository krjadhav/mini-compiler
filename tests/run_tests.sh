#!/bin/sh
set -eu
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
for src in tests/*.iruka; do
    ./irukac "$src" -o "$tmp/test.s"
    cc "$tmp/test.s" runtime.o -o "$tmp/test"
    "$tmp/test" > "$tmp/out"
    diff -u "${src%.iruka}.expected" "$tmp/out"
    echo "PASS $src"
done
