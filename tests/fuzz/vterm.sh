#!/usr/bin/env bash
# The distribution's libvterm built with AddressSanitizer, in build-fuzz/vterm/: tests/fuzz.sh runs FuzzTerminal with
# it when it is there. With the installed one, a write outside its memory shows only by chance, later and elsewhere.
#   tests/fuzz/vterm.sh          needs: clang, perl, dpkg-dev and the source packages (deb-src) in the apt sources
set -euo pipefail
out=$(cd "$(dirname "$0")/../.." && pwd)/build-fuzz/vterm
rm -rf "$out"
mkdir -p "$out/source"
cd "$out/source"
apt-get source libvterm > "$out/source.log" 2>&1 || { cat "$out/source.log" >&2; exit 1; }
cd libvterm-*/
for table in src/encoding/*.tbl; do
    [ -f "$table" ] || continue
    [ -f "${table%.tbl}.inc" ] || perl -CSD tbl2inc_c.pl "$table" > "${table%.tbl}.inc"
done
clang -std=c99 -g -O1 -fno-omit-frame-pointer -fsanitize=address -fPIC -shared -Wl,-soname,libvterm.so.0 \
    -Iinclude -Isrc src/*.c -o "$out/libvterm.so.0"
echo "built $out/libvterm.so.0"
