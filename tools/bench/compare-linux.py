#!/usr/bin/env python3
"""How long whole commands take, start to finish, to print every match, each on the same files: Everywhere, plocate, ripgrep,
fd, find and grep. Linux, no root needed; needs those programs, bwrap and what builds Everywhere (Rust).

    python3 tools/bench/compare-linux.py WORK_FOLDER > result.json

It builds es and the service, and makes a tree of 400,000 files in WORK_FOLDER when there is none (put it in /tmp if that is
in memory). SERVICE and ES in the environment name programs that are built already. The service is the one in the tests of
everywhered: the real one, but it reads only the folder it is given. Everything runs in a container, so an installed Everywhere
and its index have no part in it. Searches inside files are made in /usr/include."""
import json, os, pathlib, shutil, statistics, subprocess, sys, time

SEARCHES = {  # what is looked for: the command of each program, or None where it cannot ask that
    "A word in the name": (["windows"], ["-i", "-b", "windows"], ["-i", "windows"], ["-iname", "*windows*"], ["*windows*"]),
    "A rare word": (["xylophone"], ["-i", "-b", "xylophone"], ["-i", "xylophone"], ["-iname", "*xylophone*"], ["*xylophone*"]),
    "One file type": (["ext:dll"], ["-i", "--regex", r"\.dll$"], ["-i", "-e", "dll"], ["-iname", "*.dll"], ["*.dll"]),
    "Files over 10 MB": (["file:", "size:>10mb"], None, ["-t", "f", "-S", "+10mb"], ["-type", "f", "-size", "+10M"], None),
}
RUNS = 15
# Words looked for inside the files of /usr/include, another each time: Everywhere keeps what it found for a word it was asked before.
INSIDE = ["deprecated", "mutex", "overflow", "timeout", "checksum", "unicode", "allocator", "semaphore", "palette",
          "keyboard", "certificate", "bluetooth", "viewport", "histogram", "gradient", "polygon", "interrupt"]


def timed(commands):
    """The programs take turns, so that a computer that gets slower or faster meanwhile does so for all of them."""
    took, lines = {k: [] for k in commands}, {}
    for i in range(RUNS + 2):
        for name, command in commands.items():
            if command is None:
                continue
            begin = time.perf_counter()
            out = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
            if i >= 2:
                took[name].append((time.perf_counter() - begin) * 1000)
            if out.returncode not in (0, 1):
                sys.exit(f"{command}: {out.stderr.decode()}")
            lines[name] = out.stdout.count(b"\n")
    return {k: v and {"ms": round(statistics.median(v), 1), "min": round(min(v), 1), "max": round(max(v), 1), "results": lines[k]} or None for k, v in took.items()}


def contents():
    commands = {"everywhere": lambda w: ["/app/es", "-socket", "/tmp/sock2", "content:" + w], "ripgrep": lambda w: ["rg", "-uu", "-l", "-i", "-F", w, "/include"],
                "grep": lambda w: ["/usr/bin/grep", "-r", "-l", "-I", "-i", "-F", w, "/include"]}
    took, found = {k: [] for k in commands}, {k: [] for k in commands}
    for i, word in enumerate(INSIDE):
        for name, command in commands.items():
            begin = time.perf_counter()
            out = subprocess.run(command(word), stdout=subprocess.PIPE, stderr=subprocess.PIPE)
            if out.returncode not in (0, 1):
                sys.exit(f"{command(word)}: {out.stderr.decode()}")
            if i >= 2:
                took[name].append((time.perf_counter() - begin) * 1000)
            found[name].append(sorted(out.stdout.decode().splitlines()))
    for i, word in enumerate(INSIDE):
        lists = {k: found[k][i] for k in commands}
        if len({tuple(v) for v in lists.values()}) > 1:
            print(word, {k: len(v) for k, v in lists.items()}, "only Everywhere", sorted(set(lists["everywhere"]) - set(lists["ripgrep"]))[:3], "only ripgrep", sorted(set(lists["ripgrep"]) - set(lists["everywhere"]))[:3], file=sys.stderr)
    return {k: {"ms": round(statistics.median(took[k]), 1), "min": round(min(took[k]), 1), "max": round(max(took[k]), 1), "results": sum(map(len, found[k]))} for k in commands}


