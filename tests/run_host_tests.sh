#!/usr/bin/env bash
# Host-only tests: firmware CRC vs zlib, and the Python frame/header parser.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT

cc -std=c11 -Wall -Wextra -Werror -o "$tmp/test_crc32" "$here/test_crc32.c" "$here/../firmware/crc32.c"
got="$("$tmp/test_crc32")"
want="$(python3 -c 'import zlib; print("%08X" % zlib.crc32(bytes((i*7+3)&0xFF for i in range(0x200))))')"
[ "$got" = "$want" ] || { echo "crc32 mismatch: firmware $got, zlib $want"; exit 1; }
echo "crc32: ok ($got)"

python3 -m unittest discover -s "$here" -p 'test_*.py' -v
