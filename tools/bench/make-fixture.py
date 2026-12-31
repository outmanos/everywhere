#!/usr/bin/env python3
"""Makes the same kind of seeded tree as make-fixture.ps1, for Linux: names, extensions, sizes, dates and a folder for every few files in proportions like a
real disk's, so the queries in linux-bench.py have hits. File sizes are real (sparse: no disk is used for them) so size: queries
work, and nothing is read from the files. Everything goes under one folder.

    python3 tools/bench/make-fixture.py ~/bench/tree --files 400000
"""
import argparse
import math
import os
import random
import sys
import time
from concurrent.futures import ThreadPoolExecutor

WORDS = ("windows program files system abc node modules library document report photo video music "
         "backup test data config user "
         "local temp cache release debug source image lorem ipsum kernel driver network update setup readme notes invoice holiday "
         "project draft final old archive export import sample template theme icon font script build").split()
EXT = ["txt", "jpg", "png", "dll", "log", "exe", "pdf", "js", "json", "md", "gif", "mp3", "zip", "cpp", "h", ""]
WEIGHT = [20, 10, 8, 10, 8, 3, 5, 8, 5, 3, 3, 2, 3, 4, 2, 2]
TOP = ["Program Files", "Windows", "Users", "Documents", "Pictures", "Music", "Projects", "Backup", "Downloads", "Temp"]


def name(r, n):
    s = r.choice(WORDS)
    if r.randrange(3) == 0:
        s += "-" + r.choice(WORDS)
    if r.randrange(12) == 0:
        s = s[0].upper() + s[1:]  # some capitals, for case: and whole-word queries
    return s + ("_" if r.randrange(2) == 0 else "") + str(n)


def folders(root, seed, extra):
    r = random.Random(seed)
    dirs = []
    for t in TOP:
        dirs.append(os.path.join(root, t))
        for i in range(4 + r.randrange(6)):
            d1 = os.path.join(root, t, r.choice(WORDS) + ("" if i == 0 else "-" + str(i)))
            dirs.append(d1)
            for j in range(1 + r.randrange(4)):
                dirs.append(os.path.join(d1, r.choice(WORDS) + "-" + str(j)))
    dirs += [os.path.join(root, "Windows", "System32"), os.path.join(root, "Windows", "System32", "drivers"),
             os.path.join(root, "Projects", "app", "node_modules"), os.path.join(root, "Projects", "app", "node_modules", "left-pad"),
             os.path.join(root, "Projects", "web", "node_modules")]
    # A real disk has a folder for every few files and goes several levels down; the ones above are only the named ones the queries look for.
    named = list(dirs)
    for i in range(extra):
        parent = dirs[r.randrange(len(dirs))] if r.randrange(3) else named[r.randrange(len(named))]
        dirs.append(os.path.join(parent, r.choice(WORDS) + "_" + str(i)))
    for d in dirs:
        os.makedirs(d, exist_ok=True)
    return dirs


def make_files(args, dirs, thread, now):
    r = random.Random(args.seed * 1000 + thread)
    for i in range(thread, args.files, args.threads):
        d = dirs[r.randrange(len(dirs))]
        ext = r.choices(EXT, WEIGHT)[0]
        n = name(r, i)
        if i % 4000 == 7:
            n = "xylophone" + str(i)  # a rare word
        if ext == "dll" and r.randrange(3) == 0:
            n = "lib" + n  # for the regular expression ^lib.*\.dll$
        path = os.path.join(d, n + "." + ext if ext else n)
        size = 0 if r.randrange(10) == 0 else int(min(262144, math.exp(r.random() * math.log(262144))))
        if i < args.big:
            size = 11 * 1024 * 1024
        try:
            with open(path, "xb") as f:
                if size:
                    f.truncate(size)
            t = now - r.random() * 730 * 86400
            os.utime(path, (t, t))
        except FileExistsError:
            pass  # a name made twice: keep the first


def main():
    p = argparse.ArgumentParser()
    p.add_argument("root")
    p.add_argument("--files", type=int, default=400000)
    p.add_argument("--seed", type=int, default=1)
    p.add_argument("--big", type=int, default=12, help="files of about 11 MB, for size: queries")
    p.add_argument("--threads", type=int, default=8)
    p.add_argument("--folders", type=int, default=None, help="extra folders (default: one for every 6 files, as on a real disk)")
    args = p.parse_args()
    if os.path.exists(args.root):
        sys.exit(args.root + " exists; delete it first so every run starts from the same tree.")
    t0 = time.time()
    dirs = folders(args.root, args.seed, args.files // 6 if args.folders is None else args.folders)
    now = time.time()
    with ThreadPoolExecutor(args.threads) as pool:
        list(pool.map(lambda t: make_files(args, dirs, t, now), range(args.threads)))
    count = sum(len(files) for _, _, files in os.walk(args.root))
    print(f"{args.root}: {count} files made in {time.time() - t0:.1f} s")


if __name__ == "__main__":
    main()
