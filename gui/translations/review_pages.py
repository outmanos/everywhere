#!/usr/bin/env python3
"""Write docs/translations/README.md: per language, how much is drafted with AI, reviewed and still in English, with a
link that opens a translation issue for that language (the window links each drafted text to its own issue).

A translation is AI-drafted until a fluent speaker has read it: reviewed.json lists, per locale, the English texts whose
translation was reviewed. Run from anywhere: python3 gui/translations/review_pages.py
"""
import json
from pathlib import Path
import re
import sys
from urllib.parse import quote

sys.path.insert(0, str(Path(__file__).resolve().parent))
from build_catalogs import ROOT, source_strings  # noqa: E402

REPO = "https://github.com/outmanos/everywhere"
OUT = ROOT / "docs/translations"


def languages():
    """(code, native name) in the order of the window's Language list, US English left out."""
    text = (ROOT / "gui/src/i18n.h").read_text(encoding="utf-8")
    pairs = re.findall(r'\{"([a-z]{2,3}(?:_[A-Za-z0-9]+)+)", "([^"]+)"\}', text)
    return [(code, name) for code, name in pairs if code != "en_US"]


def main():
    sources = sorted(source_strings(), key=str.casefold)
    glossary = json.loads((ROOT / "gui/translations/everywhere.json").read_text(encoding="utf-8"))
    reviewed = json.loads((ROOT / "gui/translations/reviewed.json").read_text(encoding="utf-8"))
    OUT.mkdir(parents=True, exist_ok=True)
    lines = ["# Translations", "",
             "Everywhere's translations were drafted with AI and are shipped so that everyone can use Everywhere in their "
             "own language. Help make them right: in Everywhere, open **Tools > Options > General**, choose your language "
             "and click **Improve Translation...**. It lists the drafted text; pick one and click **Suggest Better "
             "Wording...** to open an issue that is already filled in. Or open one here from your language's link.", "",
             "Text not translated yet shows in English. [How translations work](../../gui/translations/README.md)", "",
             f"{len(sources)} texts in all. This page is written by `gui/translations/review_pages.py`.", "",
             "| Language | Drafted with AI | Reviewed | Still in English | |", "|---|---|---|---|---|"]
    for code, name in languages():
        done = set(reviewed.get(code, []))
        translated = [s for s in sources if code in glossary.get(s, {})]
        ok = sum(1 for s in translated if s in done)
        link = f"{REPO}/issues/new?template=translation.yml&title={quote('[Translation] ' + code + ': ', safe='')}&language={code}"
        lines.append(f"| {name} ({code}) | {len(translated) - ok} | {ok} | {len(sources) - len(translated)} | [Suggest]({link}) |")
    (OUT / "README.md").write_text("\n".join(lines) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
