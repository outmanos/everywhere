"""Volume seeds whose structures repeat, for make-repeats.py: trees whose pointers all name the same blocks, directories that
share their blocks or contain themselves, folders in folders, and directories full of short names. Each is a sparse image (see
src/lib.rs). Most are what no file system would write, and the readers must refuse them soon.
"""
import re
import struct


def le(kinds, *n):
    """Of one kind, however many there are, or of the kinds given."""
    return struct.pack("<" + (kinds * len(n) if len(kinds) == 1 else kinds), *n)


def be(kind, *n):
    return struct.pack(">" + kind * len(n), *n)


class Image:
    def __init__(self, length):
        self.length, self.parts = length, []

    def put(self, at, *data):
        self.parts.append((at, b"".join(data)))

    def sparse(self):
        # Long runs of zeros are left out.
        pieces = ((at + m.start(), m[0]) for at, data in self.parts for m in re.finditer(rb"(?s)(?:(?!\0{64}).)+", data))
        runs = b"".join(struct.pack("<QI", at, len(data)) + data for at, data in pieces)
        return b"EWSPARSE" + struct.pack("<Q", self.length) + runs


# ext4: 1 KiB blocks in one group (a bigalloc one, which can be large), 128-byte inodes from block 5. The inode numbers are 2 and
# from 11 on.
def ext4(blocks, inodes, journal=b"", flags=0x80000):
    img = Image(blocks * 1024)
    img.put(1024, le("I", 8192, blocks), bytes(12), le("5I", 1, 0, 12, blocks, blocks), le("I", 8192))
    img.put(1024 + 0x38, le("H", 0xEF53))
    img.put(1024 + 0x5C, le("3I", 4 if journal else 0, 0x44 if journal else 0x40, 0x200))
    if journal:
        img.put(1024 + 0xE0, le("I", 8))
        img.put(1024 + 0xFD, b"\1")
        img.put(1024 + 0x10C, journal)
    img.put(2048 + 8, le("I", 5))
    for k, (mode, data) in enumerate(inodes):
        ino = 2 if k == 0 else 10 + k
        img.put(5 * 1024 + (ino - 1) * 128, le("H", mode, 0), bytes(22), le("H", 2), bytes(4), le("I", flags), bytes(4), data)
    return img


def extents(depth, *entries):
    """Of (blocks, block)."""
    out, at = le("H", 0xF30A, len(entries), len(entries), depth, 0, 0), 0
    for count, block in entries:
        out += le("I", at) + (le("I", count, block) if depth == 0 else le("I", block, 0))
        at += count
    return out


DIR, FILE = 0o40755, 0o100644
AFTER = 1100  # the first block after the inodes


def ext4_seeds(write, many):
    shared = [(DIR, extents(0, (many(4000), AFTER)))] * many(8000)
    write("ext4", "shared", ext4(8192, shared))
    names = b"".join(le("IHBB", 11, 12, 4, 1) + b"%04x" % n for n in range(85)) + le("IHBB", 0, 4, 0, 0)[:4]
    full = ext4(8192, [(DIR, extents(0, (many(600), AFTER))), (FILE, b"")])
    full.put(AFTER * 1024, names.ljust(1024, b"\0") * many(600))
    write("ext4", "names", full)
    folders = ext4(8192, [(DIR, extents(0, (1, AFTER + n))) for n in range(many(4000))])
    for n in range(many(4000) - 1):
        folders.put((AFTER + n) * 1024, le("IHBB", 11 + n, 1024, 4, 2), b"deep")
    write("ext4", "folders", folders)
    top = extents(5, *[(1, AFTER)] * 4)
    nodes = [extents(4 - n, *[(1, AFTER + 1 + n)] * 84) for n in range(5)]
    for name, img in (("tree", ext4(8192, [(DIR, top)] * many(8000))), ("journal", ext4(8192, [(DIR, b"")], top))):
        for n, node in enumerate(nodes):
            img.put((AFTER + n) * 1024, node)
        write("ext4", name, img)
    pointers = ext4(8192, [(DIR, le("15I", *[AFTER] * 15))] * many(8000), flags=0)
    pointers.put(AFTER * 1024, le("I", AFTER) * 256)
    write("ext4", "pointers", pointers)


