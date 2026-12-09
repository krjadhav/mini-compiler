#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
make -s wendc runtime.o
exec python3 bench/measure.py "$@"
