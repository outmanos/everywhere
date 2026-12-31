#include "marks.h"
#include "appsettings.h"
#include <QHash>
#include <QSet>
#include <algorithm>

namespace Marks {
namespace {

struct Mods {
    bool matchCase = false, path = false, word = false, regex = false, diacritics = false, prefix = false, suffix = false, start = false, end = false, whole = false;
    bool wildcards = true, wholePattern = false, hidden = false, ignored = false;
};

// A letter that is written as others without its accents (`letter()` in fold.rs).
QString unaccented(QChar c) {
    static const QHash<char16_t, QString> letters = {
        {u'\u00df', QStringLiteral("ss")}, {u'\u1e9e', QStringLiteral("SS")}, {u'\u00e6', QStringLiteral("ae")}, {u'\u00c6', QStringLiteral("AE")},
        {u'\u0153', QStringLiteral("oe")}, {u'\u0152', QStringLiteral("OE")}, {u'\u00f8', QStringLiteral("o")},  {u'\u00d8', QStringLiteral("O")},
        {u'\u0142', QStringLiteral("l")},  {u'\u0141', QStringLiteral("L")},  {u'\u0111', QStringLiteral("d")},  {u'\u0110', QStringLiteral("D")},
        {u'\u00f0', QStringLiteral("d")},  {u'\u00d0', QStringLiteral("D")},  {u'\u00fe', QStringLiteral("th")}, {u'\u00de', QStringLiteral("TH")},
        {u'\u0127', QStringLiteral("h")},  {u'\u0126', QStringLiteral("H")},  {u'\u0131', QStringLiteral("i")},  {u'\u014b', QStringLiteral("n")},
        {u'\u014a', QStringLiteral("N")},  {u'\u0167', QStringLiteral("t")},  {u'\u0166', QStringLiteral("T")},  {u'\u2018', QStringLiteral("'")},
        {u'\u2019', QStringLiteral("'")},
    };
    if (c.unicode() < 128) return QString(c);
    if (c.isMark()) return {};
    if (const auto at = letters.constFind(c.unicode()); at != letters.constEnd()) return *at;
    const QString parts = QString(c).normalized(QString::NormalizationForm_KD);
    QString out;
    for (const QChar p : parts)
        if (!p.isMark()) out.append(p);
    // A symbol that stands for several characters stays as it is.
    return out.size() == 1 || (!out.isEmpty() && c.isLetter()) ? out : QString(c);
}

// The text as a mark looks at it, and for each unit of it where it comes from (start, end).
QString read(const QString &text, bool lower, bool plain, QList<QPair<int, int>> *origin = nullptr) {
    QString out;
    out.reserve(text.size());
    for (int i = 0; i < text.size(); ++i) {
        const QChar c = text.at(i);
        const QString letter = plain ? unaccented(c) : QString(c);
        for (const QChar l : letter) {
            out.append(lower ? l.toLower() : l);
            if (origin) origin->append({i, i + 1});
        }
        // An accent of its own belongs to the letter before it.
        if (letter.isEmpty() && origin && !origin->isEmpty()) origin->last().second = i + 1;
    }
    return out;
}

class Reader {
public:
    Reader(const QString &search, int options) : m_text(search), m_options(options) {}

    QList<Mark> all() {
        Mods mods;
        mods.matchCase = m_options & MatchCase;
        mods.path = m_options & MatchPath;
        mods.word = m_options & WholeWord;
        mods.diacritics = m_options & Diacritics;
        mods.prefix = m_options & Prefix;
        mods.suffix = m_options & Suffix;
        if (m_options & Regex) {  // the whole search is one expression
            mods.regex = true;
            if (!m_text.trimmed().isEmpty()) text(m_text, mods, mods.path ? Part::Path : Part::Name);
        } else {
            while (m_at < m_text.size()) list(mods, false, 0);
        }
        return m_marks;
    }

private:
    static constexpr int Deepest = 64, Most = 64;

    QChar now() const { return m_at < m_text.size() ? m_text.at(m_at) : QChar(); }
    static bool ends(QChar c) { return c.isSpace() || c == QLatin1Char('|') || c == QLatin1Char('<') || c == QLatin1Char('>'); }

