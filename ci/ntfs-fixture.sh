#!/usr/bin/env bash
# Fills a mounted NTFS volume with a known tree and writes a listing of it:
# one line per entry, "relative path <TAB> type <TAB> size <TAB> mtime".
# Runs on Linux and under Git Bash on Windows.
# Usage: ntfs-fixture.sh <mounted volume> <listing file>
set -euo pipefail
root=$1/fx
out=$2

mkdir -p "$root/docs/deep/a/b/c/d/e" "$root/many" "$root/empty dir" "$root/links"
printf 'small' > "$root/docs/small.txt"                       # resident data
: > "$root/docs/empty.bin"
head -c 300000 /dev/zero > "$root/docs/big.bin"                # non-resident data
head -c 5000000 /dev/urandom > "$root/docs/deep/a/b/c/d/e/random.dat"
printf x > "$root/docs/héllo wörld.txt"
printf x > "$root/docs/日本語のファイル.txt"
printf x > "$root/docs/emoji 😀.txt"
printf x > "$root/docs/$(printf 'L%.0s' $(seq 200)).txt"
printf x > "$root/docs/UPPER lower.MiXeD"
for i in $(seq 1 3000); do printf '%s' "$i" > "$root/many/file_$i.txt"; done

# One file with two names in two folders.
printf 'linked' > "$root/links/original.txt"
if [ "${OS:-}" = Windows_NT ]; then
  cmd //c mklink //H "$(cygpath -w "$root/docs/second name.txt")" "$(cygpath -w "$root/links/original.txt")" > /dev/null
else
  ln "$root/links/original.txt" "$root/docs/second name.txt"
fi

sync
(cd "$root" && find . -mindepth 1 -printf '%P\t%y\t%s\t%T@\n') > "$out"
echo "fixture: $(wc -l < "$out") entries"
