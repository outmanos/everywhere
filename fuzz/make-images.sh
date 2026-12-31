#!/bin/sh
# Builds seed inputs for the volume fuzz targets from a real, freshly made image of each file system:
# its start, small enough for the fuzzer to mutate quickly, and the whole image as a sparse seed. Not committed: run it, then
# `cargo +nightly fuzz run ext4 corpus/ext4 -- -max_total_time=60`.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
out="$here/corpus"
tmp="$out/tmp"
rm -rf "$tmp"
mkdir -p "$tmp" "$out/ext4" "$out/ntfs" "$out/btrfs" "$out/xfs" "$out/fat" "$out/exfat"

# The bytes a truncated seed keeps: the boot or superblock and what a fresh image puts next to it.
seed() {
    head -c "$3" "$2" > "$1/seed-$(basename "$2")"
    # And the whole image, as a sparse seed: only its blocks that are not all zeros (see src/lib.rs).
    python3 "$here/make-sparse.py" "$2" "$1/whole-$(basename "$2")"
    # The same with a name that leads out of the volume, where the image has that file: no kernel makes one (#244).
    python3 - "$2" "$tmp/names.img" <<'PY'
import sys
image = open(sys.argv[1], "rb").read()
if b"file-10.txt" in image:
    open(sys.argv[2], "wb").write(image.replace(b"file-10.txt", b"../../x/y.z"))
PY
    if [ -f "$tmp/names.img" ]; then
        python3 "$here/make-sparse.py" "$tmp/names.img" "$1/names-$(basename "$2")"
        rm "$tmp/names.img"
    fi
    # KEEP=1 leaves the images and their sparse seeds in corpus/tmp, for the test that reads both
    # (EVERYWHERE_SPARSE_IMAGES=corpus/tmp cargo test).
    if [ -n "${KEEP:-}" ]; then cp "$1/whole-$(basename "$2")" "$tmp/"; fi
}

# A small tree for the tools that can fill an image as they make it: folders, files, a long name, a symbolic link.
tree="$tmp/tree"
mkdir -p "$tree/docs/deep/deeper" "$tree/music"
printf 'hello' > "$tree/docs/a.txt"
head -c 5000 /dev/zero | tr '\000' 'x' > "$tree/docs/deep/b.dat"
printf '' > "$tree/music/$(printf 'n%.0s' $(seq 1 200)).mp3"
for i in $(seq 1 40); do printf "$i" > "$tree/docs/deep/deeper/file-$i.txt"; done
ln -s ../docs/a.txt "$tree/music/link"

if command -v mke2fs >/dev/null 2>&1; then
    truncate -s 2M "$tmp/ext4.img"
    mke2fs -q -t ext4 -b 1024 -d "$tree" "$tmp/ext4.img"
    seed "$out/ext4" "$tmp/ext4.img" 16384
    # The same image with one committed journal transaction with checksums (descriptor, data, commit), which a fresh image
    # has none of: it reaches the journal's checksum checks.
    if command -v debugfs >/dev/null 2>&1; then
        cp "$tmp/ext4.img" "$tmp/ext4-journal.img"
        block=$(debugfs -R "blocks /docs" "$tmp/ext4-journal.img" 2>/dev/null | awk '{print $1; exit}')
        if [ -n "$block" ]; then
            dd if="$tmp/ext4-journal.img" of="$tmp/journaled-block" bs=1024 skip="$block" count=1 2>/dev/null
            printf 'jo -c\njw -b %s %s\njc\n' "$block" "$tmp/journaled-block" > "$tmp/journal.cmds"
            debugfs -w -f "$tmp/journal.cmds" "$tmp/ext4-journal.img" >/dev/null 2>&1 || true
            seed "$out/ext4" "$tmp/ext4-journal.img" 16384
        fi
    fi
fi

if command -v mkntfs >/dev/null 2>&1; then
    truncate -s 8M "$tmp/ntfs.img"
    # The tool says a plain file is not a block device; that is fine for reading it back.
    mkntfs -F -Q -q "$tmp/ntfs.img" 2>/dev/null
    seed "$out/ntfs" "$tmp/ntfs.img" 16384
fi

if command -v mkfs.btrfs >/dev/null 2>&1; then
    truncate -s 128M "$tmp/btrfs.img"
    mkfs.btrfs -q -f --rootdir "$tree" "$tmp/btrfs.img"
    # The superblock sits at 64 KiB, so the seed has to keep the first 128 KiB.
    seed "$out/btrfs" "$tmp/btrfs.img" 131072
fi

if command -v mkfs.xfs >/dev/null 2>&1; then
    truncate -s 320M "$tmp/xfs.img"
    # xfsprogs 6.13 and later fill it from a folder; older ones make it empty.
    mkfs.xfs -q -f -p "$tree" "$tmp/xfs.img" 2>/dev/null || mkfs.xfs -q -f "$tmp/xfs.img"
    seed "$out/xfs" "$tmp/xfs.img" 16384
fi
# A small volume whose newest changes are only in its log.
cp "$here/../crates/everywhere-core/tests/data/xfs.sparse" "$out/xfs/whole-log.img"

# Small volumes with folders the Linux kernel wrote, which no tool can put into an exFAT image; and fresh ones.
for target in fat exfat; do
    cp "$here/../crates/everywhere-core/tests/data/$target.sparse" "$out/$target/whole-kernel.img"
done
if command -v mkfs.vfat >/dev/null 2>&1; then
    for bits in 16 32; do
        # FAT16 has room for 65,524 clusters, and FAT32 needs as many.
        truncate -s $((bits * bits / 16))M "$tmp/fat$bits.img"
        mkfs.vfat -F "$bits" -s 1 "$tmp/fat$bits.img" >/dev/null
        seed "$out/fat" "$tmp/fat$bits.img" 16384
    done
fi
if command -v mkfs.exfat >/dev/null 2>&1; then
    truncate -s 8M "$tmp/exfat.img"
    mkfs.exfat "$tmp/exfat.img" >/dev/null
    seed "$out/exfat" "$tmp/exfat.img" 16384
fi

[ -n "${KEEP:-}" ] || rm -rf "$tmp"
for target in ext4 ntfs btrfs xfs fat exfat; do
    echo "$target: $(ls "$out/$target" 2>/dev/null | wc -l) seed(s)"
done