    // Terms up to the end of the search or of the group.
    void list(const Mods &mods, bool negated, int depth) {
        bool no = false;
        while (m_at < m_text.size()) {
            const QChar c = now();
            if (c == QLatin1Char('>')) {
                ++m_at;
                return;
            }
            if (c.isSpace() || c == QLatin1Char('|')) {
                ++m_at;
                continue;
            }
            if (m_options & OperatorWords) {
                static const QRegularExpression word(QStringLiteral("(?:AND|OR|(NOT))(?=[\\s<])"));
                const auto found = word.match(m_text, m_at, QRegularExpression::NormalMatch, QRegularExpression::AnchorAtOffsetMatchOption);
                if (found.hasMatch()) {
                    m_at = static_cast<int>(found.capturedEnd());
                    if (found.capturedLength(1) > 0) no = !no;
                    continue;
                }
            }
            term(mods, negated != no, depth);
            no = false;
        }
    }

    void term(Mods mods, bool negated, int depth) {
        QString function;
        for (;;) {
            while (now() == QLatin1Char('!') && function.isEmpty()) {
                negated = !negated;
                ++m_at;
            }
            static const QRegularExpression name(QStringLiteral("([A-Za-z][A-Za-z0-9-]+):"));
            const auto found = name.match(m_text, m_at, QRegularExpression::NormalMatch, QRegularExpression::AnchorAtOffsetMatchOption);
            if (!found.hasMatch() || !function.isEmpty()) break;
            m_at = static_cast<int>(found.capturedEnd());
            const QString word = found.captured(1).toLower().remove(QLatin1Char('-'));
            if (!modifier(word, mods)) function = word;
        }
        if (now() == QLatin1Char('<') && function.isEmpty()) {
            ++m_at;
            if (depth >= Deepest) m_at = static_cast<int>(m_text.size());
            else list(mods, negated, depth + 1);
            return;
        }
        QString value;
        bool quoted = false;
        const int began = m_at;
        for (; m_at < m_text.size() && (quoted || !ends(now())); ++m_at) {
            if (now() == QLatin1Char('"')) quoted = !quoted;
            else value.append(now());
        }
        if (m_at == began && !m_text.isEmpty() && m_at < m_text.size() && function.isEmpty() && !now().isSpace() && now() != QLatin1Char('|')) ++m_at;
        value.replace(QLatin1String("&quot:"), QLatin1String("\""));
        if (negated || mods.hidden) return;
        if (value.isEmpty()) {
            // `audio:` is the search of the filter of that name.
            const QString macro = function == QLatin1String("pic") ? QStringLiteral("image") : function == QLatin1String("executable") ? QStringLiteral("exe") : function;
            static const QList<Filter> filters = defaultFilters();
            for (const Filter &f : filters)
                if (!macro.isEmpty() && f.macro == macro && f.query.startsWith(QLatin1String("ext:"))) extension(f.query.mid(4), mods);
            return;
        }
        if (function == QLatin1String("ext")) return extension(value, mods);
        if (function == QLatin1String("stem")) return text(value, mods, Part::Stem);
        if (function == QLatin1String("extension")) {
            mods.wildcards = mods.regex = mods.start = mods.end = mods.prefix = mods.suffix = mods.word = false;
            return text(value, mods, Part::Extension);
        }
        if (function == QLatin1String("location")) return text(value, mods, Part::Folder);
        if (function == QLatin1String("fullpath")) return text(value, mods, Part::Path);
        if (!function.isEmpty() && function != QLatin1String("name")) return;
        const bool path = function.isEmpty() && (mods.path || value.contains(QLatin1Char('/')) || (!mods.regex && value.contains(QLatin1Char('\\'))));
        text(value, mods, path ? Part::Path : Part::Name);
    }

