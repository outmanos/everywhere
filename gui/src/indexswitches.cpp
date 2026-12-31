#include "indexswitches.h"

#include "indexpages.h"

#include <QDir>
#include <QFile>
#include <QRegularExpression>

#include <algorithm>

#ifdef Q_OS_WIN
#include <QStorageInfo>
#include <windows.h>
#endif

namespace IndexSwitches {
namespace {

// The add and set forms of a list and its key in everywhered.conf.
struct List {
    const char *add;
    const char *set;
    const char *key;
};
const List lists[] = {
    {"add-folder", "folders", "folder"},
    {"add-filelist", "filelists", "file-list"},
    {"add-network-index", "network-indexes", "network-index"},
    {"add-exclude-folder", "exclude-folders", "exclude-folder"},
};

// The values of the lines with this key, in order.
QStringList values(const QString &key) {
    QStringList out;
    QFile conf(IndexPages::excludeConfigPath());
    if (!conf.open(QIODevice::ReadOnly | QIODevice::Text)) return out;
    while (!conf.atEnd()) {
        const QString line = QString::fromUtf8(conf.readLine()).trimmed();
        const int eq = line.indexOf(QLatin1Char('='));
        if (eq > 0 && !line.startsWith(QLatin1Char('#')) && line.left(eq).trimmed() == key) out << line.mid(eq + 1).trimmed();
    }
    return out;
}

QString firstPart(const QString &value) { return value.section(QLatin1Char('|'), 0, 0).trimmed(); }

bool same(const QString &a, const QString &b) {
#ifdef Q_OS_WIN
    const Qt::CaseSensitivity cs = Qt::CaseInsensitive;
#else
    const Qt::CaseSensitivity cs = Qt::CaseSensitive;
#endif
    return QDir::cleanPath(QDir::fromNativeSeparators(a)).compare(QDir::cleanPath(QDir::fromNativeSeparators(b)), cs) == 0;
}

// The config value for one item of a list, or empty with a reason. A `|` or a line break would end the value early.
QString entry(const QString &key, const QString &item, QString *error) {
    if (item.contains(QLatin1Char('|')) || item.contains(QLatin1Char('\n')) || item.contains(QLatin1Char('\r'))) {
        *error = QStringLiteral("\"%1\" cannot be used here.").arg(item);
        return QString();
    }
    if (key == QLatin1String("network-index")) {
        // [username:password@]host[:port], as Everything takes it.
        const int at = item.lastIndexOf(QLatin1Char('@'));
        const QString host = item.mid(at + 1).trimmed(), login = at < 0 ? QString() : item.left(at);
        if (host.isEmpty() || host.contains(QLatin1Char(' '))) {
            *error = QStringLiteral("\"%1\" is not a network index: [username:password@]host[:port].").arg(item);
            return QString();
        }
        QString line = host;
        const QString user = login.section(QLatin1Char(':'), 0, 0), password = login.section(QLatin1Char(':'), 1);
        if (!user.isEmpty()) line += QStringLiteral(" | user %1").arg(user);
        if (!password.isEmpty()) line += QStringLiteral(" | password %1").arg(password);
        return line;
    }
    const QString path = QDir::fromNativeSeparators(item.trimmed());
    // An exclude pattern may start with *; the rest are full paths, as the backend wants them.
    if (key == QLatin1String("exclude-folder") && path.startsWith(QLatin1Char('*'))) return item.trimmed();
#ifdef Q_OS_WIN
    const bool drive = path.size() >= 3 && path[0].isLetter() && path[1] == QLatin1Char(':') && path[2] == QLatin1Char('/');
    const bool absolute = drive || path.startsWith(QLatin1String("//"));
#else
    const bool absolute = path.startsWith(QLatin1Char('/'));
#endif
    if (!absolute) {
        *error = QStringLiteral("\"%1\" is not a full path.").arg(item);
        return QString();
    }
    return QDir::toNativeSeparators(QDir::cleanPath(path));
}

bool write(const QString &key, const QStringList &lines, QString *error) {
    QString text;
    for (const QString &line : lines) text += QStringLiteral("%1 = %2\n").arg(key, line);
    return IndexPages::writeConfigLines({key}, text, error);
}

// The drive of a -create-usn-journal or -delete-usn-journal value, as X:, or empty.
QString driveOf(const QString &text) {
    const QString d = text.trimmed().toUpper();
    if (d.isEmpty() || !d[0].isLetter() || d[0].unicode() > 'Z') return QString();
    if (d.size() == 1 || (d.size() == 2 && d[1] == QLatin1Char(':')) || (d.size() == 3 && d[1] == QLatin1Char(':') && (d[2] == QLatin1Char('\\') || d[2] == QLatin1Char('/'))))
        return d.left(1) + QLatin1Char(':');
    return QString();
}

// The kinds an `auto-include-fixed` or `auto-include-removable` line names (ntfs, refs, fat).
QStringList kindsOf(const QString &key) {
    QStringList kinds;
    for (const QString &v : values(key))
        for (const QString &kind : v.split(QRegularExpression(QStringLiteral("[,;]")), Qt::SkipEmptyParts)) kinds << kind.trimmed().toLower();
    return kinds;
}

// Whether the drive modes index the fixed NTFS volumes without a `volume` line (the default).
bool ntfsAutomatic() {
    const QStringList v = values(QStringLiteral("auto-include-ntfs"));
    return v.isEmpty() || v.last() != QLatin1String("no");
}

// The mounted volumes indexed now because they are included automatically, as X:.
QStringList automaticNow() {
    QStringList out;
#ifdef Q_OS_WIN
    const QStringList fixed = kindsOf(QStringLiteral("auto-include-fixed")), removable = kindsOf(QStringLiteral("auto-include-removable"));
    const bool network = values(QStringLiteral("auto-include-network")).contains(QStringLiteral("yes")), ntfs = ntfsAutomatic();
    for (const QStorageInfo &v : QStorageInfo::mountedVolumes()) {
        const QString root = QDir::toNativeSeparators(v.rootPath());
        if (!v.isValid() || !v.isReady() || driveOf(root).isEmpty()) continue;
        const QString fs = QString::fromLatin1(v.fileSystemType()).toLower();
        const QString kind = fs == QLatin1String("ntfs") || fs == QLatin1String("refs") ? fs : fs.contains(QLatin1String("fat")) ? QStringLiteral("fat") : QString();
        bool include = false;
        switch (GetDriveTypeW(reinterpret_cast<LPCWSTR>(root.utf16()))) {
        case DRIVE_FIXED: include = kind == QLatin1String("ntfs") ? ntfs : !kind.isEmpty() && fixed.contains(kind); break;
        case DRIVE_REMOVABLE: include = !kind.isEmpty() && removable.contains(kind); break;
        case DRIVE_REMOTE: include = network; break;
        default: break;
        }
        if (include) out << driveOf(root);
    }
#endif
    return out;
}

// A `volume` line without its `exclude` part.
QString included(const QString &line) {
    QStringList parts = line.split(QLatin1Char('|'));
    for (QString &p : parts) p = p.trimmed();
    parts.removeAll(QStringLiteral("exclude"));
    return parts.join(QStringLiteral(" | "));
}

const QStringList autoKeys = {QStringLiteral("auto-include-ntfs"), QStringLiteral("auto-include-fixed"), QStringLiteral("auto-include-removable"),
                              QStringLiteral("auto-include-network")};

// The volume switches: the volumes indexed become an explicit list of `volume` lines and automatic inclusion is turned
// off. `exact` replaces the list with `wanted`; otherwise the volumes indexed now stay and `wanted` is added.
bool explicitVolumes(const QStringList &wanted, bool exact, bool *changed, QString *error) {
    const QStringList old = values(QStringLiteral("volume"));
    auto lineFor = [](const QStringList &lines, const QString &drive) {
        return std::find_if(lines.cbegin(), lines.cend(), [&](const QString &v) { return driveOf(firstPart(v)) == drive; });
    };
    QStringList lines;
    if (exact) {
        for (const QString &drive : wanted) {
            const auto was = lineFor(old, drive);
            if (lineFor(lines, drive) == lines.cend()) lines << (was == old.cend() ? drive : included(*was));
        }
    } else {
        lines = old;
        // A volume that has a line keeps it: an exclude line keeps it out, an include line has it already.
        for (const QString &drive : automaticNow())
            if (lineFor(lines, drive) == lines.cend()) lines << drive;
        for (const QString &drive : wanted) {
            const auto at = lineFor(lines, drive);
            if (at == lines.cend()) lines << drive;
            else lines[at - lines.cbegin()] = included(*at);
        }
    }
    const bool autoAlreadyOff = values(QStringLiteral("auto-include-ntfs")) == QStringList{QStringLiteral("no")} &&
                                values(QStringLiteral("auto-include-fixed")).isEmpty() && values(QStringLiteral("auto-include-removable")).isEmpty() &&
                                values(QStringLiteral("auto-include-network")).isEmpty();
    if (lines != old) {
        if (!write(QStringLiteral("volume"), lines, error)) return false;
        *changed = true;
    }
    if (!autoAlreadyOff) {
        if (!IndexPages::writeConfigLines(autoKeys, QStringLiteral("auto-include-ntfs = no\n"), error)) return false;
        *changed = true;
    }
    return true;
}

}  // namespace

bool changesConfig(const QString &name) {
    for (const List &l : lists)
        if (name == QLatin1String(l.add) || name == QLatin1String(l.set)) return true;
    return name == QLatin1String("enable-auto-index-fat-volumes") || name == QLatin1String("disable-auto-index-fat-volumes") ||
           name == QLatin1String("add-volume") || name == QLatin1String("volumes") || name == QLatin1String("no-auto-index") ||
           name == QLatin1String("choose-volumes") || name == QLatin1String("add-property") || name == QLatin1String("properties");
}

bool apply(const QString &name, const QString &value, bool *changed, QString *error) {
    *changed = false;
    QString why;
    if (name == QLatin1String("add-property") || name == QLatin1String("properties")) {
        // The Properties page's list (indexed-properties), as column titles. With no line every property is kept, so
        // adding one changes nothing; -properties makes the list exactly these.
        QStringList titles;
        for (const QString &item : value.split(QLatin1Char(';'), Qt::SkipEmptyParts)) {
            const QString title = IndexPages::propertyTitle(item.trimmed());
            if (title.isEmpty()) {
                *error = QStringLiteral("\"%1\" is not a property.").arg(item.trimmed());
                return false;
            }
            if (!titles.contains(title)) titles << title;
        }
        const QStringList had = values(QStringLiteral("indexed-properties"));
        if (name == QLatin1String("add-property") && had.isEmpty()) return true;
        QStringList list;
        if (name == QLatin1String("add-property"))
            for (const QString &item : had.last().split(QLatin1Char(';'), Qt::SkipEmptyParts))
                if (const QString title = IndexPages::propertyTitle(item.trimmed()); !title.isEmpty() && !list.contains(title)) list << title;
        const QStringList before = list;
        for (const QString &title : titles)
            if (!list.contains(title)) list << title;
        if (name == QLatin1String("add-property") ? list == before : !had.isEmpty() && had.last() == titles.join(QStringLiteral("; "))) return true;
        if (!write(QStringLiteral("indexed-properties"), {(name == QLatin1String("properties") ? titles : list).join(QStringLiteral("; "))}, error)) return false;
        *changed = true;
        return true;
    }
    if (name.endsWith(QLatin1String("-auto-index-fat-volumes"))) {
        // FAT volumes, fixed and removable, included as they appear, or not.
        const bool on = name.startsWith(QLatin1String("enable"));
        for (const QString key : {QStringLiteral("auto-include-fixed"), QStringLiteral("auto-include-removable")}) {
            QStringList kinds;
            for (const QString &v : values(key))
                for (const QString &kind : v.split(QRegularExpression(QStringLiteral("[,;]")), Qt::SkipEmptyParts)) kinds << kind.trimmed();
            const bool has = kinds.contains(QStringLiteral("fat"));
            if (has == on) continue;
            if (on) kinds << QStringLiteral("fat");
            else kinds.removeAll(QStringLiteral("fat"));
            if (!IndexPages::writeConfigLines({key}, kinds.isEmpty() ? QString() : QStringLiteral("%1 = %2\n").arg(key, kinds.join(QStringLiteral(", "))), error))
                return false;
            *changed = true;
        }
        return true;
    }
    if (name == QLatin1String("add-volume") || name == QLatin1String("volumes")) {
        // -add-volume X: and -volumes "C:;D:", as drive letters.
        QStringList drives;
        for (const QString &item : name == QLatin1String("volumes") ? value.split(QLatin1Char(';'), Qt::SkipEmptyParts) : QStringList{value}) {
            if (item.trimmed().isEmpty()) continue;
            const QString drive = driveOf(item);
            if (drive.isEmpty()) {
                *error = QStringLiteral("\"%1\" is not a volume such as D:.").arg(item.trimmed());
                return false;
            }
            drives << drive;
        }
        if (drives.isEmpty() && name == QLatin1String("add-volume")) {
            *error = QStringLiteral("-add-volume needs a volume such as D:.");
            return false;
        }
        return explicitVolumes(drives, name == QLatin1String("volumes"), changed, error);
    }
    if (name == QLatin1String("no-auto-index") || name == QLatin1String("choose-volumes")) return explicitVolumes({}, false, changed, error);
    for (const List &l : lists) {
        const bool add = name == QLatin1String(l.add);
        if (!add && name != QLatin1String(l.set)) continue;
        const QString key = QString::fromLatin1(l.key);
        const QStringList old = values(key);
        // The add form takes one item; the set form a list separated by semicolons, which replaces what is there.
        const QStringList items = add ? QStringList{value} : value.split(QLatin1Char(';'), Qt::SkipEmptyParts);
        QStringList lines = add ? old : QStringList();
        for (const QString &item : items) {
            if (item.trimmed().isEmpty()) continue;
            const QString line = entry(key, item.trimmed(), &why);
            if (line.isEmpty()) {
                *error = why;
                return false;
            }
            auto match = [&](const QString &v) { return same(firstPart(v), firstPart(line)); };
            if (std::any_of(lines.cbegin(), lines.cend(), match)) continue;
            // An item that was there keeps its settings (no-monitor, rescan, the login).
            const auto was = std::find_if(old.cbegin(), old.cend(), match);
            lines << (was == old.cend() ? line : *was);
        }
        if (lines == old) return true;
        if (!write(key, lines, error)) return false;
        *changed = true;
        return true;
    }
    *error = QStringLiteral("-%1 is not an index list switch.").arg(name);
    return false;
}

QStringList usnCommand(const QString &name, const QString &value, QString *error) {
    const QStringList parts = value.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    const QString drive = driveOf(parts.value(0));
    if (drive.isEmpty()) {
        *error = QStringLiteral("-%1 needs a volume such as C:.").arg(name);
        return {};
    }
    if (name == QLatin1String("delete-usn-journal")) return {QStringLiteral("--usn-journal"), drive, QStringLiteral("disable")};
    // Everything takes bytes; the backend KB.
    bool maxOk = false, deltaOk = false;
    const qulonglong max = parts.value(1).toULongLong(&maxOk), delta = parts.value(2).toULongLong(&deltaOk);
    if (parts.size() != 3 || !maxOk || !deltaOk || max == 0 || delta == 0) {
        *error = QStringLiteral("-create-usn-journal needs a volume, a maximum size and an allocation delta in bytes.");
        return {};
    }
    return {QStringLiteral("--usn-journal"), drive, QStringLiteral("enable"), QString::number((max + 1023) / 1024), QString::number((delta + 1023) / 1024)};
}

bool rememberUsn(const QString &name, const QString &value, QString *error) {
    QString why;
    const QStringList command = usnCommand(name, value, &why);
    if (command.isEmpty()) {
        *error = why;
        return false;
    }
    const QString drive = command[1];
    QStringList lines;
    for (const QString &v : values(QStringLiteral("usn")))
        if (driveOf(firstPart(v)) != drive) lines << v;
    if (command[2] == QLatin1String("enable")) lines << QStringLiteral("%1 | max %2 | delta %3").arg(drive, command[3], command[4]);
    return write(QStringLiteral("usn"), lines, error);
}

}  // namespace IndexSwitches
