#!/usr/bin/env python3
"""Messages that would be shown in English in every language (#439): the texts in calls that write to the status bar or open a
message box, when they do not go through I18n::text. Prints them and fails when there are any."""
import pathlib, re, sys

SOURCES = pathlib.Path(__file__).resolve().parent.parent / "src"
CALL = re.compile(r"\b(?:setStatus|showMessage|showFailure|QMessageBox::(?:information|warning|critical|question|about))\(|\b(?:QMessageBox|LongAction) \w+\(")
# Names that are the same in every language. (The commands of `es` that a page of Options shows are left out below.)
PLAIN = {"Everywhere", "lp", "lpr (CUPS)", "pkexec (polkit)", "releases", "zfs"}


def call(text, start):
    """The call from its opening parenthesis to the closing one, strings and all."""
    depth, at = 0, start
    while at < len(text):
        c = text[at]
        if c == '"':
            at += 1
            while text[at] != '"': at += 2 if text[at] == "\\" else 1
        elif c == "'": at = text.index("'", at + 2)
        elif c == "(": depth += 1
        elif c == ")":
            depth -= 1
            if not depth: return text[start:at + 1]
        at += 1
    return text[start:]


def without_translated(code):
    while found := re.search(r"I18n::(?:text|name)\(", code):
        inner = call(code, found.end() - 1)
        code = code[:found.start()] + "0" + code[found.end() - 1 + len(inner):]
    return code


def found():
    out = []
    for path in sorted(SOURCES.glob("*.cpp")):
        text = path.read_text(encoding="utf-8")
        for m in CALL.finditer(text):
            line = text.count("\n", 0, m.start()) + 1
            code = without_translated(call(text, m.end() - 1))
            code = re.sub(r"\[[^\]]*\](?:\([^)]*\))? *\{.*\}", "", code, flags=re.S)  # a function given along
            for words in re.findall(r'"((?:[^"\\]|\\.)*)"', code):
                if re.search(r"[A-Za-z]{2}", re.sub(r"%\w|\\.", "", words)) and words not in PLAIN and not words.startswith(("View settings:\\nes ", "\\nGPL-3.0")): out.append((path.name, line, words))
    return out


if __name__ == "__main__":
    plain = found()
    for name, line, words in plain: print(f"{name}:{line}: {words}")
    print(f"{len(plain)} texts in messages are not translated" if plain else "ok: every message goes through the translations")
    sys.exit(bool(plain))
