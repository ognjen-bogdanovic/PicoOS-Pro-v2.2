#!/bin/sh
# Reproduce compact-stts metadata equivalence, one-hour memory and lookup tests.
set -eu
cd "$(dirname "$0")/../.."
OUT=build_host/metadata
mkdir -p "$OUT"
CC=${CC:-gcc}
$CC -O2 -Iapps/minimp4 tools/media/mp4_metadata_dump.c -o "$OUT/mp4_metadata_dump"
$CC -O2 -Iapps/minimp4 tools/media/make_metadata_hour.c -o "$OUT/make_metadata_hour"
$CC -O2 -Iapps/minimp4 tools/media/mp4_metadata_memory_host.c -o "$OUT/mp4_metadata_memory_host"

"$OUT/mp4_metadata_dump" tests/media/format18.mp4 > "$OUT/format18-metadata.txt"
python3 - <<'PY'
import hashlib
from pathlib import Path
p = Path('build_host/metadata/format18-metadata.txt')
data = p.read_bytes()
got = hashlib.sha256(data).hexdigest()
expected = 'c42bcb8b80098b09200a7ba751d71a032cddafc1277f1a4701fa2f562048eb45'
if got != expected:
    raise SystemExit('metadata mismatch: ' + got)
lines = data.count(b'\n')
if lines != 1103:
    raise SystemExit('unexpected metadata line count: %d' % lines)
print('format18 metadata: 1100 sample records, SHA-256', got)
PY

"$OUT/make_metadata_hour" "$OUT/one-hour-metadata.mp4"
"$OUT/mp4_metadata_memory_host" "$OUT/one-hour-metadata.mp4"
