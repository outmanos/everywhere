# Interface translations

Select a language under **Tools → Options → General → Language** and click **Apply** or **OK**. The main window and Options update in the running app. **User Default** follows the system UI language, with US English as the fallback. The list shows **(User Default)** beside the effective language, lists every language Everything supports, and notes when a language's resources are not installed. The **Download** button opens the [releases page](https://github.com/outmanos/everywhere/releases) planned for the language resources; its tooltip is Everything's "Opens the download page for the language pack", translated from the language pack. US, Australian, and UK English are always available. Missing text falls back to English. Search syntax, shortcuts, saved command IDs, file names, and export headers stay portable across languages.

Build catalogs with Python 3.10+ and Qt Linguist's `lrelease`. To build the original Everywhere translations, run this from the repository root.

```sh
python3 gui/translations/build_catalogs.py --output target/gui/translations
```

The build fails when a text given to `I18n::text` lacks a language, and when a message of the status bar, a message box or a progress window does not go through `I18n::text` or `I18n::name` (`plain_messages.py`). Messages have no plural forms: write `Renamed: %1`, not `Renamed %1 files`.

To supplement them locally with matching labels from an Everything 1.5 language pack, supply your local `Everything.lng`, a saved copy of the string ID reference page, and the Everything license notice. The tool retains the notice next to the generated catalogs. Older packs may omit newer strings. Keep the source archive and catalogs containing imported labels local. [String ID reference](https://www.voidtools.com/forum/viewtopic.php?p=83057), [Everything license](https://www.voidtools.com/License.txt)

```sh
python3 gui/translations/build_catalogs.py \
  --pack /path/to/Everything.lng \
  --reference /path/to/localization-string-ids.html \
  --license /path/to/Everything-License.txt \
  --output target/gui/translations
```

Place the compiled `.qm` files in a `translations` directory beside the executable for a portable build, or under `everywhere/translations` in a platform data directory such as `~/.local/share` or `/usr/local/share` on Linux. Keep each file’s generated name.

## Contributing translations

The translations were drafted with AI and ship as drafts. `reviewed.json` lists, per locale, the English texts whose translation a fluent speaker has read; every other translation counts as drafted. Each catalog carries its list of drafted texts (under the key `Everywhere:drafted`), which **Tools > Options > General > Improve Translation...** shows with a link to a filled-in issue (`.github/ISSUE_TEMPLATE/translation.yml`). After changing the glossary or `reviewed.json`, run `python3 gui/translations/review_pages.py` to update the [status page](../../docs/translations/README.md).

Edit the glossary with the English UI text and locale code as keys. Add original translations or improve existing wording. Preserve placeholders such as `%1` and status format variables such as `$o`. Use `&` before a mnemonic letter where appropriate. [Translation glossary](everywhere.json)

Build the catalogs, select your language in Everywhere, and check the text and Alt access keys in the affected screens. Include the locale and the screens you checked in your pull request. [Contribution guide](../../CONTRIBUTING.md)
