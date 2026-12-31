"""Deterministically hold a local query until the client sends Cancel. No indexed files."""
import socket
import struct
import subprocess
import sys
import tempfile
import threading


def exact(connection, size):
    result = bytearray()
    while len(result) < size:
        chunk = connection.recv(size - len(result))
        if not chunk:
            raise EOFError
        result.extend(chunk)
    return bytes(result)


def frame(connection, body):
    connection.sendall(struct.pack("<I", len(body)) + body)


def main():
    held = []
    cancelled = threading.Event()
    def serve(connection):
        with connection:
            try:
                while True:
                    size, = struct.unpack("<I", exact(connection, 4))
                    if not 0 < size <= 1048576:
                        return
                    body = exact(connection, size)
                    if body[0] == 1:
                        held.append(connection)
                        frame(connection, b"\x06\x00" + struct.pack("<QQ", 1, 42))
                    elif body == b"\x09":
                        if not held:
                            return
                        frame(held[0], b"\x03cancelled")
                        cancelled.set()
                        frame(connection, b"\x04")
                    else:
                        frame(connection, b"\x04")
            except (EOFError, OSError):
                return
    with tempfile.TemporaryDirectory(prefix="everywhere-cancel-") as directory:
        with socket.socket(socket.AF_UNIX) as server:
            path = directory + "/fixture.sock"
            server.bind(path)
            server.listen()
            def accept():
                while True:
                    try:
                        connection, _ = server.accept()
                    except OSError:
                        return
                    threading.Thread(target=serve, args=(connection,), daemon=True).start()
            threading.Thread(target=accept, daemon=True).start()
            result = subprocess.run([*sys.argv[1:], path], timeout=15, check=False)
            return result.returncode or (0 if cancelled.is_set() else 1)


if __name__ == "__main__":
    sys.exit(main())
