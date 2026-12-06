#!/bin/bash
set -eu
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
export PATH="$ROOT/tools/clang20/bin:$PATH"
cd "$ROOT/simpsons/out/build/linux-amd64-relwithdebinfo"
ninja -j"$(nproc)" -k 0
