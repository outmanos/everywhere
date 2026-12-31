#include "viewterms.h"

#include <QStringList>
#include <functional>

// Extern, not from a header: the window test declares this and adds the call.
void viewTermsTest(const std::function<void(bool, const char *)> &check);

namespace {
using namespace ViewTerms;

bool sameColumns(const QList<Column> &actual, const QList<Column> &expected) {
    if (actual.size() != expected.size()) return false;
    for (qsizetype i = 0; i < actual.size(); ++i) {
        if (actual[i].name != expected[i].name || actual[i].width != expected[i].width
            || actual[i].position != expected[i].position) return false;
    }
    return true;
}

bool sameSort(const QList<SortKey> &actual, const QList<SortKey> &expected) {
    if (actual.size() != expected.size()) return false;
    for (qsizetype i = 0; i < actual.size(); ++i) {
        if (actual[i].name != expected[i].name || actual[i].order != expected[i].order) return false;
    }
    return true;
}

Column col(const QString &name, int width = -1, int position = -1) {
    Column column;
    column.name = name;
    column.width = width;
    column.position = position;
    return column;
}

SortKey key(const QString &name, int order = 0) {
    SortKey sortKey;
    sortKey.name = name;
    sortKey.order = order;
    return sortKey;
}
} // namespace

