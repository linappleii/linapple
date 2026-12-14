#!/bin/sh
# Prints each symbol liblinapple_core.so exports that is not declared C ABI:
# outside the exported name patterns, or not declared by the ABI headers as a
# C99 compiler sees them. Exits non-zero when it prints anything.
set -eu

if [ "$#" -lt 5 ]; then
  echo "usage: $0 NM LIBRARY C_COMPILER INCLUDE_DIR HEADER..." >&2
  exit 2
fi
nm_tool=$1
library=$2
c_compiler=$3
include_dir=$4
shift 4

declared=$(for header in "$@"; do printf '#include "%s"\n' "$header"; done |
  "$c_compiler" -std=c99 -E -P -I"$include_dir" -x c - |
  tr -c 'A-Za-z0-9_' '\n' | sort -u)

exported=$("$nm_tool" -D --defined-only "$library" |
  awk '$2 != "A" { sub(/@.*/, "", $3); print $3 }' | sort -u)

stray=$(for symbol in $exported; do
  case $symbol in
    linapple_* | peripheral_command* | peripheral_query* | \
      peripheral_announce_audio_sources)
      printf '%s\n' "$declared" | grep -qx "$symbol" || echo "$symbol"
      ;;
    *) echo "$symbol" ;;
  esac
done)

if [ -n "$stray" ]; then
  printf '%s\n' "$stray"
  exit 1
fi
