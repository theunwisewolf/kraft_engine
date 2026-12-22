#!/bin/bash
# build.sh
# Builds linux_platform_check into KRAFT_CHECK_OUT, or $HOME/kraft-linux-check when that is not set, and runs it.
set -euo pipefail
cd "$(dirname "$0")"

KRAFT="$(cd ../../kraft && pwd)"
OUT="${KRAFT_CHECK_OUT:-$HOME/kraft-linux-check}"
mkdir -p "$OUT"

# The functions' names are kept in the program, for the stack the crash report prints.
clang++ -std=c++20 -O0 -g -w -rdynamic -I"$KRAFT/src" -I"$KRAFT/vendor" -DKRAFT_STATIC -DKRAFT_MEMORY_DEBUG=0 linux_platform_check.cpp -pthread -o "$OUT/linux_platform_check"
"$OUT/linux_platform_check"