def serve(folder, socket):
    service = subprocess.Popen(["/app/service", "--ignored", "--exact", "service::tests::serve_a_folder"], stdout=open(socket + ".log", "wb"), stderr=subprocess.STDOUT,
                               env={**os.environ, "EVERYWHERE_SERVE": f"{folder}:{socket}"})
    while not os.path.exists(socket) or subprocess.run(["/app/es", "-socket", socket, "-n", "1", "a"], capture_output=True).returncode:
        time.sleep(0.2)
    return service


def inside():
    service = serve("/include", "/tmp/sock2")
    subprocess.run("/usr/bin/find /include -type f -exec cat {} + > /dev/null", shell=True)
    in_files = contents()
    print("inside files", {k: (v["ms"], v["results"]) for k, v in in_files.items()}, file=sys.stderr, flush=True)
    service.kill()
    service = serve("/tree", "/tmp/sock")
    begin = time.perf_counter()
    subprocess.run(["updatedb", "-l", "0", "-U", "/tree", "-o", "/tmp/db", "--config-file", "/dev/null", "--prunefs", "", "--prunepaths", "", "--prunenames", ""], check=True)
    result = {"plocate_database_s": round(time.perf_counter() - begin, 2), "runs": RUNS, "inside": in_files, "searches": {}}
    for name, (es, plocate, fd, find, rg) in SEARCHES.items():
        result["searches"][name] = timed({
            "everywhere": ["/app/es", "-socket", "/tmp/sock", *es],
            "plocate": plocate and ["plocate", "-d", "/tmp/db", *plocate],
            "fd": ["fd", "-HI", *fd, "/tree"] if fd[0] != "-t" and fd[1] != "-e" else ["fd", "-HI", *fd, ".", "/tree"],
            "find": ["/usr/bin/find", "/tree", *find],
            "ripgrep": rg and ["rg", "--files", "-uu", "--iglob", *rg, "/tree"]})
        print(name, {k: v and (v["ms"], v["results"]) for k, v in result["searches"][name].items()}, file=sys.stderr, flush=True)
    service.kill()
    json.dump(result, sys.stdout, indent=1)


def built(root):
    """es and the program with the tests of everywhered, as cargo names them."""
    subprocess.run(["cargo", "build", "--release", "-p", "es"], cwd=root, check=True, stdout=sys.stderr)
    out = subprocess.run(["cargo", "test", "--release", "-p", "everywhered", "--no-run", "--message-format=json"], cwd=root, check=True, stdout=subprocess.PIPE)
    made = [m for m in map(json.loads, out.stdout.splitlines()) if m.get("executable") and m["target"]["name"] == "everywhered" and m["profile"]["test"]]
    target = json.loads(subprocess.run(["cargo", "metadata", "--no-deps", "--format-version=1"], cwd=root, check=True, stdout=subprocess.PIPE).stdout)["target_directory"]
    return made[-1]["executable"], target + "/release/es"


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    here = pathlib.Path(__file__).resolve()
    fixture = here.parent / "make-fixture.py"
    given = os.environ.get("SERVICE"), os.environ.get("ES")
    service, es = (pathlib.Path(p).resolve() for p in (given if all(given) else built(here.parents[2])))
    tree = pathlib.Path(sys.argv[1]).resolve() / "tree"
    if not tree.exists():
        subprocess.run([sys.executable, fixture, tree], check=True, stdout=sys.stderr)
    binds = [x for a, b in {service: "/app/service", es: "/app/es", __file__: "/bench.py", tree: "/tree", "/usr/include": "/include"}.items()
             for x in ("--ro-bind", str(a), b)]
    os.execvp("bwrap", ["bwrap", "--unshare-all", "--die-with-parent", "--ro-bind", "/usr", "/usr", "--symlink", "usr/bin", "/bin", "--symlink", "usr/lib", "/lib",
                        "--symlink", "usr/lib", "/lib64", "--ro-bind", "/etc/ld.so.cache", "/etc/ld.so.cache", "--proc", "/proc", "--dev", "/dev", "--tmpfs", "/tmp", *binds,
                        "python3", "/bench.py", "inside"])


inside() if sys.argv[1:] == ["inside"] else main()
