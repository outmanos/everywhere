#!/usr/bin/env python3
"""Writes fuzz seeds whose structures repeat: many parts that name the same bytes, long tables, counts that promise more than
there is, boxes in boxes, long runs of separators; and volumes (volume_repeats.py). Each is small, and a reader that is not
careful makes much of it.

  python3 make-repeats.py CORPUS EXTENSIONS    (the extensions of fuzz_targets/props.rs, in its order)

They are written twice: whole under CORPUS/repeats, for one reading each, and with a fraction of the repeats among the other seeds,
since the fuzzer changes few files a second when they are large.
"""
import os
import struct
import subprocess
import sys
import zlib

import volume_repeats

if len(sys.argv) == 3:
    for part, folder in ((1, "repeats/"), (100, "")):
        subprocess.run([sys.executable, *sys.argv, str(part), folder], check=True)
    sys.exit()
corpus, extensions, part, folder = sys.argv[1], sys.argv[2].split(), int(sys.argv[3]), sys.argv[4]


def many(n):
    return max(n // part, min(n, 10))


def few(n):
    """Of what is long in itself."""
    return n if part == 1 else 1


def write(target, name, data):
    os.makedirs(f"{corpus}/{folder}{target}", exist_ok=True)
    with open(f"{corpus}/{folder}{target}/repeat-{name}", "wb") as f:
        f.write(data)


def props(extension, name, data):
    write("props", f"{name}.{extension}", bytes([extensions.index(extension)]) + data)


def le16(*n):
    return struct.pack(f"<{len(n)}H", *n)


def le32(*n):
    return struct.pack(f"<{len(n)}I", *n)


def be32(*n):
    return struct.pack(f">{len(n)}I", *n)


# PDF: ten thousand objects that are each the whole of their stream, in several streams; page nodes side by side; strings in
# strings.
def packed(body, numbers=b"", count=1):
    data = zlib.compress(numbers + body, 9)
    return b"1 0 obj\n<</Type/ObjStm/N %d/First %d/Filter/FlateDecode>>\nstream\n%s\nendstream\nendobj\n" % (count, len(numbers), data)


whole = b"x" * many(500_000)
objects = packed(whole, b"".join(b"%d 0 %d %d " % (n, n, len(whole)) for n in range(many(5000))), many(10_000))
props("pdf", "objects", b"%PDF-1.7\n" + objects * few(2))
props("pdf", "pages", b"%PDF-1.7\n" + packed(b"/Pages" * many(40_000), b"1 0 "))
props("pdf", "nested", b"%PDF-1.7\n1 0 obj<</Title" + b"(" * many(3000) + b")" * many(3000) + b">>endobj\ntrailer<</Info 1 0 R>>")


# Zip: every entry of the directory is the same part of the file.
def zipped(name, text, times):
    data = zlib.compressobj(9, zlib.DEFLATED, -15)
    data = data.compress(text) + data.flush()
    sizes = le32(0, len(data), len(text)) + le16(len(name))
    local = b"PK\3\4" + le16(20, 0, 8, 0, 0) + sizes + le16(0) + name + data
    entry = b"PK\1\2" + le16(20, 20, 0, 8, 0, 0) + sizes + le16(0, 0, 0, 0) + le32(0, 0) + name
    return local + entry * times + b"PK\5\6" + le16(0, 0, times, times) + le32(len(entry) * times, len(local)) + le16(0)


big = b"<a>" + b"&amp;" * many(200_000)
props("docx", "parts", zipped(b"docProps/core.xml", b"<dc:title>" + big + b"</dc:title>", many(8000)))
props("docx", "properties", zipped(b"docProps/custom.xml", b'<property name="x">' * many(50_000), 1))
props("odt", "parts", zipped(b"meta.xml", b"<meta:keyword>k</meta:keyword>" * many(30_000), many(8000)))
props("odp", "elements", zipped(b"meta.xml", b"<dc:titles>" * many(40_000), 1))

# A book whose package names thousands of authors, or starts as many and ends none.
container = b'<rootfile full-path="a"/>'
for name, text in (("authors", b"<dc:creator>a</dc:creator>"), ("open", b"<dc:creator>")):
    parts = [(b"META-INF/container.xml", container), (b"a", text * many(30_000))]
    local, entries = b"", b""
    for path, plain in parts:
        data = zlib.compressobj(9, zlib.DEFLATED, -15)
        data = data.compress(plain) + data.flush()
        sizes = le32(0, len(data), len(plain)) + le16(len(path))
        entries += b"PK\1\2" + le16(20, 20, 0, 8, 0, 0) + sizes + le16(0, 0, 0, 0) + le32(0, len(local)) + path
        local += b"PK\3\4" + le16(20, 0, 8, 0, 0) + sizes + le16(0) + path + data
    props("epub", name, local + entries + b"PK\5\6" + le16(0, 0, 2, 2) + le32(len(entries), len(local)) + le16(0))


# ID3: a frame of ends of values, and thousands of frames; Vorbis comments: one key again and again.
def id3(frames):
    n = len(frames)
    return b"ID3\3\0\0" + bytes([n >> 21 & 127, n >> 14 & 127, n >> 7 & 127, n & 127]) + frames


def frame(name, text):
    return name + be32(len(text) + 1) + b"\0\0\3" + text


props("mp3", "values", id3(frame(b"TPE1", b"\0" * many(300_000)) + frame(b"TCON", b"1\0" * many(150_000))))
props("mp3", "frames", id3(frame(b"TIT2", b"") * many(20_000) + frame(b"TXXX", b"a\0" * many(50_000))))
entry = le32(7 + many(2000)) + b"ARTIST=" + b"a" * many(2000)
comments = le32(0, many(512)) + entry * many(512)
props("flac", "comments", b"fLaC\0" + struct.pack(">I", 34)[1:] + bytes(34) + b"\x84" + struct.pack(">I", len(comments))[1:] + comments)
props("ogg", "packets", (b"OggS" + bytes(22) + b"\xff" + b"\0" * 255) * many(900))
props("wav", "lists", b"RIFF" + le32(0) + b"WAVE" + (b"LIST" + le32(4 + 8 * many(10_000)) + b"INFO" + (b"INAM" + le32(0)) * many(10_000)) * 10)


# MP4: tables that say they are longer than their box, boxes in boxes, thousands of boxes.
def box(kind, body):
    return be32(len(body) + 8) + kind + body


mdhd = box(b"mdhd", be32(0, 0, 0, 1000, 0, 0, 0, 0))
track = box(b"trak", box(b"tkhd", be32(0, 0, 0, 5, 0, 0)) + box(b"mdia", mdhd))
run = box(b"trun", be32(0x100, 60_000))
fragment = box(b"moof", box(b"traf", box(b"tfhd", be32(0, 5)) + box(b"tfdt", be32(0, 0, 0)) + run * many(256)))
props("mp4", "runs", box(b"moov", track) + fragment * few(8) + box(b"mdat", bytes(many(300_000))))
nested = b""
for _ in range(many(1000)):
    nested = box(b"moov", nested)
props("mp4", "nested", nested)
items = box(b"\xa9nam", box(b"data", bytes(8) + b"n" * 200)) * many(1000)
props("mp4", "items", box(b"moov", box(b"udta", box(b"meta", bytes(4) + box(b"ilst", items))) + box(b"trak", b"") * many(4000)))


# Matroska: a long codec name, thousands of tracks, tags and statistics.
def el(ident, body):
    return ident + struct.pack(">Q", len(body) | 1 << 56) + body


head = el(b"\x1a\x45\xdf\xa3", b"") + b"\x18\x53\x80\x67\x01" + b"\xff" * 7
info = el(b"\x15\x49\xa9\x66", b"")
props("mkv", "tracks", head + info + el(b"\x16\x54\xae\x6b", el(b"\xae", el(b"\x83", b"\1") + el(b"\x86", b"V_" + b"\xff" * many(300_000))) + el(b"\xae", b"") * many(4000)))
rate = el(b"\x67\xc8", el(b"\x45\xa3", b"BPS") + el(b"\x44\x87", b"1"))
tag = el(b"\x73\x73", el(b"\x63\xc0", el(b"\x63\xc5", b"\1")) + rate * many(4000))
props("mkv", "tags", head + el(b"\x12\x54\xc3\x67", tag * 7))
props("avi", "streams", b"RIFF" + le32(1 << 20) + b"AVI avih" + le32(56) + bytes(56) + b"strh" * many(1900))

# EXIF: every entry is the same long text; as segments, chunks and a file of its own.
text = b"t" * many(60_000)
exif = b"II*\0" + le32(8) + le16(few(255) + 1) + (le16(0x010F, 2) + le32(len(text), 26 + 12 * few(255))) * few(255) + le16(0x8769, 4) + le32(1, 8) + le32(0) + text
props("jpg", "segments", b"\xff\xd8" + (b"\xff\xe1" + struct.pack(">H", len(exif) + 8) + b"Exif\0\0" + exif) * few(15) + b"\xff\xc0\0\x11\x08\0\1\0\1\3" + bytes(9))
ihdr = be32(13) + b"IHDR" + be32(1, 1) + b"\x08\2\0\0\0" + be32(0)
props("png", "chunks", b"\x89PNG\r\n\x1a\n" + ihdr + (be32(len(exif)) + b"eXIf" + exif + be32(0)) * few(15) + be32(0) + b"IDAT")
props("webp", "chunks", b"RIFF" + le32(1 << 20) + b"WEBPVP8X" + le32(10) + b"\x08" + bytes(9) + (b"XMP " + le32(0)) * 60 + b"EXIF" + le32(len(exif)) + exif)
tags = (0x9C9B, 0x9C9C, 0x9C9E, 0x9C9F, 0x9286) * many(100)
props("tif", "texts", b"II*\0" + le32(8) + le16(len(tags)) + b"".join(le16(tag, 1) + le32(len(text), 10 + 12 * len(tags)) for tag in tags) + b"UNICODE\0" + text)
props("ico", "pictures", b"\0\0\1\0" + le16(many(60_000)) + (bytes(8) + le32(40, 6)) * many(60_000))
props("tif", "entries", b"II*\0" + le32(8) + le16(many(60_000)) + (le16(256, 3) + le32(1, 7)) * many(60_000))

# Mail: encoded words that do not end, or are not known; a header of many lines.
props("eml", "words", b"From: a\r\nTo: " + b"=?x?Q?a" * many(9000) + b"?=\r\n")
props("eml", "open", b"From: " + b"=? " * many(4000))
props("eml", "folded", b"From: a\r\n" + b" b\r\n" * many(16_000))
# A program whose version block and signature hold thousands of parts.
version = le16(min(60_000, 38 + 8 * many(7000)), 0, 1) + "VS_VERSION_INFO\0".encode("utf-16le") + le16(8, 0, 1, 0) * many(4000)
certificate = le32(12 + 2 * many(149_500)) + le16(0x200, 2) + b"\x30\x83" + struct.pack(">I", 2 * many(149_500))[1:] + b"\x30\0" * many(149_500)
at = 64 + 24 + 240 + 40
root = le16(*[0] * 7, 1) + le32(16, 0x80000018) + le16(*[0] * 7, 1) + le32(0, 0x80000030) + le16(*[0] * 7, 1) + le32(0, 72) + le32(4096 + 88, len(version), 0, 0)
where = at + len(root) + len(version)
optional = (le16(0x20B) + bytes(106) + le32(16) + bytes(16) + le32(4096, 1000) + bytes(8) + le32(where, len(certificate))).ljust(240, b"\0")
section = bytes(8) + le32(1 << 20, 4096, 1 << 20, at) + bytes(16)
props("exe", "parts", b"MZ".ljust(60, b"\0") + le32(64) + b"PE\0\0" + le16(0, 1) + bytes(12) + le16(240, 0) + optional + section + root + version + certificate)
# A summary information stream, all of whose values are the same text.
values = many(1024)
summary = b"\xfe\xff\0\0" + bytes(20) + le32(1) + bytes.fromhex("E0859FF2F94F6810AB9108002B27B3D9") + le32(48)
summary += le32(0, values) + b"".join(le32(2, 8 + values * 8) for _ in range(values)) + le16(30, 0) + le32(many(56_000)) + b"\xe9" * many(56_000)
write("props", "values.summary", bytes([len(extensions)]) + summary)

# Metadata files and file lists: more columns than there are properties, rows of commas, folders in folders, one name.
rows = b"".join(b"%x\n" % n for n in range(many(60_000)))
write("metadata", "columns", b"Filename" + b",Title" * many(60_000) + b"\n" + rows)
write("metadata", "unknown", b"Filename" + b"," * many(500_000) + b"\n" + rows)
write("metadata", "cells", b"Filename,Title,Artist,Album,Genre,Comment,Tags,Subject\n" + b"a,b,c,d,e,f,g,h\n" * many(50_000))
write("filelist", "columns", b"\0Filename" + b"," * many(250_000) + b"\na\n")
write("filelist", "folders", b"\1" + b"".join(b"/%d" % n + b"/a" * 100 + b"\n" for n in range(many(200))))
write("filelist", "names", b"\1" + b"a/\n" * many(80_000))

# The protocol: counts of everything there is, over a body that has less.
for kind in range(1, 24):
    write("protocol", f"count-{kind}", b"\1" + bytes([kind]) + b"\xff" * 4 + bytes(3000))
write("protocol", "rows", b"\1\1" + le32(many(100_000)) + bytes(16) + bytes(many(100_000)))
# The servers: many header lines, parameters and commands.
write("http", "headers", b"0GET / HTTP/1.1\r\n" + b"A: b\r\n" * many(1300) + b"\r\n")
write("http", "parameters", b"0GET /?json=1&count=4294967295" + b"&s=a" * many(1900) + b" HTTP/1.1\r\n\r\n")
write("etp", "commands", b"EVERYTHING SEARCH a\r\nSITE EVERYTHING COUNT 4294967295\r\n" + b"EVERYTHING QUERY\r\n" * many(2000))
# Whole volumes.
volume_repeats.write_all(write, many)
