#include "searchlists.h"
#include "importer.h"
#include <QFile>
#include <QFileInfo>
#include <QStringDecoder>
#include <QSet>

namespace SearchLists {
bool expand(const QString &query, QString *expanded, QString *error) {
    constexpr qsizetype Limit = 256 * 1024;
    QString out;
    bool quote = false, used = false;
    auto fail = [&](const QString &message) { if (error) *error = message; return false; };
    for (qsizetype i = 0; i < query.size();) {
        const QChar c = query[i];
        if (c == QLatin1Char('"')) { quote = !quote; out += c; ++i; continue; }
        const bool boundary = i == 0 || query[i - 1].isSpace() || QStringLiteral("<!|:").contains(query[i - 1]);
        if (quote || !boundary || !c.isLetter()) { out += c; ++i; continue; }
        qsizetype end = i;
        while (end < query.size() && (query[end].isLetter() || query[end] == QLatin1Char('-'))) ++end;
        const QString key = query.mid(i, end - i).toLower().remove(QLatin1Char('-'));
        if (key != QLatin1String("includefilelist") || end == query.size() || query[end] != QLatin1Char(':')) { out += c; ++i; continue; }
        qsizetype start = ++end;
        QString path;
        if (end < query.size() && query[end] == QLatin1Char('"')) {
            start = ++end;
            while (end < query.size() && query[end] != QLatin1Char('"')) ++end;
            if (end == query.size()) return fail(QStringLiteral("The external list path has an unfinished quote."));
            path = query.mid(start, end++ - start);
        } else {
            while (end < query.size() && !query[end].isSpace() && !QStringLiteral("<>|\"").contains(query[end])) ++end;
            path = query.mid(start, end - start);
        }
        if (path.isEmpty()) return fail(QStringLiteral("Choose an external filename list."));
        used = true;
        if (!QFileInfo(path).isFile()) return fail(QStringLiteral("The filename list must be a regular file."));
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) return fail(QStringLiteral("Cannot read filename list %1: %2").arg(path, file.errorString()));
        const QByteArray bytes = file.read((8 << 20) + 1);
        if (bytes.size() > (8 << 20) || !file.atEnd()) return fail(QStringLiteral("The filename list exceeds 8 MiB."));
        auto encoding = QStringDecoder::encodingForData(bytes);
        QStringDecoder decoder(encoding.value_or(QStringConverter::Utf8));
        QString text = decoder(bytes);
        if (decoder.hasError() || text.contains(QChar::Null)) return fail(QStringLiteral("The filename list is not valid UTF-8 or BOM-marked UTF-16 text."));
        if (text.startsWith(QChar(0xfeff))) text.remove(0, 1);
        QStringList names;
        const QString suffix = QFileInfo(path).suffix();
        if (suffix.compare(QLatin1String("csv"), Qt::CaseInsensitive) == 0 || suffix.compare(QLatin1String("efu"), Qt::CaseInsensitive) == 0) {
            bool complete = false;
            const auto rows = Importer::parseCsv(text.toUtf8(), &complete);
            if (!complete || rows.isEmpty()) return fail(QStringLiteral("The filename CSV is incomplete."));
            int column = -1;
            for (int n = 0; n < rows.first().size(); ++n) if (rows.first()[n].compare(QLatin1String("Filename"), Qt::CaseInsensitive) == 0) column = n;
            if (column < 0) return fail(QStringLiteral("The filename CSV needs a Filename column."));
            for (qsizetype n = 1; n < rows.size(); ++n) {
                if (rows[n].size() != rows.first().size()) return fail(QStringLiteral("The filename CSV has an invalid row width."));
                names << rows[n][column];
            }
        } else names = text.split(QLatin1Char('\n'));
        QStringList entries;
        QSet<QString> seen;
        qsizetype length = 0;
        for (QString name : names) {
            if (name.endsWith(QLatin1Char('\r'))) name.chop(1);
            if (name.isEmpty() || seen.contains(name)) continue;
            if (name.contains(QLatin1Char('"')) || name.contains(QLatin1Char('\n')) || name.contains(QChar(0x1f))) return fail(QStringLiteral("A listed filename contains unsupported query characters."));
            seen.insert(name);
            entries << QLatin1Char('"') + name + QLatin1Char('"');
            length += name.size() + 3;
            if (entries.size() > 4096 || length > Limit) return fail(QStringLiteral("The filename list exceeds 4096 names or 256 KiB of search text."));
        }
        out += entries.isEmpty() ? QStringLiteral("size:<0") : QStringLiteral("filelist:") + entries.join(QLatin1Char(';'));
        i = end;
        if (out.size() > Limit) return fail(QStringLiteral("The expanded search exceeds 256 KiB."));
    }
    if (used && out.size() > Limit) return fail(QStringLiteral("The expanded search exceeds 256 KiB."));
    *expanded = out;
    return true;
}
}
