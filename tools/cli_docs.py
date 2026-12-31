#!/usr/bin/env python3
"""Makes the manual pages and the shell completions of es, everywhere and everywhered from what the programs' own help
says, so that they cannot fall behind the switches.

    python3 tools/cli_docs.py --es target/release/es --gui target/gui/everywhere --service target/release/everywhered
    ... --check      writes nothing, and fails when a file is not what it would write

The results are committed (packaging/linux/man, packaging/linux/completions): installing needs no Python."""
import argparse, os, re, subprocess, sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SWITCH = re.compile(r"(?<![\w-])(--?[A-Za-z?][\w-]*\*?)(?:[ ]([A-Z][A-Z]*)\b)?")
FILES = {"FILE", "PATH", "FOLDER"}
# The window's switches for its own development.
OWN = re.compile(r"--(screenshot.*|dump-.*|selftest|windowtest|help|help-all)$")


def es_items(text):
    """The help's sections: [(title, [(switches as written, what they do)])]."""
    sections = []
    for line in text.split("\n"):
        if re.match(r"^[A-Z].*:$", line):
            sections.append((line[:-1], []))
        elif sections and (m := re.match(r"^  (\S.*?)(?: {2,}(\S.*))?$", line)):
            sections[-1][1].append([m[1], m[2] or ""])
        elif sections and sections[-1][1] and line.strip():
            item = sections[-1][1][-1]
            item[1] = (item[1] + " " + line.strip()).strip()
    return sections


def es_switches(sections):
    """{switch: (its value's name or "", what it does)}, and the columns that can be sorted by."""
    out, columns = {}, []
    for title, items in sections:
        if title.startswith(("Not done", "Examples")):
            continue
        for term, what in items:
            if not term.startswith("-"):
                continue
            found = [(s, a or "") for s, a in SWITCH.findall(term) if "COLUMN" not in s]
            for switch, value in found:
                out[switch] = (value, what or ("Show the column" if title.startswith("Columns") else ""))
            if title.startswith("Columns") and not what:
                columns += [s[1:] for s, _ in found]
    return out, columns


def gui_switches(text):
    """The same from the help Qt writes: the switches in one column, the words beside them wrapped in another."""
    out, now = [], None
    for line in text.split("\n")[text.split("\n").index("Options:") + 1:]:
        if m := re.match(r"^  (-\S.*?)(?: {2,}(\S.*))?$", line):
            now = [m[1], m[2] or ""]
            out.append(now)
        elif now and line.strip():
            now[1] = (now[1] + " " + line.strip()).strip()
    items = []
    for term, what in out:
        value = re.search(r"<(.*)>", term)
        names = re.findall(r"--?[\w?-]+", term.split("<")[0])
        if not any(OWN.match(n) for n in names):
            items.append((names, value[1] if value else "", what))
    return items


def roff(text):
    text = text.replace("\\", "\\e").replace("-", "\\-")
    return "\\&" + text if text[:1] in ".'" else text


def page(name, section, what, synopsis, body):
    out = [f'.\\" Made by tools/cli_docs.py from the program\'s own help.', f'.TH {name.upper()} {section} "" "Everywhere"', ".SH NAME", f"{name} \\- {roff(what)}",
           ".SH SYNOPSIS", f".B {name}", roff(synopsis)]
    return "\n".join(out + body) + "\n"


def items_roff(items):
    out = []
    for term, what in items:
        out += [".TP", f".B {roff(term)}", roff(what)] if what else [".PP", roff(term)]
    return out


def es_page(sections):
    body = [".SH DESCRIPTION", "Prints the files and folders the running Everywhere service finds for the search text, which uses Everything's search syntax."]
    body.append(".SH OPTIONS")
    for title, items in sections:
        if title == "Exit codes":
            continue
        if title == "Examples":
            body += [".SH EXAMPLES", ".nf"] + [roff(" ".join(i).strip()) for i in items] + [".fi"]
        else:
            body += [f".SS {roff(title)}"] + items_roff(items)
    for title, items in sections:
        if title == "Exit codes":
            body += [".SH EXIT STATUS"] + items_roff(items)
    return body + [".SH SEE ALSO", ".BR everywhere (1),", ".BR everywhered (8)"]


def gui_page(items):
    body = [".SH DESCRIPTION", "The window of Everywhere: finds files and folders by name as you type. The switches have Everything's names and may be written with one dash or two."]
    body += [".SH OPTIONS"] + items_roff([(", ".join(n) + (f" <{v}>" if v else ""), w) for n, v, w in items])
    return body + [".SH SEE ALSO", ".BR es (1),", ".BR everywhered (8)"]


def service_page(sections):
    body = [".SH DESCRIPTION", "Keeps the index of every file name on the machine, follows the changes, and answers the window and es, each account only with what it may see. systemd starts it as root; it opens the disks and then switches to an account of its own."]
    body += [".SH OPTIONS"]
    for _, items in sections:
        body += items_roff(items)
    body += [".SH FILES", ".TP", ".I /etc/everywhere/everywhered.conf", "The settings, with what each one does.", ".TP", ".I /etc/everywhere/secrets.conf",
             "The passwords of the HTTP and ETP servers, as hashes; read by root only.", ".TP", ".I /var/lib/everywhere", "The saved index.", ".TP", ".I /run/everywhere/everywhere.sock", "Where programs ask."]
    return body + [".SH SEE ALSO", ".BR es (1),", ".BR everywhere (1),", ".BR journalctl (1)"]


