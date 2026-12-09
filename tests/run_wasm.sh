#!/bin/sh
# Same oracle as run_tests.sh, through the wasm backend and node.
set -eu
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
for src in tests/*.wend; do
    ./wendc --wasm "$src" -o "$tmp/test.wasm"
    node wasm/run.js "$tmp/test.wasm" > "$tmp/out"
    diff -u "${src%.wend}.expected" "$tmp/out"
    echo "PASS $src"
done
