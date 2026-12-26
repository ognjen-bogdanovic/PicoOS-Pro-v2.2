#!/bin/sh
# Real minimp4 malformed/duplicate stss tests with leak and UB instrumentation.
set -eu
cd "$(dirname "$0")/../.."
OUT=build_host/metadata
mkdir -p "$OUT/stss"
python3 tools/media/make_stss_negatives.py tests/media/format18.mp4 "$OUT/stss"
CC=${CC:-gcc}
$CC -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined \
    -Iapps/minimp4 tools/media/mp4_stss_negative_host.c \
    -o "$OUT/mp4_stss_negative_host"
ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 \
UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
    "$OUT/mp4_stss_negative_host" tests/media/format18.mp4 "$OUT/stss"