def short(text, most=70):
    """The first clause of a description, for one line in a shell."""
    text = re.split(r"[;:.(] ?(?=\s|\(|$)|\s\(", text)[0].strip()
    return text if len(text) <= most else text[: most - 3].rsplit(" ", 1)[0] + "..."


def completions(program, switches, columns):
    """bash, zsh and fish, for {switch: (value, what)}."""
    files = sorted(s for s, (v, _) in switches.items() if v.upper() in FILES or v == "filename")
    valued = sorted(s for s, (v, _) in switches.items() if v and s not in files and s != "-sort" and s != "--sort")
    sorts = [s for s in switches if s in ("-sort", "--sort")]
    head = "Made by tools/cli_docs.py from the program's own help."
    fn = f"_everywhere_{program}"
    bash = [f"# {head}", f"{fn}() {{", '    local cur=${COMP_WORDS[COMP_CWORD]} prev=${COMP_WORDS[COMP_CWORD-1]}', "    case $prev in"]
    if files:
        bash.append(f"        {'|'.join(files)}) compopt -o filenames; COMPREPLY=($(compgen -f -- \"$cur\")); return ;;")
    bash.append(f"        {'|'.join(sorts)}) COMPREPLY=($(compgen -W '{' '.join(columns)}' -- \"$cur\")); return ;;")
    bash.append(f"        {'|'.join(valued)}) return ;;")
    bash += ["    esac", "    if [[ $cur == -* ]]; then", f"        COMPREPLY=($(compgen -W '{' '.join(sorted(switches))}' -- \"$cur\"))", "    else",
             "        compopt -o filenames; COMPREPLY=($(compgen -f -- \"$cur\"))", "    fi", "}", f"complete -F {fn} {program}", ""]

    def word(text):
        return "'" + text.replace("'", "'\\''") + "'"

    zsh = [f"#compdef {program}", f"# {head}", "local -a switches", "switches=("]
    zsh += [f"  {word(s + ':' + short(w)) if short(w) else word(s)}" for s, (_, w) in sorted(switches.items())]
    zsh += [")", "case $words[CURRENT-1] in"]
    if files:
        zsh.append(f"  ({'|'.join(files)}) _files; return ;;")
    zsh += [f"  ({'|'.join(sorts)}) compadd -- {' '.join(columns)}; return ;;", f"  ({'|'.join(valued)}) return 1 ;;", "esac",
            "if [[ $PREFIX == -* ]]; then", "  _describe -o switch switches", "else", "  _files", "fi", ""]
    # Another program of that name may have left some (fish knows a shell called es).
    fish = [f"# {head}", f"complete -c {program} -e"]
    for s, (value, what) in sorted(switches.items()):
        flag = "-l" if s.startswith("--") else "-o"
        line = f"complete -c {program} {flag} {word(s.lstrip('-'))}"
        if s in sorts:
            line += f" -x -a {word(' '.join(columns))}"
        elif s in files:
            line += " -r -F"
        elif value:
            line += " -x"
        if short(what):
            line += f" -d {word(short(what))}"
        fish.append(line)
    return {f"{program}.bash": "\n".join(bash), f"_{program}": "\n".join(zsh), f"{program}.fish": "\n".join(fish) + "\n"}


def main():
    a = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    a.add_argument("--es", default="target/release/es")
    a.add_argument("--gui", default="target/gui/everywhere")
    a.add_argument("--service", default="target/release/everywhered")
    a.add_argument("--check", action="store_true")
    a = a.parse_args()

    def ask(program, switch):
        env = dict(os.environ, QT_QPA_PLATFORM="offscreen", LC_ALL="C.UTF-8")
        return subprocess.run([str(Path(program).resolve()), switch], env=env, check=True, capture_output=True, text=True).stdout

    es = es_items(ask(a.es, "-help"))
    gui = gui_switches(ask(a.gui, "--help"))
    service = es_items(ask(a.service, "--help"))
    switches, columns = es_switches(es)
    columns = ["path"] + [c for c in columns if c not in ("path-column", "full-path", "parent-file-id") and not re.match(r"md5|sha|crc", c)] + ["random"]
    # With one dash, as Everything writes them; the window reads both.
    window = {n[1:] if n.startswith("--") else n: (v, w) for names, v, w in gui for n in names}
    want = {
        "man/es.1": page("es", 1, "search files and folders by name", "[switches...] [search text]", es_page(es)),
        "man/everywhere.1": page("everywhere", 1, "file search window", "[switches...] [search text]", gui_page(gui)),
        "man/everywhered.8": page("everywhered", 8, "file search service", "[switches...]", service_page(service)),
    }
    for program, table in (("es", switches), ("everywhere", window)):
        want.update({f"completions/{name}": text for name, text in completions(program, table, columns).items()})
    base, stale = ROOT / "packaging/linux", []
    for name, text in want.items():
        path = base / name
        if path.exists() and path.read_text(encoding="utf-8") == text:
            continue
        stale.append(name)
        if not a.check:
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text, encoding="utf-8")
    if a.check and stale:
        sys.exit("out of date, run tools/cli_docs.py: " + ", ".join(stale))
    print("up to date" if not stale else "written: " + ", ".join(stale))


if __name__ == "__main__":
    main()
