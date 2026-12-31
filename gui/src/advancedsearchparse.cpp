#include "advancedsearch.h"
#include <QRegularExpression>

namespace AdvancedSearch {
namespace {
bool same(const Mods &a, const Mods &b) {
    return a.matchCase == b.matchCase && a.diacritics == b.diacritics && a.wholeWords == b.wholeWords && a.path == b.path;
}
bool simple(const QString &value) {
    static const QRegularExpression syntax(QStringLiteral("[\\s\\\"<>|:!]"));
    return !value.isEmpty() && !value.contains(syntax) && value != QLatin1String("AND") && value != QLatin1String("OR") && value != QLatin1String("NOT");
}
bool quoted(const QString &value, QString *text) {
    if (value.size() < 2 || !value.startsWith(QLatin1Char('"')) || !value.endsWith(QLatin1Char('"'))) return false;
    *text = value.mid(1, value.size() - 2);
    return !text->contains(QLatin1Char('"')) && *text == text->trimmed();
}
bool modifierBefore(const QString &query, int colon) {
    int start = colon;
    while (start > 0 && (query[start - 1].isLetter() || query[start - 1] == QLatin1Char('-'))) --start;
    const QString key = query.mid(start, colon - start).toLower().remove(QLatin1Char('-'));
    static const QStringList modifiers = QStringLiteral("case nocase diacritics nodiacritics path nopath matchpath nomatchpath wholeword ww nowholeword noww wholewords nowholewords wholefilename wfn whole nowholefilename nowfn wildcards nowildcards regex noregex prefix noprefix suffix nosuffix startwith nostartwith endwith noendwith nopunc nows ignorepunctuation ignorepunc punc punctuation noignorepunctuation noignorepunc ignorewhitespace noignorewhitespace dotall multiline ungreedy fastregex nofastregex").split(QLatin1Char(' '));
    return modifiers.contains(key);
}
// Keep grouping and quoted whitespace intact. Unscoped OR needs the original expression as one unit.
QStringList terms(const QString &query, bool *okay) {
    QStringList result;
    bool quote = false;
    int depth = 0, start = 0;
    for (int i = 0; i < query.size(); ++i) {
        const QChar c = query[i];
        if (c == QLatin1Char('"')) quote = !quote;
        if (quote) continue;
        const QChar previous = i > start ? query[i - 1] : QChar();
        if (c == QLatin1Char('<') && (i == start || previous.isSpace() || previous == QLatin1Char('!') || previous == QLatin1Char('<') || previous == QLatin1Char('|') || (previous == QLatin1Char(':') && modifierBefore(query, i - 1)))) ++depth;
        if (c == QLatin1Char('>') && depth && previous != QLatin1Char(':') && (i + 1 == query.size() || query[i + 1] != QLatin1Char('='))) --depth;
        if (!depth && c == QLatin1Char('|')) { *okay = false; return {}; }
        if (!depth && c.isSpace()) {
            if (i > start) result << query.mid(start, i - start);
            start = i + 1;
        }
    }
    *okay = !quote && depth == 0;
    if (query.size() > start) result << query.mid(start);
    return result;
}
bool append(Text *field, const QString &text, const Mods &mods) {
    if (!field->text.isEmpty() && !same(field->mods, mods)) return false;
    if (!field->text.isEmpty()) field->text += QLatin1Char(' ');
    field->text += text; field->mods = mods;
    return true;
}
bool bounds(QString value, Range *range, QString *fromUnit = nullptr, QString *toUnit = nullptr) {
    if (range->from >= 0 || range->to >= 0) return false;
    const bool minimum = value.startsWith(QLatin1String(">=")), maximum = value.startsWith(QLatin1String("<="));
    if (minimum || maximum) value.remove(0, 2);
    const QStringList pair = value.split(QStringLiteral(".."));
    if (pair.size() > 2 || ((minimum || maximum) && pair.size() != 1)) return false;
    static const QRegularExpression number(QStringLiteral("^([0-9]+)(B|KB|MB|GB|TB)?$"), QRegularExpression::CaseInsensitiveOption);
    auto parse = [&](const QString &part, qint64 *out, QString *unit) {
        const auto match = number.match(part);
        bool okay = false;
        const qint64 n = match.captured(1).toLongLong(&okay);
        if (!match.hasMatch() || !okay || (!unit && !match.captured(2).isEmpty())) return false;
        *out = n;
        if (unit) *unit = match.captured(2).isEmpty() ? QStringLiteral("B") : match.captured(2).toUpper();
        return true;
    };
    Range parsed;
    QString lo, hi;
    if (!parse(pair[0], &parsed.from, fromUnit ? &lo : nullptr)) return false;
    if (pair.size() == 2) {
        if (!parse(pair[1], &parsed.to, toUnit ? &hi : nullptr)) return false;
    } else if (maximum) { parsed.to = parsed.from; parsed.from = -1; hi = lo; }
    else if (!minimum) { parsed.to = parsed.from; hi = lo; }
    *range = parsed;
    if (fromUnit && parsed.from >= 0) *fromUnit = lo;
    if (toUnit && parsed.to >= 0) *toUnit = hi;
    return true;
}
bool extract(QString token, Fields *f) {
    Mods mods;
    if (token.startsWith(QLatin1Char('<')) && token.endsWith(QLatin1Char('>'))) token = token.mid(1, token.size() - 2);
    for (;;) {
        const int colon = token.indexOf(QLatin1Char(':'));
        if (colon < 0) break;
        const QString key = token.left(colon).toLower().remove(QLatin1Char('-'));
        if (key == QLatin1String("case")) mods.matchCase = true;
        else if (key == QLatin1String("diacritics")) mods.diacritics = true;
        else if (key == QLatin1String("ww") || key == QLatin1String("wholeword")) mods.wholeWords = true;
        else if (key == QLatin1String("path")) mods.path = true;
        else break;
        token.remove(0, colon + 1);
    }
    QString value;
    if (quoted(token, &value)) {
        if (!mods.matchCase && !mods.diacritics && !mods.wholeWords && value.endsWith(QLatin1Char('/')) && f->folder.isEmpty()) {
            f->folder = value; f->subfolders = true; return true;
        }
        if (!f->phrase.text.isEmpty()) return false;
        f->phrase = {value, mods}; return true;
    }
    QString group = token;
    if (group.startsWith(QLatin1Char('<')) && group.endsWith(QLatin1Char('>'))) group = group.mid(1, group.size() - 2);
    if (group.contains(QLatin1Char('|'))) {
        const auto words = group.split(QLatin1Char('|'));
        QStringList clean;
        for (const auto &word : words) { if (!simple(word.trimmed())) return false; clean << word.trimmed(); }
        if (!f->anyWords.text.isEmpty()) return false;
        f->anyWords = {clean.join(QLatin1Char(' ')), mods}; return true;
    }
    if (token.startsWith(QLatin1Char('!')) && simple(token.mid(1))) return append(&f->noneWords, token.mid(1), mods);
    if (simple(token)) return append(&f->allWords, token, mods);
    if (token.contains(QLatin1Char(' ')) && !token.contains(QLatin1Char(':'))) {
        for (const auto &word : token.split(QLatin1Char(' '), Qt::SkipEmptyParts)) if (!simple(word)) return false;
        return append(&f->allWords, token, mods);
    }
    const int colon = token.indexOf(QLatin1Char(':'));
    if (colon < 1) return false;
    const QString key = token.left(colon).toLower().remove(QLatin1Char('-'));
    value = token.mid(colon + 1);
    if (value.startsWith(QLatin1Char('"'))) { QString decoded; if (!quoted(value, &decoded)) return false; value = decoded; }
    if (value.isEmpty()) return false;
    // These fields only expose the modifiers represented by their native controls.
    auto text = [&](Text *field, bool diacritics, bool whole) {
        if (!field->text.isEmpty() || mods.path || (mods.diacritics && !diacritics) || (mods.wholeWords && !whole)) return false;
        *field = {value, mods}; return true;
    };
    if (key == QLatin1String("content") || key == QLatin1String("utf8content") || key == QLatin1String("utf16content") || key == QLatin1String("utf16becontent") || key == QLatin1String("ansicontent")) {
        if (!text(&f->content, true, true)) return false;
        f->contentType = QStringList{QStringLiteral("content"), QStringLiteral("utf8content"), QStringLiteral("utf16content"), QStringLiteral("utf16becontent"), QStringLiteral("ansicontent")}.indexOf(key);
        return true;
    }
    if (key == QLatin1String("ext")) {
        static const QRegularExpression unsafe(QStringLiteral("[.\\s]"));
        return !value.contains(unsafe) && text(&f->extension, false, false);
    }
    if (key == QLatin1String("regex")) return !value.contains(QLatin1Char('<')) && !value.contains(QLatin1Char('>')) && text(&f->regex, false, false);
    if (key == QLatin1String("includefilelist")) return text(&f->includeFileList, false, false);
    if (key == QLatin1String("child")) return text(&f->child, true, true);
    if (key == QLatin1String("filelistfilename") || key == QLatin1String("filelistname")) return text(&f->fileListName, true, true);
    const bool plain = !mods.matchCase && !mods.diacritics && !mods.wholeWords && !mods.path;
    if (key == QLatin1String("parent") && plain && f->folder.isEmpty()) { f->folder = value; f->subfolders = false; return true; }
    if ((key == QLatin1String("len") || key == QLatin1String("namelength")) && !mods.matchCase && !mods.diacritics && !mods.wholeWords) {
        if (!bounds(value, &f->nameLength)) return false;
        f->nameLengthIncludePath = mods.path; return true;
    }
    if (!plain) return false;
    if (key == QLatin1String("size")) return bounds(value, &f->size, &f->sizeFromUnit, &f->sizeToUnit);
    if (key == QLatin1String("depth")) return bounds(value, &f->depth);
    if (key == QLatin1String("runcount")) return bounds(value, &f->runCount);
    if (key == QLatin1String("childcount")) return bounds(value, &f->childCount);
    if (key == QLatin1String("childfilecount")) return bounds(value, &f->childFileCount);
    if (key == QLatin1String("childfoldercount")) return bounds(value, &f->childFolderCount);
    if ((key == QLatin1String("attrib") || key == QLatin1String("attributes")) && f->attributes.isEmpty()) {
        static const QRegularExpression letters(QStringLiteral("^[ACDEHINOPRLSTU]+$"));
        if (!letters.match(value.toUpper()).hasMatch()) return false;
        f->attributes = value.toUpper(); return true;
    }
    if (key == QLatin1String("dupe") && f->duplicated.isEmpty()) {
        const QStringList names = value.split(QLatin1Char(';'));
        for (const QString &name : names) if (!QStringList{QStringLiteral("name"), QStringLiteral("size"), QStringLiteral("dm"), QStringLiteral("dc"), QStringLiteral("da"), QStringLiteral("attributes")}.contains(name)) return false;
        f->duplicated = names; return true;
    }
    return false;
}
}
Fields parse(const QString &query) {
    Fields fields;
    bool okay = true;
    const QStringList words = terms(query, &okay);
    for (const QString &word : words) if (word == QLatin1String("AND") || word == QLatin1String("OR") || word == QLatin1String("NOT") || (word.endsWith(QLatin1Char(':')) && typeTerms().indexOf(word.toLower()) < 1)) okay = false;
    if (!okay) { fields.additional = query; fields.groupAdditional = true; return fields; }
    QStringList remainder;
    for (const QString &word : words) {
        const int type = static_cast<int>(typeTerms().indexOf(word.toLower()));
        if (type > 0 && fields.type == 0) fields.type = type;
        else if (type > 0 || !extract(word, &fields)) remainder << word;
    }
    fields.additional = remainder.join(QLatin1Char(' '));
    return fields;
}
}
