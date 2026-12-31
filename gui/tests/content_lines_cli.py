"""Bounded, user-side content excerpts. Pass the es binary as the only argument."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

binary = str(Path(sys.argv[1]).resolve())
with tempfile.TemporaryDirectory(prefix="everywhere-content-lines-") as temporary:
    root = Path(temporary)
    fixture = root / "text.txt"

    def run(query, *options, path=fixture, success=True):
        result = subprocess.run([binary, "-content-lines", str(path), "-json", *options, "--", query], capture_output=True, timeout=5)
        assert (result.returncode == 0) == success, result.stderr
        return json.loads(result.stdout) if success else None

    fixture.write_text("nothing\r\nGrüße NEEDLE\r\nlast needle", encoding="utf-8")
    assert [row["line"] for row in run("content:needle")] == [2, 3]
    assert [row["line"] for row in run("content:needle", "-case")] == [3]
    assert [row["line"] for row in run('regex:content:"NEEDLE\\r\\nlast"')] == [2, 3]
    assert run("!content:needle") == []
    assert run("name:needle") == []
    assert run('regex:content:"("', success=False) is None
    for encoding, prefix in [("utf-16-le", "utf16content"), ("utf-16-be", "utf16becontent"), ("latin-1", "ansicontent")]:
        fixture.write_bytes("nothing\nGrüße needle".encode(encoding))
        rows = run(prefix + ":needle")
        assert rows[0]["line"] == 2 and rows[0]["text"] == "Grüße needle"
    fixture.write_text("needle\n" * 300, encoding="utf-8")
    assert len(run("content:needle")) == 200
    fixture.write_text("x" * (1 << 20) + "needle", encoding="utf-8")
    assert run("content:needle") == []
    fixture.write_text("x" * 3000 + "needle", encoding="utf-8")
    row = run("content:needle")[0]
    assert row["column"] > 1 and "needle" in row["text"] and len(row["text"]) <= 512
    fixture.chmod(0)
    if os.geteuid() != 0:
        run("content:needle", success=False)
    fixture.chmod(0o600)
    if sys.platform.startswith("linux"):
        link = root / "link"
        link.symlink_to(fixture)
        run("content:needle", path=link, success=False)
        pipe = root / "pipe"
        os.mkfifo(pipe)
        run("content:needle", path=pipe, success=False)
print("PASS: encodings, patterns, limits, permissions, and nonregular-file rejection")
