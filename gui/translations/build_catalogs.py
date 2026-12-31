#!/usr/bin/env python3
"""Build local Qt catalogs from an Everything 1.5 language pack and E1's glossary."""
import argparse
import ast
import bz2
from collections import Counter, defaultdict
from html import unescape
import json
from locale import windows_locale
from pathlib import Path
import re
import shutil
from struct import unpack_from
import subprocess
import sys
import xml.etree.ElementTree as ET


ROOT = Path(__file__).resolve().parents[2]
LCID_OVERRIDES = {
    0x040A: "es_ES", 0x0492: "ckb_IQ", 0x0549: "ta_IN",
    0x081A: "sr_Latn_RS", 0x0C1A: "sr_Cyrl_RS", 0x7C92: "ku_Arab_IQ",
    0x0051: "bo_CN", 0x0845: "bn_BD",
}
ROW = re.compile(r"<tr[^>]*>\s*<td[^>]*>(.*?)</td>\s*<td[^>]*>(\d+)</td>\s*<td[^>]*>(.*?)</td>\s*</tr>", re.S)
LITERAL = r'("(?:[^"\\]|\\.)*")'
# A long text is written in parts, which the compiler puts together.
MARKED = re.compile(r"I18n::(?:text|name)\(((?:\s*" + LITERAL.replace("(", "(?:", 1) + r")+)")
CAPTION = re.compile(r"(?:add(?:Action|Menu)|new QAction)\(QStringLiteral\(" + LITERAL)
# What a screen reader says of a control.
SPOKEN = re.compile(r"setSpokenName\([^;]*;")
# A catalog's list of the texts drafted with AI (I18n::draftedTexts).
DRAFTED_KEY = "Everywhere:drafted"
PLACEHOLDER = re.compile(r"%L?[1-9]\d*|\$[a-z]")
PREFERRED_IDS = {
    "&File": (121,), "&Edit": (122,), "&View": (469,), "&Search": (123,),
    "&Index": (1988,), "Hist&ory": (1676,), "&Bookmarks": (651,),
    "&Tools": (124,), "&Help": (125,), "Options": (2407, 154),
    "Name": (101,), "Path": (102,), "Search": (3389, 98), "New Tab": (3538, 2393),
}
SPANISH_FALLBACKS = {
    "es_ES": ("es_MX", "es_VE"),
    "es_MX": ("es_ES", "es_VE"),
    "es_VE": ("es_MX", "es_ES"),
}
# These controls have the same meaning in both applications.
BRANDED_LABELS = {
    "&Start Everywhere on system startup": 191,
    "Show Search Everywhere folder context &menu item": 193,
    "Everywhere Ser&vice": 1047,
    "Search in Everywhere (New Window)": 2548,
    "Search in Everywhere (New Tab)": 2549,
    "Explore in Everywhere": 2269,
}


def decompress(data):
    decoder = bz2.BZ2Decompressor()
    result = decoder.decompress(data, max_length=16 * 1024 * 1024)
    if not decoder.eof:
        raise ValueError("Incomplete or oversized language block")
    return result, decoder.unused_data


def read_pack(path):
    limit = 16 * 1024 * 1024
    with path.open("rb") as source:
        data = source.read(limit + 1)
    if len(data) > limit or data[8:11] != b"BZh":
        raise ValueError("Expected an Everything 1.5 language pack")
    directory, payload = decompress(data[8:])
    count, = unpack_from("<I", directory)
    if count > 256:
        raise ValueError("Too many language records")
    offset = 4
    seen = set()
    for _ in range(count):
        lcid, start, size, length = unpack_from("<HIIB", directory, offset)
        offset += 11
        name = directory[offset:offset + length]
        offset += length
        if not name.endswith(b"\0") or start + size > len(payload):
            raise ValueError("Invalid language directory entry")
        locale = LCID_OVERRIDES.get(lcid, windows_locale.get(lcid))
        if not locale or locale in seen:
            raise ValueError(f"Unmapped or duplicate language ID {lcid:#x}")
        seen.add(locale)
        raw, unused = decompress(payload[start:start + size])
        _, strings = unpack_from("<II", raw)
        if unused or strings > len(raw) // 4:
            raise ValueError(f"Invalid string table for {locale}")
        at = 8
        entries = {}
        for index in range(strings):
            length, = unpack_from("<I", raw, at)
            at += 4
            value = raw[at:at + length]
            at += length
            if length:
                if len(value) != length or not value.endswith(b"\0"):
                    raise ValueError(f"Invalid string {index} for {locale}")
                entries[index] = value[:-1].decode("utf-8", errors="replace")
        # Older packs can carry additional records past their declared string count.
        yield locale, entries


def without_mnemonics(text):
    text = re.sub(r"\s*\(&[^()]\)$", "", text)
    return re.sub(r"(?<!&)&(?!&)", "", text)


