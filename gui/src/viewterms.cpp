#include "viewterms.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>

namespace ViewTerms {
namespace {

struct Token {
    QString text;
    bool topLevel = false;
};

// Split on whitespace outside double quotes. A token is not top level when it starts inside a
// < > group, after a leading ! or with a quote. Group depth only changes outside quotes.
QList<Token> tokenize(const QString &search) {
    QList<Token> result;
    bool quoted = false;
    int groupDepth = 0;
    qsizetype start = -1;
    int startDepth = 0;
    auto flush = [&](qsizetype end) {
        if (start < 0) return;
        Token token;
        token.text = search.mid(start, end - start);
        token.topLevel = startDepth == 0 && !token.text.startsWith(QLatin1Char('!')) && !token.text.startsWith(QLatin1Char('"'));
        result.append(token);
        start = -1;
    };
    for (qsizetype i = 0; i < search.size(); ++i) {
        const QChar c = search.at(i);
        if (c == QLatin1Char('"')) {
            if (start < 0) { start = i; startDepth = groupDepth; }
            quoted = !quoted;
            continue;
        }
        if (quoted) continue;
        if (c.isSpace()) { flush(i); continue; }
        if (start < 0) { start = i; startDepth = groupDepth; }
        if (c == QLatin1Char('<')) {
            const QChar previous = i > 0 ? search.at(i - 1) : QChar();
            if (i == start || previous.isSpace() || previous == QLatin1Char('!') || previous == QLatin1Char('<')
                || previous == QLatin1Char('|') || previous == QLatin1Char('(')) ++groupDepth;
        } else if (c == QLatin1Char('>') && groupDepth > 0) {
            const QChar previous = i > 0 ? search.at(i - 1) : QChar();
            const QChar next = i + 1 < search.size() ? search.at(i + 1) : QChar();
            if (previous != QLatin1Char(':') && next != QLatin1Char('=')) --groupDepth;
        }
    }
    flush(search.size());
    return result;
}

bool decode(const QString &raw, QString *value) {
    QString text = raw.trimmed();
    if (text.startsWith(QLatin1Char('"'))) {
        if (text.size() < 2 || !text.endsWith(QLatin1Char('"'))) return false;
        text = text.mid(1, text.size() - 2);
    }
    *value = text;
    return true;
}

QStringList splitList(const QString &value) {
    QStringList result;
    bool quoted = false;
    qsizetype start = 0;
    for (qsizetype i = 0; i < value.size(); ++i) {
        const QChar c = value.at(i);
        if (c == QLatin1Char('"')) quoted = !quoted;
        else if (c == QLatin1Char(';') && !quoted) {
            result.append(value.mid(start, i - start));
            start = i + 1;
        }
    }
    result.append(value.mid(start));
    return result;
}

bool digits(const QString &text, int *number) {
    if (text.isEmpty()) return false;
    qlonglong value = 0;
    for (const QChar c : text) {
        if (c < QLatin1Char('0') || c > QLatin1Char('9')) return false;
        value = value * 10 + (c.unicode() - '0');
        if (value > 2147483647) return false;
    }
    *number = static_cast<int>(value);
    return true;
}

// A suffix that follows a closing quote belongs to the item; one inside quotes is part of the name.
bool suffixOutsideQuotes(const QString &text, const QString &suffix) {
    if (!text.endsWith(suffix, Qt::CaseInsensitive)) return false;
    const qsizetype start = text.size() - suffix.size();
    bool quoted = false;
    for (qsizetype i = 0; i < start; ++i) {
        if (text.at(i) == QLatin1Char('"')) quoted = !quoted;
    }
    return !quoted;
}

bool parseSort(const QString &value, QList<SortKey> *keys) {
    QList<SortKey> parsed;
    for (const QString &raw : splitList(value)) {
        QString item = raw.trimmed();
        if (item.isEmpty()) continue;
        int order = 0;
        if (suffixOutsideQuotes(item, QLatin1String("-ascending"))) {
            item.chop(10);
            order = 1;
        } else if (suffixOutsideQuotes(item, QLatin1String("-descending"))) {
            item.chop(11);
            order = -1;
        }
        QString name;
        if (!decode(item, &name) || name.isEmpty()) return false;
        SortKey key;
        key.name = name;
        key.order = order;
        parsed.append(key);
    }
    if (parsed.isEmpty()) return false;
    *keys = parsed;
    return true;
}

bool parseNames(const QString &value, QList<Column> *columns) {
    QList<Column> parsed;
    for (const QString &raw : splitList(value)) {
        if (raw.trimmed().isEmpty()) continue;
        QString name;
        if (!decode(raw, &name) || name.isEmpty()) return false;
        Column column;
        column.name = name;
        parsed.append(column);
    }
    if (parsed.isEmpty()) return false;
    *columns = parsed;
    return true;
}

bool parseAddColumn(const QString &raw, Column *column) {
    const QString item = raw.trimmed();
    if (item.isEmpty()) return false;
    qsizetype suffix = -1;
    int position = -1;
    bool quoted = false;
    for (qsizetype i = 0; i < item.size(); ++i) {
        const QChar c = item.at(i);
        if (c == QLatin1Char('"')) { quoted = !quoted; continue; }
        if (quoted || c != QLatin1Char(':')) continue;
        int parsed = 0;
        if (digits(item.mid(i + 1), &parsed)) {
            suffix = i;
            position = parsed;
        }
    }
    QString name;
    if (!decode(suffix >= 0 ? item.left(suffix) : item, &name) || name.isEmpty()) return false;
    column->name = name;
    column->position = position;
    return true;
}

bool parseAddColumns(const QString &value, QList<Column> *columns) {
    QList<Column> parsed;
    for (const QString &raw : splitList(value)) {
        if (raw.trimmed().isEmpty()) continue;
        Column column;
        if (!parseAddColumn(raw, &column)) return false;
        parsed.append(column);
    }
    if (parsed.isEmpty()) return false;
    *columns = parsed;
    return true;
}

bool jsonColumns(const QString &value, QList<Column> *columns) {
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(value.toUtf8(), &error);
    if (error.error != QJsonParseError::NoError || !document.isArray()) return false;
    QList<Column> parsed;
    for (const QJsonValue &entry : document.array()) {
        if (!entry.isObject()) return false;
        const QJsonObject object = entry.toObject();
        const QJsonValue name = object.value(QStringLiteral("name"));
        if (!name.isString() || name.toString().isEmpty()) return false;
        Column column;
        column.name = name.toString();
        const QJsonValue width = object.value(QStringLiteral("width"));
        if (!width.isUndefined()) {
            if (!width.isDouble()) return false;
            column.width = width.toInt();
        }
        parsed.append(column);
    }
    *columns = parsed;
    return true;
}

bool parseColumns(const QString &value, bool positions, QList<Column> *columns) {
    const QString text = value.trimmed();
    if (text.startsWith(QLatin1Char('['))) return jsonColumns(text, columns);
    return positions ? parseAddColumns(text, columns) : parseNames(text, columns);
}

bool parseStringList(const QString &value, QStringList *names) {
    QStringList parsed;
    for (const QString &raw : splitList(value)) {
        if (raw.trimmed().isEmpty()) continue;
        QString name;
        if (!decode(raw, &name) || name.isEmpty()) return false;
        parsed.append(name);
    }
    if (parsed.isEmpty()) return false;
    *names = parsed;
    return true;
}

bool parseLayout(const QString &value, QStringList *items) {
    static const QStringList allowed = QStringLiteral("preview folders filters filterbar menu fullscreen-menu statusbar header").split(QLatin1Char(' '));
    QStringList parsed;
    for (const QString &raw : splitList(value)) {
        QString item;
        if (!decode(raw, &item)) return false;
        if (item.isEmpty()) continue;
        item = item.toLower();
        if (allowed.contains(item)) parsed.append(item);
    }
    *items = parsed;
    return true;
}

} // namespace

Terms extract(const QString &search) {
    Terms terms;
    QStringList rest;
    for (const Token &token : tokenize(search)) {
        if (!token.topLevel) { rest.append(token.text); continue; }
        const qsizetype colon = token.text.indexOf(QLatin1Char(':'));
        if (colon <= 0) { rest.append(token.text); continue; }
        const QString name = token.text.left(colon).toLower();
        const QString value = token.text.mid(colon + 1);
        auto keep = [&]() { rest.append(token.text); };

        if (name == QLatin1String("sort")) {
            QList<SortKey> keys;
            if (parseSort(value, &keys)) terms.sort = keys; else keep();
        } else if (name == QLatin1String("sort-ascending") || name == QLatin1String("sort-descending")) {
            if (value.isEmpty()) terms.sortOrder = name == QLatin1String("sort-ascending") ? 1 : -1;
            else keep();
        } else if (name == QLatin1String("sort-mix") || name == QLatin1String("no-sort-mix")) {
            if (value.isEmpty()) terms.sortMix = name == QLatin1String("sort-mix");
            else keep();
        } else if (name == QLatin1String("folders-first") || name == QLatin1String("no-folders-first")
                   || name == QLatin1String("folders-first-ascending") || name == QLatin1String("folders-first-descending")) {
            // They stay in the search: the service puts the folders where they say (Everywhere's engine reads them).
            keep();
            if (!value.isEmpty()) continue;
            else if (name == QLatin1String("folders-first")) terms.foldersFirst = 1;
            else if (name == QLatin1String("no-folders-first")) terms.foldersFirst = 0;
            else if (name == QLatin1String("folders-first-ascending")) terms.foldersFirst = 2;
            else terms.foldersFirst = 3;
        } else if (name == QLatin1String("columns")) {
            QList<Column> columns;
            if (parseColumns(value, false, &columns)) terms.columns = columns; else keep();
        } else if (name == QLatin1String("add-columns") || name == QLatin1String("addcol")
                   || name == QLatin1String("addcolumn") || name == QLatin1String("add-column")) {
            QList<Column> columns;
            if (parseColumns(value, true, &columns)) terms.addColumns.append(columns); else keep();
        } else if (name == QLatin1String("remove-columns") || name == QLatin1String("remove-column")) {
            QStringList columns;
            if (parseStringList(value, &columns)) terms.removeColumns.append(columns); else keep();
        } else if (name == QLatin1String("details")) {
            if (value.isEmpty()) terms.view = 0; else keep();
        } else if (name == QLatin1String("thumbnails")) {
            if (value.isEmpty()) terms.view = -1;
            else {
                QString text;
                int size = 0;
                if (decode(value, &text) && digits(text, &size)) terms.view = size; else keep();
            }
        } else if (name == QLatin1String("preview") || name == QLatin1String("no-preview")) {
            if (value.isEmpty()) terms.preview = name == QLatin1String("preview"); else keep();
        } else if (name == QLatin1String("alternate-row-color") || name == QLatin1String("no-alternate-row-color")) {
            if (value.isEmpty()) terms.alternateRows = name == QLatin1String("alternate-row-color"); else keep();
        } else if (name == QLatin1String("on-top") || name == QLatin1String("no-on-top")) {
            if (value.isEmpty()) terms.onTop = name == QLatin1String("on-top"); else keep();
        } else if (name == QLatin1String("folders-sidebar") || name == QLatin1String("no-folders-sidebar")) {
            if (value.isEmpty()) terms.foldersSidebar = name == QLatin1String("folders-sidebar"); else keep();
        } else if (name == QLatin1String("filters-sidebar") || name == QLatin1String("no-filters-sidebar")) {
            if (value.isEmpty()) terms.filtersSidebar = name == QLatin1String("filters-sidebar"); else keep();
        } else if (name == QLatin1String("bookmarks-sidebar") || name == QLatin1String("no-bookmarks-sidebar")) {
            if (value.isEmpty()) terms.bookmarksSidebar = name == QLatin1String("bookmarks-sidebar"); else keep();
        } else if (name == QLatin1String("layout") || name == QLatin1String("add-layout") || name == QLatin1String("remove-layout")) {
            QStringList items;
            if (!parseLayout(value, &items)) { keep(); continue; }
            if (name == QLatin1String("layout")) terms.layout = items;
            else if (name == QLatin1String("add-layout")) terms.addLayout.append(items);
            else terms.removeLayout.append(items);
        } else {
            keep();
        }
    }
    // A search without these terms goes on exactly as typed (its spacing included).
    terms.rest = terms.any() ? rest.join(QLatin1Char(' ')) : search;
    return terms;
}

bool Terms::any() const {
    return !sort.isEmpty() || sortOrder != 0 || sortMix.has_value() || foldersFirst.has_value()
        || columns.has_value() || !addColumns.isEmpty() || !removeColumns.isEmpty()
        || view.has_value() || preview.has_value() || alternateRows.has_value() || onTop.has_value()
        || foldersSidebar.has_value() || filtersSidebar.has_value() || bookmarksSidebar.has_value()
        || layout.has_value() || !addLayout.isEmpty() || !removeLayout.isEmpty();
}

} // namespace ViewTerms
