#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
make -s irukac runtime.o
exec python3 bench/measure.py "$@"