def normalized(text):
    return without_mnemonics(text).strip().rstrip(":.…：").casefold()


def safe_label(text):
    return (0 < len(text.strip()) <= 110 and not re.search(r"[\x00-\x1f\x7f<>%$�]|\{\{|https?://", text)
            and any(ch.isalpha() for ch in text))


def spoken_strings():
    return {
        ast.literal_eval(value)
        for path in (ROOT / "gui/src").glob("*.[ch]*")
        for call in SPOKEN.findall(path.read_text())
        for value in re.findall(r"QStringLiteral\(" + LITERAL, call)
    }


def source_strings():
    directory = ROOT / "gui/src"
    strings = spoken_strings()
    for path in directory.glob("*.cpp"):
        strings.update(ast.literal_eval(f"({value})") for value in MARKED.findall(path.read_text()))
    # The window is split over several files (mainwindow.cpp first, then mainwindow_*.cpp and the panes).
    main_window = "\n".join(
        path.read_text()
        for path in [directory / "mainwindow.cpp", *sorted(directory.glob("mainwindow_*.cpp")), directory / "mainwindowpanes.cpp"]
        if path.exists()
    )
    # Static captions stay in English until command IDs and tooltips have been registered.
    menu_setup = main_window[main_window.index('addMenu(QStringLiteral("&File"))'):main_window.index("    registerCommands();")]
    strings.update(ast.literal_eval(value) for value in CAPTION.findall(menu_setup))
    for function in ("showSearchMenu", "showColumnMenu", "fillContextMenu"):
        start = main_window.index(f"void MainWindow::{function}(")
        body = main_window[start:main_window.index("\n}", start)]
        strings.update(ast.literal_eval(value).split("\t")[0] for value in re.findall(r"QStringLiteral\(" + LITERAL, body))
    properties = (directory / "resultmodel.cpp").read_text().split("titles[ColumnCount] = {", 1)[1].split("};", 1)[0]
    strings.update(ast.literal_eval(value) for value in re.findall(LITERAL, properties))
    for line in (directory / "propertycatalog.inc").read_text().splitlines():
        # The last one is the kinds of file that have the property, which only the program reads.
        strings.update(ast.literal_eval(value) for value in re.findall(r"QStringLiteral\(" + LITERAL, line) if "|" not in value and "/" not in value.partition(" ")[0])
    for path in ("indextips.inc", "optiontips.inc"):
        for line in (directory / path).read_text().splitlines():
            # The first one is the page or setting it is for.
            strings.update(ast.literal_eval(value) for value in re.findall(LITERAL, line)[1:])
    options = (directory / "appsettings.cpp").read_text()
    for label, tip in re.findall(r'\{"[^"]+", &Options::\w+, "[^"]+", ' + LITERAL + ", " + LITERAL, options):
        strings.update((ast.literal_eval(label), ast.literal_eval(tip)))
    return strings - {""}


def needs_translation(text):
    """False for what is written the same in every language: units, file systems, hashes, operators, words of the search language, codes and signs."""
    if re.fullmatch(r"(?:[KM]B|FAT|NTFS|ReFS|fat|ntfs|refs|MD5|CRC-\d+|SHA-\d+|SFV CRC-32|URL|JEDEC|IEC|AND|OR|NOT|AND > OR|OR > AND|AaBbYyZz|content:|dm|dc|da|daterun|ID)", text):
        return False
    if re.fullmatch(r"[a-z]+[A-Z]\w*", text):  # an object's name in the program
        return False
    return any(c.isalpha() for c in re.sub(r"<[^>]*>", "", PLACEHOLDER.sub("", text)))


def read_reference(path):
    exact = defaultdict(list)
    similar = defaultdict(list)
    for _, index, value in ROW.findall(path.read_text()):
        caption = unescape(re.sub(r"<[^>]*>", "", value)).strip()
        if safe_label(caption):
            record = (int(index), caption)
            exact[caption].append(record)
            similar[normalized(caption)].append(record)
    if (121, "&File") not in exact["&File"]:
        raise ValueError("Expected the Everything 1.5 Localization String IDs reference")
    return exact, similar


def align_label(source, original, translated):
    # Keep the source UI's mnemonic presence and punctuation. Locale mnemonic keys come from E0.
    if without_mnemonics(source) == source:
        translated = without_mnemonics(translated)
    punctuation = re.search(r"(?:\.{3}|…|:)$", source)
    original_punctuation = re.search(r"(?:\.{3}|…|:)$", original)
    if punctuation and not original_punctuation and not translated.endswith((":", "：", "...", "…")):
        translated += punctuation[0]
    if original_punctuation and not punctuation:
        translated = re.sub(r"(?:\.{3}|…|:|：)$", "", translated).rstrip()
    return translated