# XFS: version 4, one group of 4 KiB blocks, 512-byte inodes from block 8 on (number 64), the root of the inode tree in block 1.
def xfs(blocks, inodes, records=None, root=1, levels=1):
    img = Image(blocks * 4096)
    img.put(0, b"XFSB", be("I", 4096), be("Q", blocks))
    img.put(56, be("Q", 64))
    img.put(84, be("I", blocks, 1), bytes(8), be("H", 4, 512, 512))
    img.put(123, bytes([3, max(blocks - 1, 1).bit_length()]))
    img.put(1024, b"XAGI")
    img.put(1024 + 20, be("I", root, levels))
    records = records or [64 + 64 * n for n in range((len(inodes) + 63) // 64)]
    img.put(4096, b"IABT", be("H", 0, len(records)), bytes(8), *[be("I", start, 0) + bytes(8) for start in records])
    for k, (mode, form, count, data) in enumerate(inodes):
        head = b"IN" + be("H", mode) + bytes([2, form])
        img.put(8 * 4096 + k * 512, head, bytes(50), be("Q", len(data)), bytes(12), be("I", count), bytes(20), data)
    return img


def piece(offset, block, count):
    return be("Q", offset << 9 | block >> 43, (block << 21 | count) & (1 << 64) - 1)


def xfs_seeds(write, many):
    first = 8 + many(1600) // 8 + 8
    everything = [(DIR, 2, 1, piece(0, first, 1 << 14))] * many(1600)
    write("xfs", "shared", xfs(1 << 16, everything))
    write("xfs", "holes", xfs(1 << 16, [(DIR, 2, 1, piece((1 << 23) - 1, first + n, 1)) for n in range(many(1600))]))
    small = b"".join(b"\1\0\0" + bytes([97 + n]) + be("I", 65) for n in range(26))
    write("xfs", "inodes", xfs(1 << 16, [(DIR, 1, 0, bytes([26, 0]) + be("I", 64) + small)] * 64, [64] * many(250)))
    tree = xfs(1 << 16, [], None, 20, 9)
    for n in range(9):
        body = be("I", 21 + n) * 500
        tree.put((20 + n) * 4096, b"IABT", be("H", 8 - n, 500 if n < 8 else 0), bytes(8 + 510 * 4), body)
    write("xfs", "tree", tree)
    root = be("H", 9, 1) + bytes(25 * 8) + be("Q", first)
    maps = xfs(1 << 16, [(DIR, 3, 0, root)] * many(1600))
    for n in range(9):
        maps.put((first + n) * 4096, b"BMAP", be("H", 8 - n, 250), bytes(16 + 254 * 8), be("Q", first + n + 1) * 250)
    write("xfs", "maps", maps)


# btrfs: tree blocks of 4 KiB from 128 KiB on, at their own logical addresses, with checksums of a kind that is not checked:
# the chunk tree, the root tree and what `trees` gives.
def btrfs(length, roots, trees):
    def head(n, level, count):
        return bytes(0x30) + le("Q", at(n)) + bytes(0x28) + le("I", count) + bytes([level])

    def leaf(n, items, same=False):
        end, table, body = 4096 - 101, b"", b""
        for k, (key, data) in enumerate(items):
            if not (same and k):
                end -= len(data)
                body = data + body
            table += struct.pack("<QBQII", *key, end, len(data))
        return head(n, 0, len(items)) + table + bytes(4096 - 101 - len(table) - len(body)) + body

    def node(n, level, children):
        body = b"".join(struct.pack("<QBQQQ", *key, at(child), 0) for key, child in children)
        return head(n, level, len(children)) + body

    def at(n):
        return (32 + n) * 4096

    chunk = le("Q", length, 0, 0, 0) + bytes(12) + le("H", 1, 0) + le("Q", 1, 0) + bytes(16)
    img = Image(length)
    img.put(65536 + 0x40, b"_BHRfS_M", le("Q", 0, at(1), at(0)))
    img.put(65536 + 0x88, le("Q", 1), le("I", 4096, 4096))
    img.put(65536 + 0xA0, le("I", 17 + len(chunk)))
    img.put(65536 + 0xC4, le("H", 1), bytes([1 if len(roots) > 8 else 0, 0, 0]), le("Q", 1, length))
    key = struct.pack("<QBQ", 256, 228, 0)
    img.put(65536 + 0x32B, key, chunk)
    img.put(at(0), leaf(0, [((256, 228, 0), chunk)]))
    parts = [roots[n:n + 8] for n in range(0, len(roots), 8)]
    if len(parts) == 1:
        img.put(at(1), leaf(1, roots))
    else:
        img.put(at(1), node(1, 1, [(part[0][0], 1000 + n) for n, part in enumerate(parts)]))
        for n, part in enumerate(parts):
            img.put(at(1000 + n), leaf(1000 + n, part))
    trees(img, at, leaf, node)
    return img


def btrfs_seeds(write, many):
    def root(n, level):
        return bytes(176) + le("Q", (32 + n) * 4096) + bytes(54) + bytes([level]) + bytes(200)

    def inode(mode):
        return bytes(52) + le("I", mode) + bytes(104)

    def name(text):
        return bytes(8) + le("H", len(text)) + text

    top = ((256, 1, 0), inode(DIR))
    main = ((5, 132, 0), root(10, 7))

    def tree(img, at, leaf, node):
        for n in range(7):
            img.put(at(10 + n), node(10 + n, 7 - n, [((256 + k, 1, 0), 11 + n) for k in range(120)]))
        img.put(at(17), leaf(17, [top]))

    write("btrfs", "tree", btrfs(16 << 20, [main], tree))

    def items(img, at, leaf, node):
        names = b"".join(name(b"%03d" % n) for n in range(many(100)))
        count = many(400)
        img.put(at(10), node(10, 1, [((256 + n * 100, 1, 0), 11 + n) for n in range(count // 4)]))
        for n in range(count // 4):
            repeats = [((256 + n * 100, 1, 0), names)] + [((256 + n * 100 + k, 12, 256), names) for k in range(90)]
            img.put(at(11 + n), leaf(11 + n, repeats, True))

    write("btrfs", "items", btrfs(16 << 20, [((5, 132, 0), root(10, 1))], items))
    # Subvolumes that all name one tree, and one tree of folders in folders with long names.
    count = many(450)
    refs = [((5, 156, 256 + n), le("Q", 256, 0) + le("H", 4) + b"%04d" % n) for n in range(count)]
    all_of = [((256 + n, 132, 0), root(10, 1)) for n in range(count)]

    def folders(img, at, leaf, node):
        depth = many(1000)
        children = [((256 + n * 8, 1, 0), 11 + n) for n in range(depth // 8)]
        img.put(at(10), node(10, 1, children[:120]))
        for n in range(len(children)):
            numbers = range(256 + n * 8, 264 + n * 8)
            pairs = [[((k, 1, 0), inode(DIR)), ((k, 12, k - 1), name(b"n" * 250))] for k in numbers]
            img.put(at(11 + n), leaf(11 + n, sum(pairs, [])))

    write("btrfs", "subvolumes", btrfs(16 << 20, [((5, 132, 0), root(10, 1))] + refs + all_of, folders))


# NTFS: 512-byte clusters, records of 1 KiB, the master file table from cluster 4.
def ntfs_record(attributes, folder=False):
    body = b"".join(attributes) + le("I", 0xFFFFFFFF)
    head = b"FILE" + le("H", 0x30, 3) + bytes(12) + le("H", 0x38, 1 | folder << 1) + le("I", 1024) + bytes(20)
    rec = bytearray((head + bytes(8) + body).ljust(1024, b"\0"))
    rec[0x32:0x36] = rec[510:512] + rec[1022:1024]
    rec[510:512] = rec[1022:1024] = bytes(2)
    return bytes(rec)


def ntfs(length, clusters, runs, records):
    img = Image(length)
    boot = bytearray(512)
    boot[3:11], boot[11:14], boot[0x30], boot[0x40] = b"NTFS    ", b"\0\2\1", 4, 2
    img.put(0, bytes(boot))
    table = le("I", 0x80, 0x48 + len(runs) // 8 * 8) + b"\1" + bytes(23) + le("Q", 0x40)
    table += bytes(8) + le("Q", clusters * 512) + bytes(8) + runs.ljust(len(runs) // 8 * 8 + 8, b"\0")
    img.put(2048, ntfs_record([table]))
    for n, rec in records:
        img.put(2048 + n * 1024, rec)
    return img


def ntfs_name(parent, text):
    value = le("Q", parent) + bytes(56) + bytes([len(text), 1]) + text.encode("utf-16le")
    size = (0x18 + len(value) + 7) // 8 * 8
    return (le("I", 0x30, size) + bytes(8) + le("I", len(value)) + le("H", 0x18, 0) + value).ljust(size, b"\0")


def ntfs_seeds(write, many):
    top = (5, ntfs_record([], True))
    names = [ntfs_name(5, "%x" % n) for n in range(8)]
    files = [(24 + n, ntfs_record(names, True)) for n in range(many(900))]
    whole = b"\x22" + le("H", 2000, 4)
    write("ntfs", "names", ntfs(4 << 20, 2000, whole, [top] + files))
    write("ntfs", "runs", ntfs(4 << 20, 2000 * 80, whole + (b"\x12" + le("H", 2000) + b"\0") * 79, [top] + files))
    folders = [(24 + n, ntfs_record([ntfs_name(23 + n if n else 5, "deep")], True)) for n in range(many(900))]
    write("ntfs", "folders", ntfs(4 << 20, 2000, whole, [top] + folders))
    # A table of a million records of which only the first are in use.
    size = many(2 << 20)
    write("ntfs", "sparse", ntfs((size + 2048) * 512, size, b"\x23" + le("I", size)[:3] + le("H", 4), [top] + files[:8]))


# FAT16 with clusters of 512 bytes: the table from sector 1, the top folder in sectors 257 to 288, cluster 2 after it.
def fat(chains, top, clusters):
    img = Image(65000 * 512)
    boot = bytearray(512)
    boot[11:28] = le("H", 512) + b"\1" + le("H", 1) + b"\1" + le("H", 512, 65000) + b"\xf8" + le("H", 256) + bytes(4)
    boot[510:] = b"\x55\xaa"
    table = [0] * (max(chains, default=2) + 1)
    for cluster, following in chains.items():
        table[cluster] = following
    img.put(0, bytes(boot), le("H", *table))
    img.put(257 * 512, top)
    for cluster, data in clusters.items():
        img.put((289 + cluster - 2) * 512, data)
    return img


def fat_entry(name, cluster=None):
    folder = cluster is not None
    return name.ljust(11).encode() + bytes([0x10 if folder else 0x20]) + bytes(14) + le("HI", cluster or 0, 0)


def fat_seeds(write, many):
    def files(n):
        return b"".join(fat_entry("%06x" % (n * 16 + k)) for k in range(16))

    chain = {n: n + 1 for n in range(2, many(4000))} | {many(4000): 0xFFFF}
    write("fat", "names", fat(chain, fat_entry("A", 2), {n: files(n) for n in range(2, min(many(4000), 1800))}))
    write("fat", "loop", fat(chain | {many(4000): 2}, fat_entry("A", 2), {2: files(0)}))
    write("fat", "itself", fat({2: 0xFFFF}, fat_entry("A", 2), {2: b"".join(fat_entry("B%d" % n, 2) for n in range(16))}))
    last = many(1500)
    ends = dict.fromkeys(range(2, last + 1), 0xFFFF)
    write("fat", "folders", fat(ends, fat_entry("A", 2), {n: fat_entry("A", n + 1) for n in range(2, last)}))


# exFAT with clusters of 512 bytes: the table from sector 24, 8,000 clusters from sector 128, the top folder in cluster 2.
def exfat(chains, clusters):
    img = Image(16384 * 512)
    boot = bytearray(512)
    boot[3:11], boot[72:80] = b"EXFAT   ", le("Q", 16384)
    boot[80:100] = le("I", 24, 64, 128, 8000, 2)
    boot[108:111], boot[510:] = b"\x09\0\1", b"\x55\xaa"
    img.put(0, bytes(boot))
    img.put(24 * 512 + 8, le("I", *[chains.get(n, 0xFFFFFFFF) for n in range(2, max(chains, default=2) + 1)]))
    for cluster, data in clusters.items():
        img.put((128 + cluster - 2) * 512, data)
    return img


def exfat_entry(name, cluster=None):
    folder, text = cluster is not None, name.encode("utf-16le")
    file = bytearray(b"\x85\2\0\0" + le("H", 0x10 if folder else 0x20)).ljust(32, b"\0")
    stream = bytes([0xC0, 1, 0, len(name)]) + bytes(16) + le("IQ", cluster or 0, 512 if folder else 0)
    entry, total = file + stream + b"\xC1\0" + text.ljust(30, b"\0"), 0
    for k, byte in enumerate(entry):
        if k not in (2, 3):
            total = ((total >> 1 | total << 15) + byte) & 0xFFFF
    entry[2:4] = le("H", total)
    return bytes(entry)


def exfat_seeds(write, many):
    def files(n):
        return b"".join(exfat_entry("%x" % (n * 5 + k)) for k in range(5)) + b"\5" + bytes(31)

    last = many(1800)
    chain = {n: n + 1 for n in range(2, last)}
    write("exfat", "names", exfat(chain | {last: 0xFFFFFFFF}, {n: files(n) for n in range(2, last + 1)}))
    write("exfat", "loop", exfat(chain | {last: 2}, {n: files(n) for n in range(2, last + 1)}))
    write("exfat", "itself", exfat({}, {2: exfat_entry("a", 3), 3: b"".join(exfat_entry("b%d" % n, 3) for n in range(5))}))
    write("exfat", "folders", exfat({}, {n: exfat_entry("a", n + 1) for n in range(2, last)}))


def write_all(write, many):
    def sparse(target, name, image):
        write(target, name, image.sparse())

    for seeds in (ext4_seeds, xfs_seeds, btrfs_seeds, ntfs_seeds, fat_seeds, exfat_seeds):
        seeds(sparse, many)