void viewTermsTest(const std::function<void(bool, const char *)> &check) {
    // An empty search and a search with nothing to extract.
    {
        const Terms terms = extract(QString());
        check(terms.rest.isEmpty() && !terms.any(), "empty search gives an empty rest and no terms");
    }
    {
        const Terms terms = extract(QStringLiteral("foo bar"));
        check(terms.rest == QLatin1String("foo bar") && !terms.any(), "plain words stay in rest");
    }

    // sort:, its suffixes and the quoted form.
    {
        const Terms terms = extract(QStringLiteral("sort:extension;size-ascending;date-modified-descending"));
        check(sameSort(terms.sort, {key(QStringLiteral("extension")), key(QStringLiteral("size"), 1),
                                    key(QStringLiteral("date-modified"), -1)}),
              "sort: takes a list and strips -ascending and -descending");
        check(terms.rest.isEmpty() && terms.any(), "sort: is removed from rest and counts as a term");
    }
    {
        const Terms terms = extract(QStringLiteral("sort:\"date modified\""));
        check(sameSort(terms.sort, {key(QStringLiteral("date modified"))}), "sort: accepts a quoted value");
    }
    {
        const Terms terms = extract(QStringLiteral("SoRt:Size-AsCeNdInG"));
        check(sameSort(terms.sort, {key(QStringLiteral("Size"), 1)}),
              "function names and sort suffixes are case-insensitive while the name is kept as written");
    }
    {
        const Terms terms = extract(QStringLiteral("sort:\"date modified\";size"));
        check(sameSort(terms.sort, {key(QStringLiteral("date modified")), key(QStringLiteral("size"))}),
              "quoted items work inside a sort: list");
    }
    {
        const Terms terms = extract(QStringLiteral("sort:\"date modified\"-descending;\"name-ascending\""));
        check(sameSort(terms.sort, {key(QStringLiteral("date modified"), -1), key(QStringLiteral("name-ascending"))}),
              "a sort suffix outside quotes applies, while one inside quotes is part of the name");
    }

    // sort-ascending: and sort-descending:; the last one wins.
    {
        const Terms terms = extract(QStringLiteral("sort:size sort-ascending:"));
        check(terms.sortOrder == 1 && sameSort(terms.sort, {key(QStringLiteral("size"))}), "sort-ascending: sets the order");
    }
    {
        const Terms terms = extract(QStringLiteral("SORT:SIZE SORT-DESCENDING:"));
        check(terms.sortOrder == -1, "sort-descending: is case-insensitive");
    }
    {
        const Terms terms = extract(QStringLiteral("sort-ascending: sort-descending:"));
        check(terms.sortOrder == -1, "the last sort order wins");
    }

    // sort-mix: and no-sort-mix:.
    {
        const Terms terms = extract(QStringLiteral("sort-mix:"));
        check(terms.sortMix.has_value() && *terms.sortMix, "sort-mix: sets true");
    }
    {
        const Terms terms = extract(QStringLiteral("sort-mix: no-sort-mix:"));
        check(terms.sortMix.has_value() && !*terms.sortMix, "no-sort-mix: sets false and the last one wins");
    }

    // The four folders-first functions.
    {
        check(extract(QStringLiteral("folders-first:")).foldersFirst.value_or(-1) == 1, "folders-first: sets 1");
        check(extract(QStringLiteral("no-folders-first:")).foldersFirst.value_or(-1) == 0, "no-folders-first: sets 0");
        check(extract(QStringLiteral("folders-first-ascending:")).foldersFirst.value_or(-1) == 2,
              "folders-first-ascending: sets 2");
        check(extract(QStringLiteral("folders-first-descending:")).foldersFirst.value_or(-1) == 3,
              "folders-first-descending: sets 3");
        const Terms terms = extract(QStringLiteral("folders-first: no-folders-first: folders-first-descending:"));
        check(terms.foldersFirst.has_value() && *terms.foldersFirst == 3, "the last folders-first function wins");
        check(extract(QStringLiteral("ext:txt folders-first:")).rest == QLatin1String("ext:txt folders-first:"),
              "the folders-first functions stay in the search, for the service to place the folders");
    }

    // columns:, as a plain list and as JSON.
    {
        const Terms terms = extract(QStringLiteral("columns:name;\"date modified\";size"));
        check(terms.columns.has_value()
                  && sameColumns(*terms.columns, {col(QStringLiteral("name")), col(QStringLiteral("date modified")),
                                                  col(QStringLiteral("size"))}),
              "columns: takes a semicolon list and quoted names");
    }
    {
        const Terms terms = extract(QStringLiteral("columns:[{\"name\":\"Name\",\"width\":300},{\"name\":\"Date Modified\",\"width\":112}]"));
        check(terms.columns.has_value()
                  && sameColumns(*terms.columns, {col(QStringLiteral("Name"), 300), col(QStringLiteral("Date Modified"), 112)}),
              "columns: accepts a JSON array with names and widths, including a quoted space");
    }
    {
        const Terms terms = extract(QStringLiteral("columns:name columns:path"));
        check(terms.columns.has_value() && sameColumns(*terms.columns, {col(QStringLiteral("path"))}),
              "the last columns: wins");
    }

    // add-columns: and its aliases, including :<position> suffixes.
    {
        const Terms terms = extract(QStringLiteral(
            "addcol:length addcolumn:width;height add-column:file-signature:1 add-columns:\"crc32\":0"));
        check(sameColumns(terms.addColumns,
                          {col(QStringLiteral("length")), col(QStringLiteral("width")), col(QStringLiteral("height")),
                           col(QStringLiteral("file-signature"), -1, 1), col(QStringLiteral("crc32"), -1, 0)}),
              "add-columns: aliases accumulate and take :<position> suffixes");
    }
    {
        const Terms terms = extract(QStringLiteral("add-columns:[{\"name\":\"width\",\"width\":50},{\"name\":\"height\",\"width\":50}]"));
        check(sameColumns(terms.addColumns, {col(QStringLiteral("width"), 50), col(QStringLiteral("height"), 50)}),
              "add-columns: accepts a JSON array with names and widths");
    }

    // remove-columns: and its alias.
    {
        const Terms terms = extract(QStringLiteral("remove-column:size;date-modified"));
        check(terms.removeColumns == QStringList{QStringLiteral("size"), QStringLiteral("date-modified")},
              "remove-column: alias and list");
    }

    // details: and thumbnails:, the last view wins.
    {
        const Terms terms = extract(QStringLiteral("thumbnails:128"));
        check(terms.view.has_value() && *terms.view == 128, "thumbnails:128 sets the size");
    }
    {
        const Terms terms = extract(QStringLiteral("thumbnails:"));
        check(terms.view.has_value() && *terms.view == -1, "thumbnails: without a size sets -1");
    }
    {
        const Terms terms = extract(QStringLiteral("details:"));
        check(terms.view.has_value() && *terms.view == 0, "details: sets 0");
    }
    {
        const Terms terms = extract(QStringLiteral("thumbnails:128 details:"));
        check(terms.view.has_value() && *terms.view == 0, "a later details: wins over thumbnails:");
    }
    {
        const Terms terms = extract(QStringLiteral("details: thumbnails:256"));
        check(terms.view.has_value() && *terms.view == 256, "a later thumbnails: wins over details:");
    }

    // The boolean pairs, case-insensitively, with the last one winning.
    {
        const Terms terms = extract(QStringLiteral(
            "PREVIEW: NO-PREVIEW: ALTERNATE-ROW-COLOR: no-alternate-row-color: ON-TOP: no-on-top: "
            "FOLDERS-SIDEBAR: no-folders-sidebar: FILTERS-SIDEBAR: no-filters-sidebar: "
            "BOOKMARKS-SIDEBAR: no-bookmarks-sidebar:"));
        check(terms.preview.has_value() && !*terms.preview, "preview: and no-preview: set a boolean, last wins");
        check(terms.alternateRows.has_value() && !*terms.alternateRows, "alternate row color pair");
        check(terms.onTop.has_value() && !*terms.onTop, "on-top: pair");
        check(terms.foldersSidebar.has_value() && !*terms.foldersSidebar, "folders sidebar pair");
        check(terms.filtersSidebar.has_value() && !*terms.filtersSidebar, "filters sidebar pair");
        check(terms.bookmarksSidebar.has_value() && !*terms.bookmarksSidebar, "bookmarks sidebar pair");
        check(terms.rest.isEmpty(), "the boolean functions are all removed from rest");
    }

    // layout:, add-layout: and remove-layout:, with unknown items dropped.
    {
        const Terms terms = extract(QStringLiteral("layout:preview;folders;bogus;menu"));
        check(terms.layout.has_value()
                  && *terms.layout == QStringList{QStringLiteral("preview"), QStringLiteral("folders"), QStringLiteral("menu")},
              "layout: keeps the known items and drops the unknown ones");
    }
    {
        const Terms terms = extract(QStringLiteral("layout:"));
        check(terms.layout.has_value() && terms.layout->isEmpty() && terms.any(), "layout: with no value is an empty layout");
    }
    {
        const Terms terms = extract(QStringLiteral("LAYOUT:PREVIEW;STATUSBAR add-layout:folders;filters remove-layout:header;nope"));
        check(terms.layout.has_value()
                  && *terms.layout == QStringList{QStringLiteral("preview"), QStringLiteral("statusbar")},
              "layout items are case-insensitive");
        check(terms.addLayout == QStringList{QStringLiteral("folders"), QStringLiteral("filters")}, "add-layout: list");
        check(terms.removeLayout == QStringList{QStringLiteral("header")}, "remove-layout: list drops unknown items");
    }

    // Only top-level tokens count: quoted, inside < > and negated terms stay in rest untouched.
    {
        const Terms terms = extract(QStringLiteral("foo \"sort:size\" bar"));
        check(terms.rest == QLatin1String("foo \"sort:size\" bar") && terms.sort.isEmpty(),
              "a quoted sort: is left alone");
    }
    {
        const Terms terms = extract(QStringLiteral("foo <sort:size> bar"));
        check(terms.rest == QLatin1String("foo <sort:size> bar") && terms.sort.isEmpty(), "a < > sort: is left alone");
    }
    {
        const Terms terms = extract(QStringLiteral("foo <sort:size | name> bar"));
        check(terms.rest == QLatin1String("foo <sort:size | name> bar") && terms.sort.isEmpty(),
              "a sort: inside a < > group with spaces is left alone");
    }
    {
        const Terms terms = extract(QStringLiteral("foo !sort:size bar"));
        check(terms.rest == QLatin1String("foo !sort:size bar") && terms.sort.isEmpty(), "a negated sort: is left alone");
    }
    {
        const Terms terms = extract(QStringLiteral("foo !thumbnails:128 bar"));
        check(terms.rest == QLatin1String("foo !thumbnails:128 bar") && !terms.view.has_value(), "a negated thumbnails: is left alone");
    }

    // rest keeps the other words, joins with single spaces and trims.
    {
        const Terms terms = extract(QStringLiteral("  foo   sort:size   bar  "));
        check(terms.rest == QLatin1String("foo bar"), "rest joins the remaining words with single spaces and trims");
    }
    {
        const Terms terms = extract(QStringLiteral("alpha thumbnails:128 beta"));
        check(terms.rest == QLatin1String("alpha beta") && terms.view.has_value() && *terms.view == 128,
              "a valid term is removed from the middle of rest");
    }

    // A bad value stays in rest unchanged and sets nothing.
    {
        const Terms terms = extract(QStringLiteral("foo thumbnails:abc bar"));
        check(terms.rest == QLatin1String("foo thumbnails:abc bar") && !terms.view.has_value(),
              "a bad thumbnails: value stays in rest");
    }
    {
        const Terms terms = extract(QStringLiteral("sort:"));
        check(terms.rest == QLatin1String("sort:") && terms.sort.isEmpty(), "an empty sort: value stays in rest");
    }
    {
        const Terms terms = extract(QStringLiteral("preview:1"));
        check(terms.rest == QLatin1String("preview:1") && !terms.preview.has_value(), "a boolean with a value stays in rest");
    }
    {
        const Terms terms = extract(QStringLiteral("columns:[{\"name\":}]"));
        check(terms.rest == QLatin1String("columns:[{\"name\":}]") && !terms.columns.has_value(),
              "bad JSON columns stay in rest");
    }
    {
        const Terms terms = extract(QStringLiteral("folders-first:2"));
        check(terms.rest == QLatin1String("folders-first:2") && !terms.foldersFirst.has_value(),
              "folders-first: with a value stays in rest");
    }

    // any() is true only when a field other than rest is set.
    {
        const Terms terms = extract(QStringLiteral("sort:"));
        check(!terms.any(), "a rejected term does not make any() true");
    }
    {
        const Terms terms = extract(QStringLiteral("just words"));
        check(!terms.any(), "plain words do not make any() true");
    }
    {
        const Terms terms = extract(QStringLiteral("layout:"));
        check(terms.any(), "a set but empty layout makes any() true");
    }
}
