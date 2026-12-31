"""A small read-only file system for the tests of network mounts: stand_in_mount.py MOUNT_POINT SILENCE_FILE.

It speaks the kernel's FUSE protocol itself, mounted through fusermount3 without any right, so it needs no library. While
SILENCE_FILE exists it answers nothing, as a server that went away; with a number in the file, from the first request
about that entry on.
"""
import array
import os
import socket
import struct
import subprocess
import sys
import time

DIR, FILE = 0o040000, 0o100000
# number: (parent, name, mode, size, account)
TREE = {1: (0, "", DIR | 0o755, 0, os.getuid()), 2: (1, "a.txt", FILE | 0o644, 1234, os.getuid()),
        3: (1, "private", DIR | 0o700, 0, 4242), 4: (3, "inside.txt", FILE | 0o600, 5, 4242)}
TREE.update({n: (1, f"file{n}.txt", FILE | 0o644, n, os.getuid()) for n in range(10, 40)})


def attributes(n):
    _, _, mode, size, uid = TREE[n]
    when = 1_700_000_000
    return struct.pack("<6Q10I", n, size, 1, when, when, when, 0, 0, 0, mode, 1, uid, uid, 0, 4096, 0)


def answer(op, node, body):
    if op == 26:  # INIT
        ahead = struct.unpack_from("<I", body, 8)[0]
        return struct.pack("<4I2H2I2HI28x", 7, 31, ahead, 0, 12, 9, 1 << 20, 1, 0, 0, 0)
    if op == 1:  # LOOKUP
        name = body.rstrip(b"\0").decode()
        for n, entry in TREE.items():
            if entry[:2] == (node, name):
                return struct.pack("<4Q2I", n, 0, 0, 0, 0, 0) + attributes(n)
        return -2
    if op == 3:  # GETATTR
        return struct.pack("<QII", 0, 0, 0) + attributes(node)
    if op == 27:  # OPENDIR
        return struct.pack("<QII", 0, 0, 0)
    if op == 28:  # READDIR
        _, offset, size = struct.unpack_from("<QQI", body)
        out = b""
        for n, entry in sorted(TREE.items()):
            if entry[0] != node or n <= offset:
                continue
            name = entry[1].encode()
            row = struct.pack("<QQII", n, n, len(name), entry[2] >> 12) + name
            row += bytes(-len(row) % 8)
            if len(out) + len(row) > size:
                break
            out += row
        return out
    if op == 29:  # RELEASEDIR
        return b""
    return -38


def silent(silence, node):
    try:
        with open(silence) as file:
            return file.read() in ("", str(node))
    except FileNotFoundError:
        return False


def main():
    point, silence = sys.argv[1:]
    ours, theirs = socket.socketpair()
    subprocess.run(["fusermount3", "-o", "fsname=stand-in,subtype=standin", "--", point], check=True,
                   pass_fds=[theirs.fileno()], env={**os.environ, "_FUSE_COMMFD": str(theirs.fileno())})
    _, rights, _, _ = ours.recvmsg(1, socket.CMSG_SPACE(4))
    device = array.array("i", rights[0][2])[0]
    while True:
        try:
            request = os.read(device, 1 << 21)
        except OSError:
            return  # unmounted
        _, op, unique, node = struct.unpack_from("<IIQQ", request)
        if op in (2, 36, 42):  # FORGET, INTERRUPT, BATCH_FORGET: no answer is expected
            continue
        while op != 26 and silent(silence, node):
            time.sleep(0.02)
        out = answer(op, node, request[40:])
        error, out = (out, b"") if isinstance(out, int) else (0, out)
        try:
            os.write(device, struct.pack("<IiQ", 16 + len(out), error, unique) + out)
        except OSError:
            pass  # nobody waits for it any more


main()