def import_label(source, entries, exact, similar):
    if not safe_label(source):
        return None
    if source in BRANDED_LABELS:
        original = source.replace("Everywhere", "Everything")
        index = BRANDED_LABELS[source]
        value = entries.get(index, "")
        if (index, original) in exact.get(original, ()) and safe_label(value) and "windows" not in value.casefold():
            return align_label(source, original, value.strip()).replace("Everything", "Everywhere")
    options = similar.get(normalized(source), ())
    for preferred in PREFERRED_IDS.get(source, ()):
        for index, original in options:
            value = entries.get(index, "").strip()
            if index == preferred and safe_label(value):
                translated = align_label(source, original, value)
                # Some E0 catalogs leave the cue banner in English alongside a translated Search label.
                if source != "Search" or translated != source:
                    return translated
    for choices in (exact.get(source, ()), options):
        candidates = []
        for index, original in choices:
            value = entries.get(index, "").strip()
            if safe_label(value):
                candidates.append(align_label(source, original, value))
        if candidates:
            # Leave ambiguous terms in English. Exact strings with consistent duplicate entries are common.
            winners = Counter(candidates).most_common(2)
            if len(winners) == 1 or winners[0][1] > winners[1][1]:
                return winners[0][0]
    return None


def write_catalog(output, locale, messages, lrelease):
    catalog = ET.Element("TS", version="2.1", language=locale, sourcelanguage="en_US")
    context = ET.SubElement(catalog, "context")
    ET.SubElement(context, "name").text = "Everywhere"
    for source, value in sorted(messages.items()):
        entry = ET.SubElement(context, "message")
        ET.SubElement(entry, "source").text = source
        ET.SubElement(entry, "translation").text = value
    ET.indent(catalog)
    ts = output / f"everywhere_{locale}.ts"
    ET.ElementTree(catalog).write(ts, encoding="utf-8", xml_declaration=True)
    subprocess.run([lrelease, "-silent", str(ts)], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--pack", type=Path, help="Optional local Everything.lng")
    parser.add_argument("--reference", type=Path, help="Saved Localization String IDs forum page")
    parser.add_argument("--license", type=Path, help="Everything's license notice")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--lrelease", default=shutil.which("lrelease6") or "lrelease")
    args = parser.parse_args()
    sources = source_strings()
    # -I leaves the script's own folder out of the path.
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    from plain_messages import found
    if plain := found():
        raise ValueError(f"Messages that are English in every language: {plain}")
    if any((args.pack, args.reference, args.license)) and not all((args.pack, args.reference, args.license)):
        parser.error("--pack, --reference and --license must be supplied together")
    exact, similar = read_reference(args.reference) if args.pack else ({}, {})
    glossary = json.loads((ROOT / "gui/translations/everywhere.json").read_text(encoding="utf-8"))
    reviewed = json.loads((ROOT / "gui/translations/reviewed.json").read_text(encoding="utf-8"))
    for source, translated in glossary.items():
        if source not in sources:
            raise ValueError(f"Glossary entry has no UI source: {source!r}")
        for locale, value in translated.items():
            if Counter(PLACEHOLDER.findall(source)) != Counter(PLACEHOLDER.findall(value)):
                raise ValueError(f"Placeholder mismatch in {locale}: {source!r}")
    languages = {locale for values in glossary.values() for locale in values if not locale.startswith("en_")}
    for source in sorted(filter(needs_translation, sources)):
        if missing := languages - glossary.get(source, {}).keys():
            raise ValueError(f"Text without a translation: {source!r} ({len(missing)} languages, {min(missing)} first)")

    packs = dict(read_pack(args.pack)) if args.pack else {}
    locales = set(packs) | {locale for values in glossary.values() for locale in values}
    args.output.mkdir(parents=True, exist_ok=True)
    if args.license:
        shutil.copyfile(args.license, args.output / "Everything-License.txt")
    for locale in sorted(locales):
        imported = {}
        # Try the regional catalog first, then a nearby Spanish variant for missing labels.
        for variant in (locale, *SPANISH_FALLBACKS.get(locale, ())):
            entries = packs.get(variant, {})
            if not entries:
                continue
            for source in sources - imported.keys():
                value = import_label(source, entries, exact, similar)
                if value and value != source:
                    imported[source] = value
        own = {source: values[locale] for source, values in glossary.items() if locale in values}
        # The texts drafted with AI and not yet reviewed, one per line, under a key of their own: the window lists them
        # (Options > General > Improve Translation...).
        drafted = sorted(set(own) - set(reviewed.get(locale, [])))
        marker = {DRAFTED_KEY: "\n".join(drafted)} if drafted else {}
        write_catalog(args.output, locale, imported | own | marker, args.lrelease)
        print(f"{locale}: {len(imported)} shared, {len(own)} E1, {sum(map(needs_translation, sources - imported.keys() - own.keys()))} English")


if __name__ == "__main__":
    main()