    // Whether the word is a modifier; the ones that decide what is marked are kept.
    static bool modifier(QString word, Mods &mods) {
        static const QSet<QString> others = {
            QStringLiteral("file"), QStringLiteral("files"), QStringLiteral("folder"), QStringLiteral("folders"), QStringLiteral("dir"), QStringLiteral("basename"), QStringLiteral("ascii"), QStringLiteral("utf8"),
            QStringLiteral("dotall"), QStringLiteral("multiline"), QStringLiteral("highlight"), QStringLiteral("global"), QStringLiteral("reorder"), QStringLiteral("fastregex"), QStringLiteral("starall"),
        };
        if (word == QLatin1String("nohighlight")) return mods.hidden = true;
        if (others.contains(word)) return true;
        const bool on = !word.startsWith(QLatin1String("no"));
        if (!on) word.remove(0, 2);
        if (word == QLatin1String("case")) mods.matchCase = on;
        else if (word == QLatin1String("path") || word == QLatin1String("matchpath")) mods.path = on;
        else if (word == QLatin1String("ww") || word == QLatin1String("wholeword") || word == QLatin1String("wholewords")) mods.word = on;
        else if (word == QLatin1String("wfn") || word == QLatin1String("wholefilename") || word == QLatin1String("whole")) mods.whole = on;
        else if (word == QLatin1String("regex")) mods.regex = on;
        else if (word == QLatin1String("diacritics")) mods.diacritics = on;
        else if (word == QLatin1String("prefix")) mods.prefix = on;
        else if (word == QLatin1String("suffix")) mods.suffix = on;
        else if (word == QLatin1String("startwith")) mods.start = on;
        else if (word == QLatin1String("endwith")) mods.end = on;
        else if (word == QLatin1String("wildcards")) mods.wildcards = mods.wholePattern = on;
        else if (word == QLatin1String("ignorepunctuation") || word == QLatin1String("ignorepunc") || word == QLatin1String("ignorewhitespace")) mods.ignored = on;
        else return others.contains(word);
        return true;
    }

    void add(const QString &pattern, bool groups, const Mods &mods, Part part, bool own = false) {
        if (m_marks.size() >= Most) return;
        Mark mark;
        // One that would take long on some name gives up: names are marked while the list is drawn.
        mark.pattern.setPattern(QStringLiteral("(*LIMIT_MATCH=100000)") + pattern);
        QRegularExpression::PatternOptions how = QRegularExpression::UseUnicodePropertiesOption;
        if (own && !mods.matchCase) how |= QRegularExpression::CaseInsensitiveOption;
        if (!own) how |= QRegularExpression::DotMatchesEverythingOption;
        mark.pattern.setPatternOptions(how);
        if (!mark.pattern.isValid()) return;
        mark.groups = groups;
        mark.lower = !own && !mods.matchCase;
        mark.plain = !own && !mods.diacritics;
        mark.part = part;
        m_marks.append(mark);
    }

    void extension(const QString &value, const Mods &mods) {
        QStringList list = value.split(QLatin1Char(';'));
        if (list.size() > 1 && list.last().isEmpty()) list.removeLast();
        for (QString &e : list) {
            if (e.size() > 1 && e.startsWith(QLatin1Char('.'))) e.remove(0, 1);
            e = QRegularExpression::escape(read(e, !mods.matchCase, !mods.diacritics));
        }
        const QString any = QStringLiteral("(?:%1)$").arg(list.join(QLatin1Char('|')));
        // With several the dot is marked too, as in Everything.
        add(list.size() > 1 ? QStringLiteral("\\.") + any : QStringLiteral("(?<=\\.)") + any, false, mods, Part::Name);
    }

    void text(QString value, const Mods &mods, Part part) {
        if (mods.regex) return add(value, false, mods, part, true);
        const bool path = part == Part::Path || part == Part::Folder;
        if (path) {
            static const QRegularExpression separators(QStringLiteral("[/\\\\]+"));
            value.replace(separators, QStringLiteral("/"));
        }
        value = read(value, !mods.matchCase, !mods.diacritics);
        if (value.isEmpty()) return;
        if (mods.wildcards && (value.contains(QLatin1Char('*')) || value.contains(QLatin1Char('?')))) return wildcards(value, mods, part);
        const QString wordLetter = QStringLiteral("\\p{L}\\p{N}\\p{M}\\p{Cf}\\p{Co}");
        const QString before = QStringLiteral("(?<![%1])").arg(wordLetter), after = QStringLiteral("(?![%1])").arg(wordLetter);
        QString head, tail;
        if (!mods.whole) {
            static const QRegularExpression inWord(QStringLiteral("^[\\p{L}\\p{N}]$"));
            if (mods.start) head = QStringLiteral("^");
            else if (mods.prefix || (mods.word && inWord.match(value.left(1)).hasMatch())) head = before;
            if (mods.end) tail = QStringLiteral("$");
            else if (mods.suffix || (mods.word && inWord.match(value.right(1)).hasMatch())) tail = after;
        }
        add(head + QRegularExpression::escape(value) + tail, false, mods, part);
    }

