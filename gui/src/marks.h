#pragma once
#include <QList>
#include <QPair>
#include <QRegularExpression>
#include <QString>

// What a search found in a name or path, to be shown marked. The rules are Everything's, as its highlighted names give
// them, and the same as in the engine (crates/everywhere-core/src/query/marks.rs, which `es -highlight` uses): plain text
// wherever it is, the plain parts of a wildcard pattern, all matches of a regular expression, the extension of `ext:`, and
// nothing of a negated term or of a function that is not about names.
namespace Marks {

// The search options that decide what is found; up to Suffix with the numbers they have in Everything's SDK.
enum Option { MatchCase = 1, WholeWord = 2, MatchPath = 4, Regex = 8, Diacritics = 16, Prefix = 32, Suffix = 64, WildcardsAnywhere = 128, OperatorWords = 256 };

enum class Part { Name, Stem, Extension, Folder, Path };

struct Mark {
    QRegularExpression pattern;
    bool groups = false;  // only what its groups matched is marked, not all of the match
    bool lower = false, plain = false;  // looked for in the text in lower case, without accents
    Part part = Part::Name;
};

QList<Mark> of(const QString &search, int options);

// The parts of `path` to mark as (start, length) in UTF-16 units, in order and apart from each other. The name begins at
// `name`: 0 for a name alone.
QList<QPair<int, int>> ranges(const QString &path, int name, const QList<Mark> &marks);
// The same for the name alone, counted from its beginning.
QList<QPair<int, int>> inName(const QString &path, int name, const QList<Mark> &marks);

}  // namespace Marks
