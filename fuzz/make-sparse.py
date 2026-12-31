#!/usr/bin/env python3
"""Writes a whole volume image as a sparse fuzz seed (the format `src/lib.rs` reads): its length, then each run of
blocks that are not all zeros, as offset, length and bytes; blocks that are one byte repeated (a 0xFF-filled log)
become fill runs of that byte. A freshly made file system is mostly such blocks, so the seed is a small part of the
image and still holds every structure the readers visit.

  python3 make-sparse.py IMAGE SEED [BLOCK]
"""
import struct
import sys

FILL = 1 << 31
image, seed = sys.argv[1], sys.argv[2]
block = int(sys.argv[3]) if len(sys.argv) > 3 else 4096


def kind(chunk):
    """0 for zeros, ("fill", byte) for one repeated byte, "bytes" otherwise."""
    if chunk.count(chunk[0]) == len(chunk):
        return 0 if chunk[0] == 0 else ("fill", chunk[0])
    return "bytes"


runs = []  # [kind, offset, bytearray or length]
length = 0
with open(image, "rb") as f:
    while True:
        chunk = f.read(block)
        if not chunk:
            break
        k = kind(chunk)
        last = runs[-1] if runs else None
        joins = last is not None and last[1] + (last[2] if isinstance(last[2], int) else len(last[2])) == length
        if k == 0:
            pass
        elif k == "bytes":
            if joins and last[0] == "bytes":
                last[2] += chunk
            else:
                runs.append(["bytes", length, bytearray(chunk)])
        elif joins and last[0] == k:
            last[2] += len(chunk)
        else:
            runs.append([k, length, len(chunk)])
        length += len(chunk)
with open(seed, "wb") as out:
    out.write(b"EWSPARSE" + struct.pack("<Q", length))
    for k, offset, body in runs:
        if k == "bytes":
            out.write(struct.pack("<QI", offset, len(body)) + bytes(body))
        else:
            out.write(struct.pack("<QIB", offset, body | FILL, k[1]))
kept = sum(len(b) for k, _, b in runs if k == "bytes")
print(f"{seed}: {len(runs)} runs, {kept} of {length} bytes stored")