    // The plain parts of a pattern are what is marked. `*` takes as little as it can, so that of several places the first is.
    void wildcards(const QString &value, const Mods &mods, Part part) {
        const bool path = part == Part::Path || part == Part::Folder;
        const bool anywhere = m_options & WildcardsAnywhere;
        const QString inner = value.size() > 2 && value.startsWith(QLatin1Char('*')) && value.endsWith(QLatin1Char('*')) ? value.mid(1, value.size() - 2) : QString();
        if (path && !anywhere && !inner.isEmpty() && !inner.contains(QLatin1Char('*')) && !inner.contains(QLatin1Char('?')))
            return add(QRegularExpression::escape(inner), false, mods, part);
        QString pattern = anywhere ? QString() : path && !value.startsWith(QLatin1Char('/')) ? QStringLiteral("(?:^|/)") : QStringLiteral("^");
        QString plain;
        const auto close = [&] {
            if (!plain.isEmpty()) pattern += QLatin1Char('(') + QRegularExpression::escape(plain) + QLatin1Char(')');
            plain.clear();
        };
        for (int i = 0; i < value.size(); ++i) {
            const QChar c = value.at(i);
            if (c == QLatin1Char('*')) {
                close();
                const bool two = i + 1 < value.size() && value.at(i + 1) == QLatin1Char('*');
                if (two) ++i;
                pattern += two || !path ? QStringLiteral(".*?") : QStringLiteral("[^/]*?");
            } else if (c == QLatin1Char('?')) {
                close();
                pattern += path ? QStringLiteral("[^/]") : QStringLiteral(".");
            } else {
                plain.append(c);
            }
        }
        close();
        add(anywhere ? pattern : pattern + QLatin1Char('$'), true, mods, part);
    }

    const QString m_text;
    const int m_options;
    int m_at = 0;
    QList<Mark> m_marks;
};
}  // namespace

QList<Mark> of(const QString &search, int options) { return Reader(search, options).all(); }

QList<QPair<int, int>> ranges(const QString &path, int name, const QList<Mark> &marks) {
    name = qBound(0, name, static_cast<int>(path.size()));
    QList<QPair<int, int>> found;
    for (const Mark &mark : marks) {
        int start = name, end = static_cast<int>(path.size());
        if (mark.part == Part::Stem) {
            const int dot = static_cast<int>(path.lastIndexOf(QLatin1Char('.')));
            if (dot > name) end = dot;
        } else if (mark.part == Part::Extension) {
            const int dot = static_cast<int>(path.lastIndexOf(QLatin1Char('.')));
            start = dot < name ? end : dot + 1;
        } else if (mark.part == Part::Folder) {
            start = 0;
            end = qMax(0, name - 1);
        } else if (mark.part == Part::Path) {
            start = 0;
        }
        QString text = path.mid(start, end - start);
        if (mark.part == Part::Path || mark.part == Part::Folder) text.replace(QLatin1Char('\\'), QLatin1Char('/'));
        QList<QPair<int, int>> origin;
        const QString hay = mark.lower || mark.plain ? read(text, mark.lower, mark.plain, &origin) : text;
        auto it = mark.pattern.globalMatch(hay);
        while (it.hasNext()) {
            const QRegularExpressionMatch match = it.next();
            for (int g = mark.groups ? 1 : 0; g <= (mark.groups ? match.lastCapturedIndex() : 0); ++g) {
                int from = static_cast<int>(match.capturedStart(g)), to = static_cast<int>(match.capturedEnd(g));
                if (from < 0 || from >= to) continue;
                if (!origin.isEmpty()) {
                    from = origin.at(from).first;
                    to = origin.at(to - 1).second;
                }
                found.append({start + from, start + to});
            }
        }
    }
    std::sort(found.begin(), found.end());
    QList<QPair<int, int>> out;  // (start, end) until the last line
    for (const auto &r : found) {
        if (!out.isEmpty() && r.first <= out.last().second) out.last().second = qMax(out.last().second, r.second);
        else out.append(r);
    }
    for (auto &r : out) r.second -= r.first;
    return out;
}

QList<QPair<int, int>> inName(const QString &path, int name, const QList<Mark> &marks) {
    QList<QPair<int, int>> out;
    for (const auto &r : ranges(path, name, marks)) {
        const int from = qMax(r.first, name) - name, to = r.first + r.second - name;
        if (from < to) out.append({from, to - from});
    }
    return out;
}

}  // namespace Marks
