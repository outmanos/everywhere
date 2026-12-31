"""Run a test executable against a disposable loopback-only ETP server."""
import socket
import subprocess
import sys
import threading


def serve(connection):
    with connection, connection.makefile("rwb", buffering=0) as stream:
        stream.write(b"220 fixture\r\n")
        state = {}
        for raw in stream:
            line = raw.decode("utf-8").rstrip("\r\n")
            if line.startswith("USER "):
                stream.write(b"331 password\r\n")
            elif line.startswith("PASS "):
                stream.write(b"230 logged in\r\n")
            elif line.startswith("SITE EVERYTHING "):
                command = line[16:]
                key, _, value = command.partition(" ")
                if key != "QUERY":
                    state[key] = value
                    stream.write(b"200 OK\r\n")
                    continue
                if state.get("SEARCH") == "wait":
                    connection.settimeout(3)
                    try:
                        connection.recv(1)
                    except TimeoutError:
                        pass
                    return
                if state.get("SEARCH") == "bad-number":
                    stream.write(b"200-results\r\n RESULT_COUNT nope\r\n200 End.\r\n")
                    continue
                stream.write(b"200-results\r\n RESULT_COUNT 2\r\n")
                offset, count = int(state.get("OFFSET", 0)), int(state.get("COUNT", 0))
                records = [b" PATH C:\\test\r\n SIZE 42\r\n ATTRIBUTES 32\r\n DATE_CREATED 0\r\n DATE_MODIFIED 0\r\n FILE a #1.txt\r\n", b" PATH C:\\test\r\n SIZE 18446744073709551615\r\n ATTRIBUTES 16\r\n DATE_CREATED 0\r\n DATE_MODIFIED 0\r\n FOLDER sub\r\n"]
                for record in records[offset:offset + count]:
                    stream.write(record)
                stream.write(b"200 End.\r\n")
            else:
                stream.write(b"500 unsupported\r\n")


def main():
    with socket.socket() as server:
        server.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        server.bind(("127.0.0.1", 45585))
        server.listen()
        def accept():
            while True:
                try:
                    connection, _ = server.accept()
                except OSError:
                    return
                threading.Thread(target=serve, args=(connection,), daemon=True).start()
        threading.Thread(target=accept, daemon=True).start()
        return subprocess.run(sys.argv[1:], check=False).returncode


if __name__ == "__main__":
    sys.exit(main())
