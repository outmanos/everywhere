"""Check the built KDE helper against the installed service and disposable files."""

import json
import os
from pathlib import Path
import subprocess
import tempfile
import time

REPO = Path(__file__).resolve().parents[3]
HELPER = REPO / "target/kde/everywhere-search-in"
ENV = os.environ | {"QT_QPA_PLATFORM": "offscreen"}
checks = []


def resolve(url):
    return subprocess.run(
        [str(HELPER), "--print-query", str(url)], env=ENV,
        text=True, capture_output=True, timeout=15,
    )


def check(name, passed):
    checks.append({"check": name, "passed": passed})
    if not passed:
        raise AssertionError(name)


with tempfile.TemporaryDirectory(prefix=".gui-kde-context-", dir=REPO) as directory:
    root = Path(directory)
    folder = root / 'A | " &quot: Σ'
    folder.mkdir()
    child = folder / "inside.txt"
    child.write_text("fixture")
    sibling = root / (folder.name + " sibling")
    sibling.mkdir()
    (sibling / "outside.txt").write_text("fixture")
    link = root / "alias"
    link.symlink_to(folder, target_is_directory=True)
    result = resolve(folder.as_uri())
    check("special characters in local folder URL resolve", result.returncode == 0)
    query = result.stdout.strip()
    check("folder symlink resolves to indexed target", resolve(link).stdout.strip() == query)
    rows = []
    for attempt in range(40):
        response = subprocess.run(
            ["/usr/local/bin/es", "-n", "100", query],
            capture_output=True, text=True, timeout=10,
        )
        rows = response.stdout.splitlines()
        if rows == [str(child)]:
            break
        time.sleep(0.5)
    check("live query excludes sibling prefixes", rows == [str(child)])
    for url in ["smb://example.invalid/folder", "https://example.invalid/folder", (root / "absent").as_uri()]:
        check("unavailable or remote URL refused: " + url.split(":")[0], resolve(url).returncode == 1)
    localhost = folder.as_uri().replace("file://", "file://localhost")
    check("localhost file URL resolves", resolve(localhost).stdout.strip() == query)
    result = resolve("trash:/")
    check("Trash scope excludes metadata records", result.returncode == 0 and "/Trash/files" in result.stdout and "/Trash/info" not in result.stdout)

with tempfile.TemporaryDirectory(prefix="everywhere-launch-") as directory:
    root = Path(directory)
    marker = root / "arguments.json"
    executable = root / "everywhere"
    executable.write_text(
        "#!/usr/bin/python3\nimport sys,json,os\n"
        'open(os.environ["EVERYWHERE_LAUNCH_MARKER"], "w").write(json.dumps(sys.argv[1:]))\n'
    )
    executable.chmod(0o755)
    environment = ENV | {"PATH": directory + ":" + os.environ["PATH"], "EVERYWHERE_LAUNCH_MARKER": str(marker)}
    result = subprocess.run([str(HELPER), root.as_uri()], env=environment, capture_output=True, timeout=15)
    for attempt in range(20):
        if marker.exists():
            break
        time.sleep(0.05)
    arguments = json.loads(marker.read_text()) if marker.exists() else []
    check("launch requests a new tab with the resolved search", result.returncode == 0 and arguments == ["--new-tab", "--search", f'case:infolder:"{directory}"'])

print(json.dumps(checks, indent=2))
