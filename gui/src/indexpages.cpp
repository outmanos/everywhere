#include "i18n.h"
#include "indexpages.h"
#include "appsettings.h"
#include "resultmodel.h"
#include "spoken.h"
#include "tooltips.h"
#include "windowsstandalone.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QInputDialog>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QRadioButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSpinBox>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QThread>
#include <QVBoxLayout>
#include <optional>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace IndexPages {

namespace {

// A property of the Properties page's list: its column title, and whether it is kept for folders and for files and
// has a fast sort.
constexpr int PropTitleRole = Qt::UserRole + 31, PropFoldersRole = Qt::UserRole + 32, PropFilesRole = Qt::UserRole + 33, PropFastRole = Qt::UserRole + 34;

constexpr const char *WhyFixed = "These settings are managed by the indexing service in /etc/everywhere/everywhered.conf. Supported Linux filesystem policies can be edited on their filesystem pages.";

QCheckBox *check(const QString &text, bool on, bool enabled = false) {
    auto *c = new QCheckBox(text);
    c->setChecked(on);
    c->setEnabled(enabled);
    return c;
}

QPushButton *button(const QString &text, bool enabled = false) {
    auto *b = new QPushButton(text);
    b->setEnabled(enabled);
    return b;
}

QLabel *labelFor(const QString &text, QWidget *buddy, bool enabled = true) {
    auto *l = new QLabel(text);
    l->setBuddy(buddy);
    l->setEnabled(enabled);
    // Qt 6.9 says no name for a list or a number box by its label.
    if (qobject_cast<QAbstractItemView *>(buddy) || qobject_cast<QAbstractSpinBox *>(buddy)) setSpokenName(buddy, text);
    return l;
}

QLineEdit *edit(const QString &text = QString(), bool enabled = false) {
    auto *e = new QLineEdit(text);
    e->setEnabled(enabled);
    return e;
}

QListWidget *list(const QStringList &items) {
    auto *l = new QListWidget;
    l->addItems(items);
    return l;
}

}  // namespace

// Match each legacy caption only within its page, including disabled controls.
QWidget *withHelp(QWidget *page, const QString &route) {
    static const struct { const char *route; const char *caption; int id; const char *help; } hints[] = {
#include "indextips.inc"
    };
    for (const auto &hint : hints) {
        if (route != QLatin1String(hint.route)) continue;
        const QString caption = I18n::text(hint.caption);
        QWidget *target = nullptr;
        for (QAbstractButton *b : page->findChildren<QAbstractButton *>())
            if (b->text() == caption || b->text() == QLatin1String(hint.caption)) { target = b; break; }
        if (!target) for (QLabel *label : page->findChildren<QLabel *>())
            if (label->text() == caption || label->text() == QLatin1String(hint.caption)) { target = label->buddy(); break; }
        if (target) Tooltips::set(target, QString::fromLatin1(hint.help),
                                 QStringLiteral("options/indexes/%1/%2").arg(route).arg(hint.id), hint.id);
    }
    return page;
}

namespace {
// A list of volumes: each item remembers its mount point, and Rescan Now follows the one chosen.
#ifndef Q_OS_WIN
QListWidget *volumeList_(const QString &kind, QPushButton *rescanNow, const Actions &a) {
    auto *l = new QListWidget;
    const QStringList text = mountedVolumes(kind), points = mountPoints(kind);
    for (int i = 0; i < text.size(); ++i) {
        auto *item = new QListWidgetItem(text[i]);
        item->setData(Qt::UserRole, points.value(i));
        l->addItem(item);
    }
    if (rescanNow && a.rescanMount) {
        QObject::connect(l, &QListWidget::currentRowChanged, rescanNow, [l, rescanNow](int row) { rescanNow->setEnabled(row >= 0 && l->item(row)); });
        QObject::connect(rescanNow, &QPushButton::clicked, rescanNow, [l, a] {
            if (l->currentItem()) a.rescanMount(l->currentItem()->data(Qt::UserRole).toString());
        });
    }
    return l;
}
#endif

// What the page says about why its disabled controls are.
QLabel *reason(const QString &text) {
    auto *l = new QLabel(text);
    l->setWordWrap(true);
    l->setEnabled(false);
    return l;
}

QWidget *root(QVBoxLayout **box) {
    auto *w = new QWidget;
    w->setProperty("optionsResettable", false);
    *box = new QVBoxLayout(w);
    return w;
}

// "Maximum size: [ ] KB" style row.
QHBoxLayout *numberRow(const QString &text, const QString &unit, int value, bool enabled = false) {
    auto *row = new QHBoxLayout;
    auto *spin = new QSpinBox;
    spin->setRange(0, 1 << 30);
    spin->setValue(value);
    spin->setEnabled(enabled);
    row->addWidget(labelFor(text, spin, enabled));
    row->addWidget(spin);
    if (!unit.isEmpty()) row->addWidget(new QLabel(unit));
    row->addStretch(1);
    return row;
}

// Rescan: a schedule, every n, or never. The service rescans when asked and when it must.
#ifndef Q_OS_WIN
QGroupBox *rescanBox(const QString &title, bool fast) {
    auto *g = new QGroupBox(title);
    auto *v = new QVBoxLayout(g);
    v->addWidget(check(I18n::text("Attempt to &monitor changes"), true));
    v->addLayout(numberRow(I18n::text("Buffer si&ze:"), QStringLiteral("KB"), 64));
    v->addWidget(check(I18n::text("Rescan on full &buffer"), false));
    if (fast) v->addWidget(check(I18n::text("&Fast rescan"), false));
    auto *schedule = new QRadioButton(I18n::text("Res&can"));
    auto *every = new QRadioButton(I18n::text("Rescan &every"));
    auto *never = new QRadioButton(I18n::text("Never re&scan"));
    never->setChecked(true);
    for (QRadioButton *r : {schedule, every, never}) {
        r->setEnabled(false);
        v->addWidget(r);
    }
    return g;
}
#endif

}  // namespace

namespace {
struct Volume {
    QString mountPoint, type, device;
};
}  // namespace

#ifndef Q_OS_WIN
// The mount table as the kernel tells it. QStorageInfo asks every file system for its size as well, and one whose
// server does not answer would hold up the window.
static QList<Volume> mountTable() {
    QList<Volume> out;
    QFile table(QStringLiteral("/proc/self/mountinfo"));
    if (!table.open(QIODevice::ReadOnly)) return out;
    auto plain = [](const QByteArray &field) {
        QByteArray text;
        for (int i = 0; i < field.size(); ++i) {
            bool octal = false;
            const int code = field[i] == '\\' ? field.mid(i + 1, 3).toInt(&octal, 8) : 0;
            text += octal ? static_cast<char>(code) : field[i];
            if (octal) i += 3;
        }
        return QFile::decodeName(text);
    };
    for (const QByteArray &line : table.readAll().split('\n')) {
        const QList<QByteArray> fields = line.split(' ');
        const int dash = static_cast<int>(fields.indexOf(QByteArray("-")));
        if (dash < 6 || fields.size() < dash + 3) continue;
        const Volume volume{plain(fields[4]), QString::fromLatin1(fields[dash + 1]), plain(fields[dash + 2])};
        // The later mount at a place is the one seen there.
        out.removeIf([&](const Volume &v) { return v.mountPoint == volume.mountPoint; });
        out.append(volume);
    }
    return out;
}
#endif

static QList<Volume> volumesOf(const QString &kind) {
#ifdef Q_OS_WIN
    QList<Volume> out;
    for (const QStorageInfo &v : QStorageInfo::mountedVolumes()) {
        if (!v.isValid() || !v.isReady()) continue;
        const QString root = QDir::toNativeSeparators(v.rootPath());
        const QString filesystem = QString::fromLatin1(v.fileSystemType());
        const QString type = filesystem.toLower();
        const bool network = GetDriveTypeW(reinterpret_cast<LPCWSTR>(root.utf16())) == DRIVE_REMOTE;
        const QString category = network ? QStringLiteral("network")
            : type == QLatin1String("fat32") || type == QLatin1String("exfat") ? QStringLiteral("fat") : type;
        if (kind.isEmpty() ? network : category != kind) continue;
        out.append({v.rootPath(), filesystem, v.name()});
    }
    return out;
#else
    static const QStringList fat = {QStringLiteral("vfat"), QStringLiteral("exfat"), QStringLiteral("msdos"), QStringLiteral("fat")};
    static const QStringList ntfs = {QStringLiteral("ntfs"), QStringLiteral("ntfs3"), QStringLiteral("fuseblk")};
    static const QStringList refs = {QStringLiteral("refs")};
    // The kinds the service can index as network drives; not the views a desktop session mounts for itself.
    auto isNetwork = [](const QString &type) {
        static const QStringList network = {QStringLiteral("nfs"), QStringLiteral("nfs4"), QStringLiteral("cifs"), QStringLiteral("smb3"), QStringLiteral("ceph"),
                                            QStringLiteral("9p"), QStringLiteral("virtiofs"), QStringLiteral("fuse")};
        static const QStringList session = {QStringLiteral("fuse.portal"), QStringLiteral("fuse.gvfsd-fuse"), QStringLiteral("fuse.ntfs-3g")};
        return network.contains(type) || (type.startsWith(QLatin1String("fuse.")) && !session.contains(type));
    };
    const QStringList linuxTypes = kind == QLatin1String("ext4") ? QStringList{QStringLiteral("ext2"), QStringLiteral("ext3"), QStringLiteral("ext4")} : QStringList{kind};
    static const QStringList ignored = {QStringLiteral("tmpfs"), QStringLiteral("devtmpfs"), QStringLiteral("proc"), QStringLiteral("sysfs"), QStringLiteral("cgroup2"),
                                        QStringLiteral("overlay"), QStringLiteral("squashfs"), QStringLiteral("efivarfs"), QStringLiteral("bpf"), QStringLiteral("debugfs")};
    QList<Volume> out;
    for (const Volume &v : mountTable()) {
        const QString &type = v.type;
        // Snapshot control mounts are deliberately excluded by the backend as well.
        if (type == QLatin1String("zfs") && v.mountPoint.contains(QLatin1String("/.zfs/"))) continue;
        if (kind == QLatin1String("network")) {
            if (!isNetwork(type)) continue;
        } else if (kind.isEmpty()) {
            if (QStringList{QStringLiteral("dev"), QStringLiteral("proc"), QStringLiteral("sys")}.contains(v.mountPoint.section(QLatin1Char('/'), 1, 1))) continue;
            if (ignored.contains(type) || (type.startsWith(QLatin1String("fuse.")) && type != QLatin1String("fuse.ntfs-3g"))) continue;
            if (isNetwork(type)) continue;
        } else if (kind != QLatin1String("*")) {
            const QStringList &types = kind == QLatin1String("fat") ? fat : (kind == QLatin1String("ntfs") ? ntfs : (kind == QLatin1String("refs") ? refs : linuxTypes));
            if (!types.contains(type) && !(kind == QLatin1String("ntfs") && type == QLatin1String("fuse.ntfs-3g"))) continue;
        }
        out.append(v);
    }
    return out;
#endif
}

QStringList mountedVolumes(const QString &kind) {
    QStringList out;
    for (const Volume &v : volumesOf(kind)) out << QStringLiteral("%1   (%2, %3)").arg(v.mountPoint, v.type, v.device);
    return out;
}

QStringList mountPoints(const QString &kind) {
    QStringList out;
    for (const Volume &v : volumesOf(kind)) out << v.mountPoint;
    return out;
}

QString excludeConfigPath() {
#ifdef Q_OS_WIN
    return QDir::fromNativeSeparators(qEnvironmentVariable("LOCALAPPDATA")) + QStringLiteral("/Everywhere/everywhered.conf");
#else
    return QStringLiteral("/etc/everywhere/everywhered.conf");
#endif
}

QString withoutComment(const QString &line) {
    for (qsizetype at = line.indexOf(QLatin1Char('#')); at >= 0; at = line.indexOf(QLatin1Char('#'), at + 1))
        if (at == 0 || line[at - 1].isSpace()) return line.left(at).trimmed();
    return line.trimmed();
}

ExcludeSettings readExcludeSettings(const QString &path) {
    ExcludeSettings s;
    QFile conf(path);
    if (!conf.open(QIODevice::ReadOnly | QIODevice::Text)) return s;
    s.readable = true;
    const auto yes = [](const QString &value) { return value == QLatin1String("yes") || value == QLatin1String("true") || value == QLatin1String("1"); };
    while (!conf.atEnd()) {
        const QString line = withoutComment(QString::fromUtf8(conf.readLine()));
        const int eq = line.indexOf(QLatin1Char('='));
        if (eq < 0) continue;
        const QString key = line.left(eq).trimmed(), value = line.mid(eq + 1).trimmed();
        if (key == QLatin1String("exclude-folder")) s.folders << value;
        else if (key == QLatin1String("exclude-hidden")) s.hidden = yes(value);
        else if (key == QLatin1String("exclude-system")) s.system = yes(value);
        else if (key == QLatin1String("exclude-list")) s.listEnabled = yes(value);
        else if (key == QLatin1String("include-only-files")) s.includeOnlyFiles = value;
        else if (key == QLatin1String("exclude-files")) s.excludeFiles = value;
    }
    return s;
}

namespace {

// The settings an Exclude page shows now.
ExcludeSettings excludeShown(QWidget *page) {
    ExcludeSettings s;
    s.hidden = page->findChild<QCheckBox *>(QStringLiteral("excludeHidden"))->isChecked();
    s.system = page->findChild<QCheckBox *>(QStringLiteral("excludeSystem"))->isChecked();
    s.listEnabled = page->findChild<QCheckBox *>(QStringLiteral("excludeListEnabled"))->isChecked();
    const QListWidget *folders = page->findChild<QListWidget *>(QStringLiteral("excludeFolders"));
    for (int i = 0; i < folders->count(); ++i) s.folders << folders->item(i)->text();
    s.includeOnlyFiles = page->findChild<QLineEdit *>(QStringLiteral("excludeIncludeFiles"))->text().trimmed();
    s.excludeFiles = page->findChild<QLineEdit *>(QStringLiteral("excludeFiles"))->text().trimmed();
    return s;
}

// The exclude lines of the configuration file for these settings.
QString excludeLines(const ExcludeSettings &s) {
    QString out;
    if (s.hidden) out += QStringLiteral("exclude-hidden = yes\n");
    if (s.system) out += QStringLiteral("exclude-system = yes\n");
    if (!s.listEnabled) out += QStringLiteral("exclude-list = no\n");
    for (const QString &folder : s.folders) out += QStringLiteral("exclude-folder = %1\n").arg(folder);
    if (!s.includeOnlyFiles.isEmpty()) out += QStringLiteral("include-only-files = %1\n").arg(s.includeOnlyFiles);
    if (!s.excludeFiles.isEmpty()) out += QStringLiteral("exclude-files = %1\n").arg(s.excludeFiles);
    return out;
}

// What the backend takes as a folder pattern: a full path (C:\Windows, either slash) or one that starts with *.
bool fullFolderPattern(const QString &pattern) {
    const bool drive = pattern.size() >= 3 && pattern[0].isLetter() && pattern[1] == QLatin1Char(':') && (pattern[2] == QLatin1Char('\\') || pattern[2] == QLatin1Char('/'));
    return drive || pattern.startsWith(QLatin1Char('/')) || pattern.startsWith(QLatin1Char('*'));
}

}  // namespace

namespace {
#ifdef Q_OS_LINUX
// The keys of the Properties page the Linux service reads.
const QStringList PropertyKeys = {QStringLiteral("indexed-properties"), QStringLiteral("property-folders"), QStringLiteral("property-no-files"),
                                  QStringLiteral("properties-max-size"), QStringLiteral("properties-only-folders"), QStringLiteral("properties-exclude-folders"),
                                  QStringLiteral("properties-only-files"), QStringLiteral("properties-exclude-files")};
#endif

// Replaces the lines with these keys in the configuration file by `lines`, keeping the others.
bool replaceConfigLines(const QStringList &keys, const QString &lines, QString *error) {
#ifdef Q_OS_LINUX
    // The service's file is root's: the exclusion lines and what the index keeps are changed by `es` as the administrator
    // (pkexec), which refuses any other key.
    if (std::all_of(keys.begin(), keys.end(), [](const QString &key) { return key == QLatin1String("fast-sort") || key == QLatin1String("file-list") || key == QLatin1String("recent-changes") || key.startsWith(QLatin1String("journal")) || key.startsWith(QLatin1String("index-")) || PropertyKeys.contains(key); })) {
        if (applyStoreSettings(keys, lines, nullptr)) return true;
        if (error) *error = I18n::text("The index settings were not changed.");
        return false;
    }
    static const QStringList exclusion = {QStringLiteral("exclude-folder"), QStringLiteral("exclude-folders"), QStringLiteral("exclude-files"),
                                          QStringLiteral("include-only-files"), QStringLiteral("exclude-hidden"), QStringLiteral("exclude-system"),
                                          QStringLiteral("exclude-list")};
    for (const QString &key : keys)
        if (!exclusion.contains(key)) {
            if (error) *error = QStringLiteral("%1 is set in %2 by the administrator.").arg(key, excludeConfigPath());
            return false;
        }
    if (!applyExcludeSettings(keys, lines, nullptr)) {
        if (error) *error = QStringLiteral("The exclusion settings were not changed.");
        return false;
    }
    return true;
#endif
    const QString path = excludeConfigPath();
    QString kept;
    QFile old(path);
    if (old.open(QIODevice::ReadOnly | QIODevice::Text)) {
        while (!old.atEnd()) {
            const QString line = QString::fromUtf8(old.readLine());
            const int eq = line.indexOf(QLatin1Char('='));
            if (eq > 0 && !line.trimmed().startsWith(QLatin1Char('#')) && keys.contains(line.left(eq).trimmed())) continue;
            kept += line;
            if (!kept.endsWith(QLatin1Char('\n'))) kept += QLatin1Char('\n');
        }
        old.close();
    }
    QDir().mkpath(QFileInfo(path).absolutePath());
    // The backend reads the file when a scan starts; Windows will not replace a file open at that moment, so a refusal
    // is tried again for a moment before it is reported.
    QString why;
    for (int attempt = 0; attempt < 20; ++attempt) {
        QSaveFile out(path);
        if (out.open(QIODevice::WriteOnly | QIODevice::Text) && out.write((kept + lines).toUtf8()) >= 0 && out.commit()) return true;
        why = out.errorString();
        QThread::msleep(50);
    }
    if (error) *error = QStringLiteral("Could not save %1: %2").arg(QDir::toNativeSeparators(path), why);
    return false;
}
}  // namespace

bool writeConfigLines(const QStringList &keys, const QString &lines, QString *error) { return replaceConfigLines(keys, lines, error); }

QStringList propertyTitles() {
    // The columns read from file contents; the others come from the index, a hash or the run history.
    using C = ResultModel::Column;
    static const QList<int> others = {C::Name, C::Path, C::Size, C::Modified, C::Extension, C::Created, C::Accessed, C::Changed, C::Attributes, C::RecentlyChanged,
                                      C::Md5, C::Sha1, C::Sha256, C::Crc32, C::SizeOnDisk, C::FileId, C::HardLinkCount, C::RunCount, C::DateRun, C::Type,
                                      C::FileListFilename, C::ParentFileId};
    QStringList out;
    for (int c = 0; c < ResultModel::ColumnCount; ++c)
        // (The columns for Windows' own properties have no title while they hold none, and are not of this list.)
        if (!others.contains(c) && !ResultModel::isWindowsPropertyColumn(c) && !ResultModel::columnTitle(c).isEmpty()) out << ResultModel::columnTitle(c);
    return out;
}

QString propertyTitle(const QString &name) {
    static const QRegularExpression apart(QStringLiteral("[\\s_-]"));
    const QString key = name.toLower().remove(apart);
    for (const QString &title : propertyTitles())
        if (title.toLower().remove(apart) == key) return title;
    return QString();
}

namespace {
// The lines of the configuration file for what the Properties page shows (only what differs from the defaults).
QString propertyLines(QWidget *props) {
    QString out;
    const struct { const char *name; const char *key; } fields[] = {{"propOnlyFolders", "properties-only-folders"}, {"propExcludeFolders", "properties-exclude-folders"},
                                                                    {"propOnlyFiles", "properties-only-files"}, {"propExcludeFiles", "properties-exclude-files"}};
    for (const auto &field : fields)
        if (auto *e = props->findChild<QLineEdit *>(QString::fromLatin1(field.name)); e && !e->text().trimmed().isEmpty())
            out += QStringLiteral("%1 = %2\n").arg(QString::fromLatin1(field.key), e->text().trimmed());
    if (auto *b = props->findChild<QCheckBox *>(QStringLiteral("propSkipNotIndexed")); b && b->isChecked()) out += QStringLiteral("properties-skip-not-indexed = yes\n");
    if (auto *b = props->findChild<QCheckBox *>(QStringLiteral("propSkipRecall")); b && !b->isChecked()) out += QStringLiteral("properties-skip-recall = no\n");
    if (auto *s = props->findChild<QSpinBox *>(QStringLiteral("propMaxSize")); s && s->value() > 0) out += QStringLiteral("properties-max-size = %1\n").arg(s->value());
    // The list, unless it is every property for files and folders (no line); the fast sorts either way.
    if (auto *list = props->findChild<QListWidget *>(QStringLiteral("propIndexed"))) {
        QStringList names, folders, noFiles, fast;
        for (int i = 0; i < list->count(); ++i) {
            const QListWidgetItem *item = list->item(i);
            const QString title = item->data(PropTitleRole).toString();
            names << title;
            if (item->data(PropFoldersRole).toBool()) folders << title;
            if (!item->data(PropFilesRole).toBool()) noFiles << title;
            if (item->data(PropFastRole).toBool()) fast << title;
        }
        const QString sep = QStringLiteral("; ");
        if (names != propertyTitles() || folders != names || !noFiles.isEmpty()) {
            out += QStringLiteral("indexed-properties = %1\n").arg(names.join(sep));
            if (!folders.isEmpty()) out += QStringLiteral("property-folders = %1\n").arg(folders.join(sep));
            if (!noFiles.isEmpty()) out += QStringLiteral("property-no-files = %1\n").arg(noFiles.join(sep));
        }
        if (!fast.isEmpty()) out += QStringLiteral("property-fast-sort = %1\n").arg(fast.join(sep));
    }
    return out;
}

QString fileListLines(QListWidget *lists) {
    QString out;
    for (int i = 0; i < lists->count(); ++i) out += QStringLiteral("file-list = %1\n").arg(lists->item(i)->text());
    return out;
}

#ifdef Q_OS_LINUX
bool fileListsChanged(QWidget *root) {
    auto *lists = root->findChild<QListWidget *>(QStringLiteral("extraFileLists"));
    return lists && lists->property("listsEditable").toBool() && fileListLines(lists) != lists->property("listsSaved").toString();
}

QWidget *propertiesPage(QWidget *root) {
    return root->objectName() == QLatin1String("propertiesPage") ? root : root->findChild<QWidget *>(QStringLiteral("propertiesPage"));
}
#endif
}  // namespace

bool excludeChanged(QWidget *root) {
    QWidget *page = root->objectName() == QLatin1String("excludePage") ? root : root->findChild<QWidget *>(QStringLiteral("excludePage"));
    if (!page || !page->property("excludeEditable").toBool()) return false;
    return excludeLines(excludeShown(page)) != page->property("excludeSaved").toString();
}

bool applyExcludeChanges(QWidget *root, QString *error) {
    QWidget *page = root->objectName() == QLatin1String("excludePage") ? root : root->findChild<QWidget *>(QStringLiteral("excludePage"));
    if (!page || !page->property("excludeEditable").toBool()) return true;
    const ExcludeSettings s = excludeShown(page);
    for (const QString &folder : s.folders)
        if (!fullFolderPattern(folder)) {
#ifdef Q_OS_WIN
            if (error) *error = QStringLiteral("\"%1\" is not a full folder path. Start it with a drive (C:\\) or *.").arg(folder);
#else
            if (error) *error = QStringLiteral("\"%1\" is not a full folder path. Start it with / or *.").arg(folder);
#endif
            return false;
        }
    if (!saveExcludeSettings(s, error)) return false;
    page->setProperty("excludeSaved", excludeLines(s));
    return true;
}

bool saveExcludeSettings(const ExcludeSettings &settings, QString *error) {
    // The other lines (the HTTP and ETP servers' settings) stay as they are.
    static const QStringList keys = {QStringLiteral("exclude-folder"), QStringLiteral("exclude-folders"), QStringLiteral("exclude-files"),
                                     QStringLiteral("include-only-files"), QStringLiteral("exclude-hidden"), QStringLiteral("exclude-system"),
                                     QStringLiteral("exclude-list")};
    return replaceConfigLines(keys, excludeLines(settings), error);
}

bool addToExcludes(const Omission &omission, ExcludeSettings *settings) {
    // A ; ends a pattern and a # after a space the line; a wildcard in a real name would leave out more than that one.
    const auto writable = [](const QString &text, bool literal) {
        static const QRegularExpression ends(QStringLiteral("[;\\r\\n]|\\s#"));
        return !text.isEmpty() && text == text.trimmed() && !text.startsWith(QLatin1Char('#')) && !text.contains(ends) &&
               !(literal && (text.contains(QLatin1Char('*')) || text.contains(QLatin1Char('?'))));
    };
    const auto addFiles = [settings](const QStringList &patterns) {
        QStringList all = settings->excludeFiles.split(QLatin1Char(';'), Qt::SkipEmptyParts);
        for (QString &one : all) one = one.trimmed();
        for (const QString &one : patterns)
            if (!all.contains(one, Qt::CaseInsensitive)) all << one;
        settings->excludeFiles = all.join(QLatin1Char(';'));
        return true;
    };
    const auto addExtensions = [&](const QStringList &extensions) {
        QStringList patterns;
        for (QString extension : extensions) {
            if (extension.startsWith(QLatin1Char('.'))) extension.remove(0, 1);
            if (!writable(extension, true) || extension.contains(QRegularExpression(QStringLiteral("[/\\\\\"<>|:\\s]")))) return false;
            patterns << QStringLiteral("*.") + extension;
        }
        return !patterns.isEmpty() && addFiles(patterns);
    };
    switch (omission.kind) {
    case Omission::FolderPath: {
        const QString folder = QDir::toNativeSeparators(omission.text);
        if (!writable(folder, true) || !fullFolderPattern(folder)) return false;
        if (!settings->folders.contains(folder)) settings->folders << folder;
        return true;
    }
    case Omission::FilePath: {
        const QString file = QDir::toNativeSeparators(omission.text);
        return writable(file, true) && fullFolderPattern(file) && addFiles({file});
    }
    case Omission::Extension: return addExtensions({omission.text.trimmed()});
    case Omission::Filter: {
        const QString filter = omission.text.trimmed();
        if (omission.scope != Omission::Folders && filter.startsWith(QLatin1String("ext:"), Qt::CaseInsensitive))
            return addExtensions(filter.mid(4).split(QLatin1Char(';'), Qt::SkipEmptyParts));
        // *.tmp: the whole name of a file, there as here.
        static const QRegularExpression name(QStringLiteral("^[^\\s\"<>|:/\\\\!;]*[*?][^\\s\"<>|:/\\\\!;]*$"));
        return omission.scope == Omission::Files && name.match(filter).hasMatch() && writable(filter, false) && addFiles({filter});
    }
    default: return false;
    }
}

namespace {
const QStringList StoreKeys = {
#ifndef Q_OS_LINUX
                                // On Linux the service has its place.
                                QStringLiteral("database-location"), QStringLiteral("multi-user-database"),
#endif
                                QStringLiteral("journal"), QStringLiteral("journal-max-size"), QStringLiteral("recent-changes"),
                                QStringLiteral("fast-sort"), QStringLiteral("index-date-created"),
                                QStringLiteral("index-date-accessed"), QStringLiteral("index-attributes"),
                                QStringLiteral("index-size"), QStringLiteral("index-date-modified")};

// The database and journal lines for what the Indexes page shows (only what differs from the defaults).
QString storeLines(QWidget *page) {
    QString out;
#ifndef Q_OS_LINUX
    const QString location = page->findChild<QLineEdit *>(QStringLiteral("databaseLocation"))->text().trimmed();
    if (!location.isEmpty()) out += QStringLiteral("database-location = %1\n").arg(QDir::toNativeSeparators(location));
    if (page->findChild<QCheckBox *>(QStringLiteral("multiUserDatabase"))->isChecked()) out += QStringLiteral("multi-user-database = yes\n");
#endif
    if (!page->findChild<QCheckBox *>(QStringLiteral("indexRecentChanges"))->isChecked()) out += QStringLiteral("recent-changes = no\n");
    if (!page->findChild<QCheckBox *>(QStringLiteral("enableJournal"))->isChecked()) out += QStringLiteral("journal = no\n");
    const QString size = page->findChild<QLineEdit *>(QStringLiteral("journalSize"))->text().trimmed();
    if (size != QLatin1String("65536")) out += QStringLiteral("journal-max-size = %1\n").arg(size);
    // The fields the index may leave out; the others are always kept.
    for (const char *key : {"size", "date-modified", "date-created", "date-accessed", "attributes"})
        if (auto *box = page->findChild<QCheckBox *>(QStringLiteral("index:") + QLatin1String(key)); box && !box->isChecked())
            out += QStringLiteral("index-%1 = no\n").arg(QLatin1String(key));
    QStringList fast;
    bool all = true;
    for (const char *key : {"size", "extension", "date-modified", "date-created", "date-accessed", "attributes"}) {
        auto *box = page->findChild<QCheckBox *>(QStringLiteral("fast:") + QLatin1String(key));
        if (!box || !box->isEnabled()) continue;
        if (box->isChecked()) fast << QLatin1String(key);
        else all = false;
    }
#ifdef Q_OS_LINUX
    // Without a line the service keeps them all.
    if (all) return out;
    if (fast.isEmpty()) fast << QStringLiteral("none");
#else
    Q_UNUSED(all);
    // Without a line the backend keeps these two ready, as Everything does.
    if (fast == QStringList{QStringLiteral("size"), QStringLiteral("date-modified")}) return out;
    if (fast.isEmpty()) fast << QStringLiteral("none");
#endif
    if (!fast.isEmpty()) out += QStringLiteral("fast-sort = %1\n").arg(fast.join(QStringLiteral(", ")));
    return out;
}

QWidget *storePage(QWidget *root) {
    return root->objectName() == QLatin1String("indexesPage") ? root : root->findChild<QWidget *>(QStringLiteral("indexesPage"));
}
}  // namespace

bool storeChanged(QWidget *root) {
    QWidget *page = storePage(root);
    return page && page->property("storeEditable").toBool() && storeLines(page) != page->property("storeSaved").toString();
}

bool applyStoreChanges(QWidget *root, QString *error) {
    QWidget *page = storePage(root);
    if (!page || !page->property("storeEditable").toBool()) return true;
    const QString location = page->findChild<QLineEdit *>(QStringLiteral("databaseLocation"))->text().trimmed();
    if (!location.isEmpty() && QDir::isRelativePath(location)) {
        if (error) *error = QStringLiteral("\"%1\" is not a full folder path.").arg(location);
        return false;
    }
    bool ok = false;
    const int size = page->findChild<QLineEdit *>(QStringLiteral("journalSize"))->text().trimmed().toInt(&ok);
    if (!ok || size < 64 || size > (1 << 20)) {
        if (error) *error = QStringLiteral("The journal's maximum size is between 64 and 1048576 KB.");
        return false;
    }
    const QString lines = storeLines(page);
    if (!replaceConfigLines(StoreKeys, lines, error)) return false;
    page->setProperty("storeSaved", lines);
    return true;
}

// Indexes: the database, what it holds, Force Rebuild.
QWidget *indexes(const Actions &a) {
    QVBoxLayout *box;
    QWidget *w = root(&box);
    // Empty until a database location is set by hand, as in Everything; the program's own default
    // is not a setting and differs per platform.
    // Windows: the database's folder and file name are the backend's, in its config file.
    const bool editable = WindowsStandalone::enabled;
#ifdef Q_OS_LINUX
    // The fields, the fast sorts and the journal are in the service's file, which an administrator may change.
    const bool fieldsEditable = !QStandardPaths::findExecutable(QStringLiteral("pkexec")).isEmpty();
    constexpr bool readFields = true;
    bool allFast = true;
#else
    const bool fieldsEditable = editable, readFields = editable;
    bool allFast = !editable;
#endif
    QString savedLocation, savedSize = QStringLiteral("65536");
    bool savedMultiUser = false, savedJournal = true, savedRecent = true;
    QStringList savedFast, savedOmitted;
#ifndef Q_OS_LINUX
    savedFast = {QStringLiteral("size"), QStringLiteral("date-modified")};
#endif
    if (readFields) {
        QFile conf(excludeConfigPath());
        if (conf.open(QIODevice::ReadOnly | QIODevice::Text))
            while (!conf.atEnd()) {
#ifdef Q_OS_LINUX
                const QString line = withoutComment(QString::fromUtf8(conf.readLine()));
#else
                const QString line = QString::fromUtf8(conf.readLine()).trimmed();
#endif
                const int eq = line.indexOf(QLatin1Char('='));
                if (eq < 0 || line.startsWith(QLatin1Char('#'))) continue;
                const QString key = line.left(eq).trimmed(), value = line.mid(eq + 1).trimmed();
                const bool yes = value == QLatin1String("yes") || value == QLatin1String("true") || value == QLatin1String("1");
                if (key == QLatin1String("database-location")) savedLocation = value;
                else if (key == QLatin1String("multi-user-database")) savedMultiUser = yes;
                else if (key == QLatin1String("journal")) savedJournal = yes;
                else if (key == QLatin1String("recent-changes")) savedRecent = yes;
                else if (key == QLatin1String("journal-max-size")) savedSize = value;
                else if (key.startsWith(QLatin1String("index-")) && !yes) savedOmitted << key.mid(6);
                else if (key == QLatin1String("fast-sort")) {
                    allFast = false;
                    savedFast.clear();
                    for (const QString &name : value.split(QRegularExpression(QStringLiteral("[,;]")), Qt::SkipEmptyParts)) savedFast << name.trimmed();
                }
            }
    }
    w->setObjectName(QStringLiteral("indexesPage"));
    auto *location = edit(savedLocation, editable);
    location->setObjectName(QStringLiteral("databaseLocation"));
    box->addWidget(labelFor(I18n::text("Database &location:"), location));
    auto *row = new QHBoxLayout;
    row->addWidget(location, 1);
    auto *browse = button(I18n::text("&Browse..."), editable);
    QObject::connect(browse, &QPushButton::clicked, location, [location] {
        const QString folder = QFileDialog::getExistingDirectory(location, I18n::text("Database location"), location->text());
        if (!folder.isEmpty()) location->setText(QDir::toNativeSeparators(folder));
    });
    row->addWidget(browse);
    box->addLayout(row);
    box->addWidget(reason(editable ? I18n::text("Empty means %LOCALAPPDATA%\\Everywhere. Applied by restarting the index.")
                                   : I18n::text("Empty means the default location chosen by the program.")));
    auto *multiUser = check(I18n::text("&Multi-user database filename"), savedMultiUser, editable);
    multiUser->setObjectName(QStringLiteral("multiUserDatabase"));
    box->addWidget(multiUser);
    // Off, the backend no longer marks when a live change happened: rc: and Date Recently Changed find nothing new.
    auto *recent = check(I18n::text("Index recent chan&ges"), savedRecent, fieldsEditable);
    recent->setObjectName(QStringLiteral("indexRecentChanges"));
    box->addWidget(recent);
    auto *journalRow = new QHBoxLayout;
    auto *journal = check(I18n::text("Enable journal"), savedJournal, fieldsEditable);
    journal->setObjectName(QStringLiteral("enableJournal"));
    journalRow->addWidget(journal);
    auto *journalSize = edit(QString(), fieldsEditable);
    journalSize->setObjectName(QStringLiteral("journalSize"));
    journalSize->setText(savedSize);
    journalSize->setMaximumWidth(110);
    journalRow->addWidget(labelFor(I18n::text("Maximum size:"), journalSize, false));
    journalRow->addWidget(journalSize);
    auto *journalUnit = new QLabel(I18n::text("KB")); journalUnit->setEnabled(fieldsEditable);
    journalRow->addWidget(journalUnit);
    journalRow->addStretch(1);
    box->addLayout(journalRow);
    auto *grid = new QGridLayout;
    // The Linux service builds the orderings on demand, patches and keeps them, all or the ones chosen here; on Windows the
    // chosen ones are kept ready by the window's backend (fast-sort in the config file).
    const struct { const char *index; const char *fast; const char *key; } rows[] = {
        {"Index file &size", "Fast s&ize sort", "size"}, {"Index folder si&ze", nullptr, nullptr}, {"Index &date created", "Fast date created sort", "date-created"},
        {"Index da&te modified", "Fast date modified s&ort", "date-modified"}, {"Index dat&e accessed", "Fast date accessed sort", "date-accessed"},
        {"I&ndex attributes", "Fast attrib&utes sort", "attributes"}};
    int at = 0;
    auto fastBox = [&](const QString &text, const char *key) {
        auto *box = check(text, allFast || savedFast.contains(QLatin1String(key)), fieldsEditable);
        box->setObjectName(QStringLiteral("fast:") + QLatin1String(key));
        return box;
    };
    for (const auto &r : rows) {
        // Every field but folder size may be left out of the index (read from the disk instead, and then without a
        // fast sort, as in Everything; size and date modified left out too is its smallest memory recipe).
        const bool optional = r.key != nullptr;
        auto *index = check(I18n::text(r.index), !(optional && savedOmitted.contains(QLatin1String(r.key))), fieldsEditable && optional);
        if (optional) index->setObjectName(QStringLiteral("index:") + QLatin1String(r.key));
        grid->addWidget(index, at, 0);
        if (r.fast) {
            auto *fast = fastBox(I18n::text(r.fast), r.key);
            grid->addWidget(fast, at, 1);
            if (optional && fieldsEditable) {
                fast->setEnabled(index->isChecked());
                QObject::connect(index, &QCheckBox::toggled, fast, &QWidget::setEnabled);
            }
        }
        ++at;
    }
    grid->addWidget(fastBox(I18n::text("Fast e&xtension sort"), "extension"), at, 1);
    box->addLayout(grid);
    auto *rebuild = button(I18n::text("&Force Rebuild"), static_cast<bool>(a.rescanAll));
    if (a.rescanAll) QObject::connect(rebuild, &QPushButton::clicked, rebuild, [a] { a.rescanAll(); });
    box->addWidget(rebuild, 0, Qt::AlignLeft);
#ifdef Q_OS_LINUX
    auto *restart = button(I18n::text("Restart Ser&vice"), static_cast<bool>(a.restartService));
    restart->setObjectName(QStringLiteral("restartService"));
    Tooltips::set(restart, QStringLiteral("Restart the system indexing service with saved settings and discover mount changes. Requires administrator authorization. Pending edits remain unapplied."), QStringLiteral("options/indexes/restart"));
    if (a.restartService) QObject::connect(restart, &QPushButton::clicked, restart, a.restartService);
    box->addWidget(restart, 0, Qt::AlignLeft);
#endif
    box->addStretch(1);
    // The service as the window sees it (the Options dialog fills this in).
    auto *status = new QLabel(I18n::text("Service: not checked"));
    status->setObjectName(QStringLiteral("serviceStatus"));
    status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    box->addWidget(status);
    box->addWidget(reason(QStringLiteral("Metadata sort indexes are built on demand for broad searches, updated incrementally and persisted. A shared 256 MiB budget evicts least-used orderings; smaller searches use ordinary sorting. The journal keeps at most 100000 entries. Socket: ") + a.socketPath));
    w->setProperty("storeEditable", fieldsEditable);
    if (fieldsEditable) w->setProperty("storeSaved", storeLines(w));
    return withHelp(w, QStringLiteral("root"));
}

// FAT, NTFS, ReFS and Network Drives: the volumes of the kind that are mounted, and what E0 asks for each.
#ifdef Q_OS_WIN
namespace {
QStringList configValues(const QString &key);
constexpr int IncludeRole = Qt::UserRole + 3, OnlyRole = Qt::UserRole + 4, VolumeMonitorRole = Qt::UserRole + 5;
// A volume's USN journal: on, its sizes in KB, loaded into the recent changes; and what it was when the page opened.
constexpr int UsnRole = Qt::UserRole + 11, UsnMaxRole = Qt::UserRole + 12, UsnDeltaRole = Qt::UserRole + 13, UsnRecentRole = Qt::UserRole + 14,
              UsnSavedRole = Qt::UserRole + 15;
constexpr int NetUserRole = Qt::UserRole + 6, NetPasswordRole = Qt::UserRole + 7, NetOnlyRole = Qt::UserRole + 8, NetMapRole = Qt::UserRole + 9,
              NetRefreshRole = Qt::UserRole + 10;
// A volume that had a `volume` line including it (-add-volume, -volumes): the line is kept while it stays included.
constexpr int IncludeLineRole = Qt::UserRole + 16;
// The FAT and Network Drives pages: the change buffer in KB, Rescan on full buffer, Update every so many minutes (0:
// never), Fast rescan (`| buffer KB`, `| no-rescan-on-full`, `| update N`, `| fast-rescan`).
constexpr int VolumeBufferRole = Qt::UserRole + 17, VolumeRescanFullRole = Qt::UserRole + 18, VolumeUpdateRole = Qt::UserRole + 19,
              VolumeFastRole = Qt::UserRole + 20;
// "Rescan ... at", as the settings file has it (`day 03:00`, `sunday 03:00`; empty: not).
constexpr int VolumeAtRole = Qt::UserRole + 24;

// The two lists of "Rescan [every day] at [03:00]".
struct DayAndHour {
    QComboBox *day, *hour;

    explicit DayAndHour(const QString &object) : day(new QComboBox), hour(new QComboBox) {
        static const char *const names[] = {"sunday", "monday", "tuesday", "wednesday", "thursday", "friday", "saturday"};
        day->setObjectName(object + QStringLiteral("Day"));
        hour->setObjectName(object + QStringLiteral("Hour"));
        day->addItem(I18n::text("Every day"), QStringLiteral("day"));
        QString language = qApp->property("everywhereDisplayLanguage").toString();
        if (language.startsWith(QLatin1String("ku_"))) language = QStringLiteral("ckb_IQ");  // Qt has no days in it
        const QLocale locale(language.isEmpty() ? QStringLiteral("en_US") : language);
        // Qt counts from Monday to Sunday, 7.
        for (int i = 0; i < 7; ++i) day->addItem(locale.standaloneDayName(i == 0 ? 7 : i), QLatin1String(names[i]));
        for (int i = 0; i < 24; ++i) hour->addItem(QStringLiteral("%1:00").arg(i, 2, 10, QLatin1Char('0')));
        setSpokenName(day, QStringLiteral("Res&can"));
        setSpokenName(hour, QStringLiteral("Res&can"), QStringLiteral("at"));
        set({});
    }
    QString value() const { return day->currentData().toString() + QLatin1Char(' ') + hour->currentText(); }
    void set(const QString &value) const {
        const QSignalBlocker a(day), b(hour);
        const QString name = value.section(QLatin1Char(' '), 0, 0).toLower(), time = value.section(QLatin1Char(' '), 1).trimmed();
        day->setCurrentIndex(qMax(0, day->findData(name)));
        // The settings file can have another minute than the list.
        if (!time.isEmpty() && hour->findText(time) < 0) hour->addItem(time);
        hour->setCurrentIndex(hour->findText(time.isEmpty() ? QStringLiteral("03:00") : time));
    }
    void enable(bool on) const {
        day->setEnabled(on);
        hour->setEnabled(on);
    }
    QHBoxLayout *row(QAbstractButton *choice) const {
        auto *line = new QHBoxLayout;
        line->addWidget(choice);
        line->addWidget(day);
        line->addWidget(new QLabel(I18n::text("at")));
        line->addWidget(hour);
        line->addStretch(1);
        return line;
    }
};

// Whether the drive modes index the fixed NTFS volumes without a `volume` line (`auto-include-ntfs`, on by default).
bool ntfsAutomatic() {
    const QStringList v = configValues(QStringLiteral("auto-include-ntfs"));
    return v.isEmpty() || v.last() != QLatin1String("no");
}

// The volume pages' settings for one volume, from `volume = D: | exclude | only ... | no-monitor` lines.
void loadVolume(QListWidgetItem *item, const QString &drive, const QString &kind) {
    // With automatic inclusion of fixed NTFS volumes off, one is included only by its line.
    item->setData(IncludeRole, kind != QLatin1String("ntfs") || ntfsAutomatic());
    item->setData(IncludeLineRole, false);
    item->setData(VolumeBufferRole, 64);
    item->setData(VolumeRescanFullRole, true);
    item->setData(VolumeUpdateRole, 0);
    item->setData(VolumeFastRole, false);
    item->setData(VolumeAtRole, QString());
    item->setData(OnlyRole, QString());
    item->setData(VolumeMonitorRole, true);
    item->setData(UsnRole, false);
    item->setData(UsnMaxRole, 32768);
    item->setData(UsnDeltaRole, 8192);
    item->setData(UsnRecentRole, false);
    for (const QString &value : configValues(QStringLiteral("usn"))) {
        const QStringList parts = value.split(QLatin1Char('|'));
        if (parts.value(0).trimmed().remove(QLatin1Char('\\')).compare(drive, Qt::CaseInsensitive) != 0) continue;
        item->setData(UsnRole, true);
        for (const QString &part : parts.mid(1)) {
            const QString p = part.trimmed();
            if (p.startsWith(QLatin1String("max "))) item->setData(UsnMaxRole, p.mid(4).toInt());
            else if (p.startsWith(QLatin1String("delta "))) item->setData(UsnDeltaRole, p.mid(6).toInt());
            else if (p == QLatin1String("recent")) item->setData(UsnRecentRole, true);
        }
    }
    item->setData(UsnSavedRole, QStringLiteral("%1 %2 %3").arg(item->data(UsnRole).toBool()).arg(item->data(UsnMaxRole).toInt()).arg(item->data(UsnDeltaRole).toInt()));
    for (const QString &value : configValues(QStringLiteral("volume"))) {
        const QStringList parts = value.split(QLatin1Char('|'));
        if (parts.value(0).trimmed().remove(QLatin1Char('\\')).compare(drive, Qt::CaseInsensitive) != 0) continue;
        item->setData(IncludeRole, true);
        item->setData(IncludeLineRole, true);
        for (const QString &part : parts.mid(1)) {
            const QString p = part.trimmed();
            if (p == QLatin1String("exclude")) {
                item->setData(IncludeRole, false);
                item->setData(IncludeLineRole, false);
            }
            else if (p == QLatin1String("no-monitor")) item->setData(VolumeMonitorRole, false);
            else if (p.startsWith(QLatin1String("only "))) item->setData(OnlyRole, p.mid(5).trimmed());
            else if (p.startsWith(QLatin1String("buffer "))) item->setData(VolumeBufferRole, p.mid(7).toInt());
            else if (p == QLatin1String("no-rescan-on-full")) item->setData(VolumeRescanFullRole, false);
            else if (p.startsWith(QLatin1String("update "))) item->setData(VolumeUpdateRole, p.mid(7).toInt());
            else if (p.startsWith(QLatin1String("at "))) item->setData(VolumeAtRole, p.mid(3).trimmed());
            else if (p == QLatin1String("fast-rescan")) item->setData(VolumeFastRole, true);
        }
    }
}
}  // namespace
#endif

QWidget *volumes(const QString &kind, const Actions &a) {
    QVBoxLayout *box;
    QWidget *w = root(&box);
    const bool journal = kind == QLatin1String("ntfs") || kind == QLatin1String("refs");
#ifdef Q_OS_WIN
    const bool network = kind == QLatin1String("network");
    auto *volumes = new QListWidget;
    volumes->setObjectName(QStringLiteral("volumes:") + kind);
    for (const Volume &volume : volumesOf(kind)) {
        QString description = volume.type;
        if (!volume.device.isEmpty())
            description = description.isEmpty() ? volume.device : description + QStringLiteral(", ") + volume.device;
        const QString root = QDir::toNativeSeparators(volume.mountPoint);
        auto *item = new QListWidgetItem(description.isEmpty() ? root : QStringLiteral("%1   (%2)").arg(root, description), volumes);
        item->setData(Qt::UserRole, volume.mountPoint);
        loadVolume(item, root.left(2), kind);
    }
    // Which volumes the drive modes index beside the fixed NTFS ones.
    if (!kind.isEmpty()) {
        const QStringList fixedKinds = configValues(QStringLiteral("auto-include-fixed")).join(QLatin1Char(',')).split(QLatin1Char(','), Qt::SkipEmptyParts);
        const QStringList removableKinds = configValues(QStringLiteral("auto-include-removable")).join(QLatin1Char(',')).split(QLatin1Char(','), Qt::SkipEmptyParts);
        auto contains = [](const QStringList &list, const QString &k) {
            for (const QString &item : list)
                if (item.trimmed() == k) return true;
            return false;
        };
        if (network) {
            auto *autoNetwork = check(I18n::text("Automaticall&y include new mapped network drives"),
                                      configValues(QStringLiteral("auto-include-network")).value(0) == QLatin1String("yes"), true);
            autoNetwork->setObjectName(QStringLiteral("autoNetwork"));
            box->addWidget(autoNetwork);
        } else {
            auto *autoFixed = check(I18n::text("Automatically include new &fixed volumes"), kind == QLatin1String("ntfs") ? ntfsAutomatic() : contains(fixedKinds, kind), true);
            autoFixed->setObjectName(QStringLiteral("autoFixed:") + kind);
            if (kind == QLatin1String("ntfs")) {
                Tooltips::set(autoFixed, I18n::text("On, the drive modes index every fixed NTFS volume and Include in database leaves one out; off, only the volumes marked Include in database are indexed."),
                              QStringLiteral("options/autoFixedNtfs"));
                // Turned back on, the volumes without a line of their own are included again.
                QObject::connect(autoFixed, &QCheckBox::toggled, volumes, [volumes](bool on) {
                    if (!on) return;
                    for (int i = 0; i < volumes->count(); ++i)
                        if (!volumes->item(i)->data(IncludeLineRole).toBool()) volumes->item(i)->setData(IncludeRole, true);
                    if (volumes->currentItem()) emit volumes->currentItemChanged(volumes->currentItem(), volumes->currentItem());
                });
            }
            box->addWidget(autoFixed);
            auto *autoRemovable = check(I18n::text("Automaticall&y include new removable volumes"), contains(removableKinds, kind), true);
            autoRemovable->setObjectName(QStringLiteral("autoRemovable:") + kind);
            box->addWidget(autoRemovable);
        }
        // Everything's defaults: on for NTFS, off for the rest.
        const QString removeKind = network ? QStringLiteral("network") : kind;
        const QStringList removeLines = configValues(QStringLiteral("auto-remove-offline"));
        const bool removeOn = removeLines.isEmpty() ? removeKind == QLatin1String("ntfs")
                                                    : contains(removeLines.join(QLatin1Char(',')).split(QLatin1Char(',')), removeKind);
        auto *offline = check(network ? I18n::text("Automatically remo&ve offline mapped network drives") : I18n::text("Automatically remo&ve offline volumes"), removeOn, true);
        offline->setObjectName(QStringLiteral("autoRemove:") + removeKind);
        Tooltips::set(offline, I18n::text("On, a volume that is not there leaves the index at the next scan; off, its files stay in the index until it is back."),
                      QStringLiteral("options/autoRemoveOffline"));
        box->addWidget(offline);
    }
    box->addWidget(labelFor(network ? I18n::text("Mapped networ&k drives:") : I18n::text("&Local volumes:"), volumes));
    auto *select = button(I18n::text("&Index Selected Volume"));
    if (a.indexVolume && (!network || a.indexNetworkVolumes)) {
        QObject::connect(volumes, &QListWidget::currentItemChanged, select,
                         [select](QListWidgetItem *item) { select->setEnabled(item != nullptr); });
        QObject::connect(select, &QPushButton::clicked, w, [volumes, a] {
            if (const auto *item = volumes->currentItem()) a.indexVolume(item->data(Qt::UserRole).toString());
        });
    }
    auto *rescan = button(I18n::text("&Rescan Current Index"), static_cast<bool>(a.rescanAll));
    if (a.rescanAll) QObject::connect(rescan, &QPushButton::clicked, w, a.rescanAll);
    auto *middle = new QHBoxLayout;
    middle->addWidget(volumes, 1);
    auto *column = new QVBoxLayout;
    column->addWidget(select);
    // FAT and mapped drives have no journal to follow: one of them can be read again on its own.
    const bool scheduled = network || kind == QLatin1String("fat");
    if (scheduled) {
        auto *now = button(I18n::text("Rescan N&ow"));
        now->setObjectName(QStringLiteral("volumeRescanNow:") + kind);
        if (a.rescanMount) {
            QObject::connect(volumes, &QListWidget::currentItemChanged, now, [now](QListWidgetItem *item) { now->setEnabled(item != nullptr); });
            QObject::connect(now, &QPushButton::clicked, w, [volumes, a] {
                if (const auto *item = volumes->currentItem()) a.rescanMount(item->data(Qt::UserRole).toString());
            });
        }
        column->addWidget(now);
    }
    column->addWidget(rescan);
    column->addStretch(1);
    middle->addLayout(column);
    box->addLayout(middle, 1);
    if (!kind.isEmpty()) {
        // The selected volume's settings, kept with it until Apply.
        auto *include = check(I18n::text("&Include in database"), true, false);
        include->setObjectName(QStringLiteral("volumeInclude:") + kind);
        auto *only = edit(QString(), false);
        only->setObjectName(QStringLiteral("volumeOnly:") + kind);
        only->setPlaceholderText(I18n::text("Every folder; or folders separated by ;"));
        auto *onlyRow = new QHBoxLayout;
        onlyRow->addWidget(labelFor(scheduled ? I18n::text("Inclu&de only:") : I18n::text("Include &only:"), only, true));
        onlyRow->addWidget(only, 1);
        auto *monitor = check(I18n::text("&Monitor changes"), true, false);
        monitor->setObjectName(QStringLiteral("volumeMonitor:") + kind);
        box->addWidget(include);
        box->addLayout(onlyRow);
        QCheckBox *usn = nullptr, *recent = nullptr;
        QSpinBox *usnMax = nullptr, *usnDelta = nullptr;
        if (journal) {
            usn = check(I18n::text("Enable &USN Journal"), false, false);
            usn->setObjectName(QStringLiteral("usnEnable:") + kind);
            Tooltips::set(usn, I18n::text("Windows records each change of the volume in its USN journal. Turning it on or changing its size asks for administrator rights."),
                          QStringLiteral("options/usnEnable"));
            auto size = [&](const char *name, int value) {
                auto *spin = new QSpinBox;
                spin->setObjectName(QLatin1String(name) + kind);
                spin->setRange(64, 4 << 20);
                spin->setValue(value);
                spin->setSuffix(QStringLiteral(" KB"));
                spin->setEnabled(false);
                return spin;
            };
            usnMax = size("usnMax:", 32768);
            usnDelta = size("usnDelta:", 8192);
            if (kind == QLatin1String("refs")) {
                // ReFS keeps at least 32 MB and has no allocation delta.
                usnMax->setMinimum(32768);
                Tooltips::set(usnDelta, I18n::text("ReFS does not use an allocation delta; the value is kept for NTFS volumes."), QStringLiteral("options/usnDeltaRefs"));
            }
            recent = check(I18n::text("Load USN Journal into the Recent &Changes database"), false, false);
            recent->setObjectName(QStringLiteral("usnRecent:") + kind);
            auto *sizes = new QFormLayout;
            sizes->addRow(I18n::text("Maximum &size:"), usnMax);
            sizes->addRow(I18n::text("Allocation &delta:"), usnDelta);
            box->addWidget(usn);
            box->addLayout(sizes);
            box->addWidget(recent);
        }
        box->addWidget(monitor);
        // FAT and mapped drives are followed by a directory watch: its buffer, what a full one does, and a schedule.
        QSpinBox *buffer = nullptr, *updateMinutes = nullptr;
        QCheckBox *rescanFull = nullptr, *update = nullptr, *fast = nullptr, *atTime = nullptr;
        std::optional<DayAndHour> at;
        if (scheduled) {
            buffer = new QSpinBox;
            buffer->setObjectName(QStringLiteral("volumeBuffer:") + kind);
            buffer->setRange(4, 64 * 1024);
            buffer->setValue(64);
            buffer->setSuffix(QStringLiteral(" KB"));
            buffer->setEnabled(false);
            auto *bufferRow = new QHBoxLayout;
            bufferRow->addWidget(labelFor(I18n::text("Buffer si&ze:"), buffer, true));
            bufferRow->addWidget(buffer);
            bufferRow->addStretch(1);
            box->addLayout(bufferRow);
            rescanFull = check(I18n::text("Rescan on full &buffer"), true, false);
            rescanFull->setObjectName(QStringLiteral("volumeRescanFull:") + kind);
            box->addWidget(rescanFull);
            if (network) {
                fast = check(I18n::text("&Fast rescan"), false, false);
                fast->setObjectName(QStringLiteral("volumeFast:") + kind);
                Tooltips::set(fast, I18n::text("A scheduled update reads only the folders whose date changed."), QStringLiteral("options/volumeFast"));
                box->addWidget(fast);
            }
            update = check(I18n::text("&Update every"), false, false);
            update->setObjectName(QStringLiteral("volumeUpdate:") + kind);
            updateMinutes = new QSpinBox;
            updateMinutes->setObjectName(QStringLiteral("volumeUpdateMinutes:") + kind);
            setSpokenName(updateMinutes, QStringLiteral("&Update every"));
            updateMinutes->setRange(1, 7 * 24 * 60);
            updateMinutes->setValue(60);
            updateMinutes->setSuffix(I18n::text(" minutes"));
            updateMinutes->setEnabled(false);
            auto *updateRow = new QHBoxLayout;
            updateRow->addWidget(update);
            updateRow->addWidget(updateMinutes);
            updateRow->addStretch(1);
            box->addLayout(updateRow);
            atTime = check(I18n::text("Res&can"), false, false);
            atTime->setObjectName(QStringLiteral("volumeAt:") + kind);
            at.emplace(QStringLiteral("volumeAt:%1:").arg(kind));
            at->enable(false);
            box->addLayout(at->row(atTime));
        }
        auto show = [=](QListWidgetItem *item) {
            for (QWidget *control : std::initializer_list<QWidget *>{include, only, monitor}) control->setEnabled(item != nullptr);
            if (buffer) {
                for (QWidget *control : std::initializer_list<QWidget *>{buffer, rescanFull, update, atTime}) control->setEnabled(item != nullptr);
                if (fast) fast->setEnabled(item != nullptr);
                updateMinutes->setEnabled(item && item->data(VolumeUpdateRole).toInt() > 0);
                at->enable(item && !item->data(VolumeAtRole).toString().isEmpty());
                if (item) {
                    const QSignalBlocker a(buffer), b(rescanFull), c(update), d(updateMinutes), f(atTime);
                    atTime->setChecked(!item->data(VolumeAtRole).toString().isEmpty());
                    at->set(item->data(VolumeAtRole).toString());
                    buffer->setValue(item->data(VolumeBufferRole).toInt());
                    rescanFull->setChecked(item->data(VolumeRescanFullRole).toBool());
                    const int minutes = item->data(VolumeUpdateRole).toInt();
                    update->setChecked(minutes > 0);
                    if (minutes > 0) updateMinutes->setValue(minutes);
                    if (fast) {
                        const QSignalBlocker e(fast);
                        fast->setChecked(item->data(VolumeFastRole).toBool());
                    }
                }
            }
            if (usn) {
                usn->setEnabled(item != nullptr);
                const bool on = item && item->data(UsnRole).toBool();
                for (QWidget *control : std::initializer_list<QWidget *>{usnMax, usnDelta, recent}) control->setEnabled(on);
            }
            if (!item) return;
            const QSignalBlocker x(include), y(only), z(monitor);
            include->setChecked(item->data(IncludeRole).toBool());
            only->setText(item->data(OnlyRole).toString());
            monitor->setChecked(item->data(VolumeMonitorRole).toBool());
            if (usn) {
                const QSignalBlocker a(usn), b(usnMax), c(usnDelta), d(recent);
                usn->setChecked(item->data(UsnRole).toBool());
                usnMax->setValue(item->data(UsnMaxRole).toInt());
                usnDelta->setValue(item->data(UsnDeltaRole).toInt());
                recent->setChecked(item->data(UsnRecentRole).toBool());
            }
        };
        auto keep = [=] {
            if (QListWidgetItem *item = volumes->currentItem()) {
                item->setData(IncludeRole, include->isChecked());
                item->setData(OnlyRole, only->text().trimmed());
                item->setData(VolumeMonitorRole, monitor->isChecked());
                if (buffer) {
                    item->setData(VolumeBufferRole, buffer->value());
                    item->setData(VolumeRescanFullRole, rescanFull->isChecked());
                    item->setData(VolumeUpdateRole, update->isChecked() ? updateMinutes->value() : 0);
                    updateMinutes->setEnabled(update->isChecked());
                    item->setData(VolumeAtRole, atTime->isChecked() ? at->value() : QString());
                    at->enable(atTime->isChecked());
                    if (fast) item->setData(VolumeFastRole, fast->isChecked());
                }
                if (usn) {
                    item->setData(UsnRole, usn->isChecked());
                    item->setData(UsnMaxRole, usnMax->value());
                    item->setData(UsnDeltaRole, usnDelta->value());
                    item->setData(UsnRecentRole, recent->isChecked());
                    for (QWidget *control : std::initializer_list<QWidget *>{usnMax, usnDelta, recent}) control->setEnabled(usn->isChecked());
                }
            }
        };
        QObject::connect(volumes, &QListWidget::currentItemChanged, w, show);
        QObject::connect(include, &QCheckBox::toggled, w, keep);
        QObject::connect(only, &QLineEdit::textChanged, w, keep);
        QObject::connect(monitor, &QCheckBox::toggled, w, keep);
        if (buffer) {
            QObject::connect(buffer, &QSpinBox::valueChanged, w, keep);
            QObject::connect(rescanFull, &QCheckBox::toggled, w, keep);
            // After an interval or at an hour, one of them, as in Everything.
            QObject::connect(update, &QCheckBox::toggled, atTime, [atTime](bool on) { if (on) atTime->setChecked(false); });
            QObject::connect(atTime, &QCheckBox::toggled, update, [update](bool on) { if (on) update->setChecked(false); });
            QObject::connect(update, &QCheckBox::toggled, w, keep);
            QObject::connect(atTime, &QCheckBox::toggled, w, keep);
            for (QComboBox *choice : {at->day, at->hour}) QObject::connect(choice, &QComboBox::currentIndexChanged, w, keep);
            QObject::connect(updateMinutes, &QSpinBox::valueChanged, w, keep);
            if (fast) QObject::connect(fast, &QCheckBox::toggled, w, keep);
        }
        if (usn) {
            QObject::connect(usn, &QCheckBox::toggled, w, keep);
            QObject::connect(usnMax, &QSpinBox::valueChanged, w, keep);
            QObject::connect(usnDelta, &QSpinBox::valueChanged, w, keep);
            QObject::connect(recent, &QCheckBox::toggled, w, keep);
        }
    }
    if (network && !a.indexNetworkVolumes)
        box->addWidget(reason(I18n::text("Mapped drives can be indexed in Manual or Administrator mode.")));
    else if (!kind.isEmpty())
        box->addWidget(reason(I18n::text("These settings shape the index of the drive modes and of a chosen folder on the volume, applied by restarting it.")));
    else
        box->addWidget(reason(I18n::text("Selecting a volume replaces the current scan location.")));
    if (kind.isEmpty()) box->addWidget(reason(I18n::text("Use Index > Choose Indexed Folder to index an individual folder.")));
    return w;
#else
    const QString name = kind == QLatin1String("fat") ? QStringLiteral("FAT/FAT32/exFAT") : (kind == QLatin1String("ntfs") ? QStringLiteral("NTFS") : QStringLiteral("ReFS"));
    box->addWidget(check(I18n::text("Automatically include new &fixed volumes"), true));
    box->addWidget(check(I18n::text("Automaticall&y include new removable volumes"), true));
    box->addWidget(check(I18n::text("Automatically remo&ve offline volumes"), false));
    // (A volume with a journal is not rescanned from here.)
    auto *rescanVolume = journal ? nullptr : button(I18n::text("Rescan N&ow"));
    auto *volumeList = volumeList_(kind, rescanVolume, a);
    box->addWidget(labelFor(I18n::text("&Local %1 volumes:").arg(name), volumeList));
    auto *middle = new QHBoxLayout;
    middle->addWidget(volumeList, 1);
    auto *column = new QVBoxLayout;
    column->addWidget(button(I18n::text("&Remove")));
    if (!journal) {
        column->addWidget(rescanVolume);
        auto *all = button(I18n::text("Rescan All &Now"), static_cast<bool>(a.rescanAll));
        if (a.rescanAll) QObject::connect(all, &QPushButton::clicked, all, [a] { a.rescanAll(); });
        column->addWidget(all);
    }
    column->addStretch(1);
    middle->addLayout(column);
    box->addLayout(middle, 1);
    box->addWidget(check(I18n::text("&Include in database"), true));
    auto *only = edit();
    auto *onlyRow = new QHBoxLayout;
    onlyRow->addWidget(labelFor(journal ? I18n::text("Include &only:") : I18n::text("Inclu&de only:"), only, false));
    onlyRow->addWidget(only, 1);
    box->addLayout(onlyRow);
    if (journal) {
        box->addWidget(check(I18n::text("Enable &USN Journal"), false));
        box->addLayout(numberRow(I18n::text("Maximum &size:"), QString(), 0));
        box->addLayout(numberRow(I18n::text("Allocation &delta:"), QString(), 0));
        box->addWidget(check(I18n::text("Load USN Journal into the Recent &Changes database"), false));
        box->addWidget(check(I18n::text("&Monitor changes"), true));
        box->addWidget(reason(QStringLiteral("USN journals are a Windows feature. A volume of this kind that is mounted here is read by the service like any other.")));
    } else {
        box->addWidget(rescanBox(I18n::text("Settings for the volume"), false));
        box->addWidget(reason(QString::fromLatin1(WhyFixed)));
    }
    return withHelp(w, kind);
#endif
}

// Folders: the places that are indexed (E0 lists the folders it was given; the service's are the mounted file systems).
namespace {
// The config file's values for one key, in order.
QStringList configValues(const QString &key) {
    QStringList out;
    QFile conf(excludeConfigPath());
    if (!conf.open(QIODevice::ReadOnly | QIODevice::Text)) return out;
    while (!conf.atEnd()) {
        const QString line = QString::fromUtf8(conf.readLine()).trimmed();
        const int eq = line.indexOf(QLatin1Char('='));
        if (eq > 0 && !line.startsWith(QLatin1Char('#')) && line.left(eq).trimmed() == key) out << line.mid(eq + 1).trimmed();
    }
    return out;
}
}  // namespace

#ifdef Q_OS_WIN
namespace {
constexpr int MonitorRole = Qt::UserRole + 1, RescanRole = Qt::UserRole + 2;
// A folder's change buffer in KB, Rescan on full buffer and Fast rescan (`| buffer KB`, `| no-rescan-on-full`, `| fast-rescan`).
constexpr int FolderBufferRole = Qt::UserRole + 21, FolderRescanFullRole = Qt::UserRole + 22, FolderFastRole = Qt::UserRole + 23;
// "Rescan ... at" (`| at day 03:00`) and Index subfolders (`| no-subfolders` when off).
constexpr int FolderAtRole = Qt::UserRole + 24, FolderSubfoldersRole = Qt::UserRole + 25;

void folderDefaults(QListWidgetItem *item) {
    item->setData(MonitorRole, true);
    item->setData(RescanRole, 0);
    item->setData(FolderBufferRole, 64);
    item->setData(FolderRescanFullRole, true);
    item->setData(FolderFastRole, false);
    item->setData(FolderAtRole, QString());
    item->setData(FolderSubfoldersRole, true);
}

// The lines for the extra folders and the file lists a page shows.
QString extraLines(QWidget *root) {
    QString out;
    if (auto *folders = root->findChild<QListWidget *>(QStringLiteral("extraFolders")))
        for (int i = 0; i < folders->count(); ++i) {
            const QListWidgetItem *item = folders->item(i);
            QString line = QStringLiteral("folder = %1").arg(item->text());
            if (!item->data(MonitorRole).toBool()) line += QStringLiteral(" | no-monitor");
            if (item->data(RescanRole).toInt() > 0) line += QStringLiteral(" | rescan %1").arg(item->data(RescanRole).toInt());
            if (item->data(FolderBufferRole).toInt() != 64) line += QStringLiteral(" | buffer %1").arg(item->data(FolderBufferRole).toInt());
            if (!item->data(FolderRescanFullRole).toBool()) line += QStringLiteral(" | no-rescan-on-full");
            if (item->data(FolderFastRole).toBool()) line += QStringLiteral(" | fast-rescan");
            if (!item->data(FolderAtRole).toString().isEmpty()) line += QStringLiteral(" | at %1").arg(item->data(FolderAtRole).toString());
            // A line a test or an older page made has no such data: its folders are indexed whole.
            if (const QVariant subfolders = item->data(FolderSubfoldersRole); subfolders.isValid() && !subfolders.toBool()) line += QStringLiteral(" | no-subfolders");
            out += line + QLatin1Char('\n');
        }
    if (auto *lists = root->findChild<QListWidget *>(QStringLiteral("extraFileLists")))
        out += fileListLines(lists);
    // The volume pages: each volume whose settings are not the defaults, and the automatic ones.
    QStringList fixed, removable;
    bool network = false;
    const auto *ntfsBox = root->findChild<QCheckBox *>(QStringLiteral("autoFixed:ntfs"));
    const bool ntfsExplicit = ntfsBox && !ntfsBox->isChecked();
    for (const QString &kind : {QStringLiteral("ntfs"), QStringLiteral("refs"), QStringLiteral("fat"), QStringLiteral("network")}) {
        if (auto *volumes = root->findChild<QListWidget *>(QStringLiteral("volumes:") + kind))
            for (int i = 0; i < volumes->count(); ++i) {
                const QListWidgetItem *item = volumes->item(i);
                const bool include = item->data(IncludeRole).toBool(), monitor = item->data(VolumeMonitorRole).toBool();
                const QString only = item->data(OnlyRole).toString();
                if (item->data(UsnRole).toBool()) {
                    QString usn = QStringLiteral("usn = %1 | max %2 | delta %3").arg(item->data(Qt::UserRole).toString().left(2).toUpper())
                                      .arg(item->data(UsnMaxRole).toInt()).arg(item->data(UsnDeltaRole).toInt());
                    if (item->data(UsnRecentRole).toBool()) usn += QStringLiteral(" | recent");
                    out += usn + QLatin1Char('\n');
                }
                // An included volume needs its line when it had one, or when fixed NTFS volumes are not included on their own.
                const bool ntfsListed = ntfsExplicit && kind == QLatin1String("ntfs");
                QString watch;
                if (item->data(VolumeBufferRole).toInt() != 64) watch += QStringLiteral(" | buffer %1").arg(item->data(VolumeBufferRole).toInt());
                if (!item->data(VolumeRescanFullRole).toBool()) watch += QStringLiteral(" | no-rescan-on-full");
                if (item->data(VolumeUpdateRole).toInt() > 0) watch += QStringLiteral(" | update %1").arg(item->data(VolumeUpdateRole).toInt());
                if (item->data(VolumeFastRole).toBool()) watch += QStringLiteral(" | fast-rescan");
                if (!item->data(VolumeAtRole).toString().isEmpty()) watch += QStringLiteral(" | at %1").arg(item->data(VolumeAtRole).toString());
                const bool plain = monitor && only.isEmpty() && watch.isEmpty();
                if (include && plain && !item->data(IncludeLineRole).toBool() && !ntfsListed) continue;
                // Without automatic inclusion a volume is out unless listed: no exclude line is needed.
                if (!include && plain && ntfsListed) continue;
                QString line = QStringLiteral("volume = %1").arg(item->data(Qt::UserRole).toString().left(2).toUpper());
                if (!include) line += QStringLiteral(" | exclude");
                if (!only.isEmpty()) line += QStringLiteral(" | only %1").arg(only);
                if (!monitor) line += QStringLiteral(" | no-monitor");
                line += watch;
                out += line + QLatin1Char('\n');
            }
        if (auto *box = root->findChild<QCheckBox *>(QStringLiteral("autoFixed:") + kind); box && kind != QLatin1String("ntfs") && box->isChecked()) fixed << kind;
        if (auto *box = root->findChild<QCheckBox *>(QStringLiteral("autoRemovable:") + kind); box && box->isChecked()) removable << kind;
    }
    if (auto *box = root->findChild<QCheckBox *>(QStringLiteral("autoNetwork"))) network = box->isChecked();
    if (!fixed.isEmpty()) out += QStringLiteral("auto-include-fixed = %1\n").arg(fixed.join(QStringLiteral(", ")));
    if (!removable.isEmpty()) out += QStringLiteral("auto-include-removable = %1\n").arg(removable.join(QStringLiteral(", ")));
    if (network) out += QStringLiteral("auto-include-network = yes\n");
    if (ntfsExplicit) out += QStringLiteral("auto-include-ntfs = no\n");
    // Which kinds' offline volumes leave the index, when a volume page is shown: written unless it is Everything's
    // default (NTFS only). A page not shown keeps what the file says.
    const QStringList removeLines = configValues(QStringLiteral("auto-remove-offline"));
    const QStringList removeWas = removeLines.join(QLatin1Char(',')).remove(QLatin1Char(' ')).split(QLatin1Char(','), Qt::SkipEmptyParts);
    QStringList remove;
    for (const QString kind : {QStringLiteral("ntfs"), QStringLiteral("refs"), QStringLiteral("fat"), QStringLiteral("network")}) {
        const auto *box = root->findChild<QCheckBox *>(QStringLiteral("autoRemove:") + kind);
        if (box ? box->isChecked() : removeLines.isEmpty() ? kind == QLatin1String("ntfs") : removeWas.contains(kind)) remove << kind;
    }
    if (remove != QStringList{QStringLiteral("ntfs")}) out += QStringLiteral("auto-remove-offline = %1\n").arg(remove.join(QStringLiteral(", ")));
    if (QWidget *props = root->objectName() == QLatin1String("propertiesPage") ? root : root->findChild<QWidget *>(QStringLiteral("propertiesPage"))) {
        out += propertyLines(props);
    }
    if (auto *servers = root->findChild<QListWidget *>(QStringLiteral("networkIndexes")))
        for (int i = 0; i < servers->count(); ++i) {
            const QListWidgetItem *item = servers->item(i);
            QString line = QStringLiteral("network-index = %1").arg(item->text());
            const auto add = [&](const char *key, const QString &value) {
                if (!value.isEmpty()) line += QStringLiteral(" | %1 %2").arg(QLatin1String(key), value);
            };
            add("user", item->data(NetUserRole).toString());
            add("password", item->data(NetPasswordRole).toString());
            add("only", item->data(NetOnlyRole).toString());
            add("map", item->data(NetMapRole).toString());
            if (item->data(NetRefreshRole).toInt() > 0) add("refresh", QString::number(item->data(NetRefreshRole).toInt()));
            out += line + QLatin1Char('\n');
        }
    return out;
}
}  // namespace

QWidget *extraFoldersBox(const Actions &a) {
    auto *g = new QGroupBox(I18n::text("More folders"));
    g->setObjectName(QStringLiteral("extraFoldersBox"));
    auto *v = new QVBoxLayout(g);
    auto *list = new QListWidget;
    list->setObjectName(QStringLiteral("extraFolders"));
    setSpokenName(list, QStringLiteral("More folders"));
    for (const QString &value : configValues(QStringLiteral("folder"))) {
        const QStringList parts = value.split(QLatin1Char('|'));
        auto *item = new QListWidgetItem(parts.value(0).trimmed(), list);
        folderDefaults(item);
        for (const QString &part : parts.mid(1)) {
            const QString p = part.trimmed();
            if (p == QLatin1String("no-monitor")) item->setData(MonitorRole, false);
            else if (p.startsWith(QLatin1String("rescan "))) item->setData(RescanRole, p.mid(7).toInt());
            else if (p.startsWith(QLatin1String("buffer "))) item->setData(FolderBufferRole, p.mid(7).toInt());
            else if (p == QLatin1String("no-rescan-on-full")) item->setData(FolderRescanFullRole, false);
            else if (p == QLatin1String("fast-rescan")) item->setData(FolderFastRole, true);
            else if (p == QLatin1String("no-subfolders")) item->setData(FolderSubfoldersRole, false);
            else if (p.startsWith(QLatin1String("at "))) item->setData(FolderAtRole, p.mid(3).trimmed());
        }
    }
    v->addWidget(labelFor(I18n::text("&Folders indexed beside the drives or the chosen folder:"), list));
    auto *row = new QHBoxLayout;
    row->addWidget(list, 1);
    auto *column = new QVBoxLayout;
    auto *add = button(I18n::text("A&dd..."), true);
    add->setObjectName(QStringLiteral("extraFolderAdd"));
    auto *remove = button(I18n::text("&Remove"), true);
    remove->setObjectName(QStringLiteral("extraFolderRemove"));
    auto *custom = button(I18n::text("Add C&ustom..."), true);
    custom->setObjectName(QStringLiteral("extraFolderAddCustom"));
    auto *now = button(I18n::text("Rescan N&ow"));
    now->setObjectName(QStringLiteral("extraFolderRescanNow"));
    column->addWidget(add);
    column->addWidget(custom);
    column->addWidget(remove);
    column->addWidget(now);
    column->addStretch(1);
    row->addLayout(column);
    v->addLayout(row);
    auto *subfolders = check(I18n::text("&Index subfolders"), true, true);
    subfolders->setObjectName(QStringLiteral("extraFolderSubfolders"));
    v->addWidget(subfolders);
    auto *monitor = check(I18n::text("Attempt to &monitor changes"), true, true);
    monitor->setObjectName(QStringLiteral("extraFolderMonitor"));
    auto *never = new QRadioButton(I18n::text("Ne&ver rescan"));
    never->setObjectName(QStringLiteral("extraFolderNever"));
    auto *every = new QRadioButton(I18n::text("Rescan &every"));
    every->setObjectName(QStringLiteral("extraFolderEvery"));
    auto *minutes = new QSpinBox;
    minutes->setObjectName(QStringLiteral("extraFolderMinutes"));
    setSpokenName(minutes, QStringLiteral("Rescan &every"));
    minutes->setRange(1, 7 * 24 * 60);
    minutes->setValue(60);
    minutes->setSuffix(I18n::text(" minutes"));
    auto *buffer = new QSpinBox;
    buffer->setObjectName(QStringLiteral("extraFolderBuffer"));
    buffer->setRange(4, 64 * 1024);
    buffer->setValue(64);
    buffer->setSuffix(QStringLiteral(" KB"));
    auto *rescanFull = check(I18n::text("Rescan on full &buffer"), true, true);
    rescanFull->setObjectName(QStringLiteral("extraFolderRescanFull"));
    auto *fast = check(I18n::text("&Fast rescan"), false, true);
    fast->setObjectName(QStringLiteral("extraFolderFast"));
    Tooltips::set(fast, I18n::text("A scheduled rescan reads only the folders whose date changed."), QStringLiteral("options/folderFast"));
    v->addWidget(monitor);
    auto *bufferRow = new QHBoxLayout;
    bufferRow->addWidget(labelFor(I18n::text("Buffer si&ze:"), buffer, true));
    bufferRow->addWidget(buffer);
    bufferRow->addStretch(1);
    v->addLayout(bufferRow);
    v->addWidget(rescanFull);
    v->addWidget(fast);
    v->addWidget(never);
    auto *everyRow = new QHBoxLayout;
    everyRow->addWidget(every);
    everyRow->addWidget(minutes);
    everyRow->addStretch(1);
    v->addLayout(everyRow);
    auto *atTime = new QRadioButton(I18n::text("Res&can"));
    atTime->setObjectName(QStringLiteral("extraFolderAt"));
    const DayAndHour at(QStringLiteral("extraFolderAt"));
    v->addLayout(at.row(atTime));
    // The three are one choice, wherever their rows are.
    auto *choice = new QButtonGroup(g);
    for (QRadioButton *b : {never, every, atTime}) choice->addButton(b);
    // The settings show the selected folder's, and a change is kept with it.
    auto show = [=] {
        QListWidgetItem *item = list->currentItem();
        for (QWidget *control : std::initializer_list<QWidget *>{subfolders, monitor, never, every, minutes, atTime, buffer, rescanFull, fast}) control->setEnabled(item != nullptr);
        now->setEnabled(item && a.rescanMount);
        at.enable(item && !item->data(FolderAtRole).toString().isEmpty());
        remove->setEnabled(item != nullptr);
        if (!item) return;
        const QSignalBlocker x(monitor), b(never), c(every), d(minutes), e(buffer), f(rescanFull), h(fast), i(atTime), j(subfolders);
        const QVariant whole = item->data(FolderSubfoldersRole);
        subfolders->setChecked(!whole.isValid() || whole.toBool());
        const QString time = item->data(FolderAtRole).toString();
        at.set(time);
        buffer->setValue(item->data(FolderBufferRole).toInt());
        rescanFull->setChecked(item->data(FolderRescanFullRole).toBool());
        fast->setChecked(item->data(FolderFastRole).toBool());
        monitor->setChecked(item->data(MonitorRole).toBool());
        const int rescan = item->data(RescanRole).toInt();
        (!time.isEmpty() ? atTime : rescan > 0 ? every : never)->setChecked(true);
        if (rescan > 0) minutes->setValue(rescan);
    };
    auto keep = [=] {
        if (QListWidgetItem *item = list->currentItem()) {
            item->setData(MonitorRole, monitor->isChecked());
            item->setData(RescanRole, every->isChecked() ? minutes->value() : 0);
            item->setData(FolderBufferRole, buffer->value());
            item->setData(FolderRescanFullRole, rescanFull->isChecked());
            item->setData(FolderFastRole, fast->isChecked());
            item->setData(FolderSubfoldersRole, subfolders->isChecked());
            item->setData(FolderAtRole, atTime->isChecked() ? at.value() : QString());
            at.enable(atTime->isChecked());
        }
    };
    QObject::connect(list, &QListWidget::currentItemChanged, list, show);
    QObject::connect(monitor, &QCheckBox::toggled, list, keep);
    QObject::connect(buffer, &QSpinBox::valueChanged, list, keep);
    QObject::connect(rescanFull, &QCheckBox::toggled, list, keep);
    QObject::connect(fast, &QCheckBox::toggled, list, keep);
    QObject::connect(subfolders, &QCheckBox::toggled, list, keep);
    for (QRadioButton *b : {every, atTime}) QObject::connect(b, &QRadioButton::toggled, list, keep);
    for (QComboBox *b : {at.day, at.hour}) QObject::connect(b, &QComboBox::currentIndexChanged, list, keep);
    QObject::connect(minutes, &QSpinBox::valueChanged, list, keep);
    QObject::connect(add, &QPushButton::clicked, list, [list] {
        const QString folder = QFileDialog::getExistingDirectory(list, I18n::text("Add Folder"));
        if (folder.isEmpty()) return;
        auto *item = new QListWidgetItem(QDir::toNativeSeparators(folder), list);
        folderDefaults(item);
        list->setCurrentItem(item);
    });
    // Typed instead of chosen: a folder that is not there now, or that the dialog does not reach.
    QObject::connect(custom, &QPushButton::clicked, list, [list] {
        QInputDialog dialog(list);
        dialog.setWindowTitle(I18n::text("Add Folder"));
        dialog.setLabelText(I18n::name("&Folders:"));
        // Shown first: the dialog makes its line and buttons then.
        dialog.setTextValue(QString());
        dialog.open();
        auto *box = dialog.findChild<QDialogButtonBox *>();
        QPushButton *ok = box ? box->button(QDialogButtonBox::Ok) : nullptr;
        const auto path = [&dialog] {
            const QString text = QDir::toNativeSeparators(dialog.textValue().trimmed());
            const bool drive = text.size() > 2 && text[0].isLetter() && text[1] == QLatin1Char(':') && text[2] == QLatin1Char('\\');
            return (drive || text.startsWith(QLatin1String("\\\\"))) && !text.contains(QLatin1Char('|')) ? text : QString();
        };
        if (ok) {
            ok->setEnabled(false);
            QObject::connect(&dialog, &QInputDialog::textValueChanged, ok, [ok, path] { ok->setEnabled(!path().isEmpty()); });
        }
        if (dialog.exec() != QDialog::Accepted || path().isEmpty()) return;
        auto *item = new QListWidgetItem(path(), list);
        folderDefaults(item);
        list->setCurrentItem(item);
    });
    QObject::connect(now, &QPushButton::clicked, list, [list, a] {
        const QListWidgetItem *item = list->currentItem();
        if (!item) return;
        // One added here just now is not in the index before Apply.
        for (const QString &value : configValues(QStringLiteral("folder")))
            if (value.section(QLatin1Char('|'), 0, 0).trimmed().compare(item->text(), Qt::CaseInsensitive) == 0) return a.rescanMount(item->text());
        QMessageBox::information(list, I18n::name("Rescan N&ow"), I18n::text("Read with the rest of the index, and applied by restarting it."));
    });
    QObject::connect(remove, &QPushButton::clicked, list, [list] { delete list->currentItem(); });
    show();
    v->addWidget(reason(I18n::text("Read with the rest of the index, and applied by restarting it.")));
    return g;
}
#endif

QWidget *extraFileListsBox() {
#ifdef Q_OS_WIN
    const bool editable = true;
#else
    // The service's file is root's: changed through pkexec, as the exclusions are.
    const bool editable = !QStandardPaths::findExecutable(QStringLiteral("pkexec")).isEmpty();
#endif
    auto *g = new QWidget;
    g->setObjectName(QStringLiteral("extraFileListsBox"));
    auto *v = new QVBoxLayout(g);
    v->setContentsMargins(0, 0, 0, 0);
    auto *list = new QListWidget;
    list->setObjectName(QStringLiteral("extraFileLists"));
    list->addItems(configValues(QStringLiteral("file-list")));
    list->setProperty("listsSaved", fileListLines(list));
    list->setProperty("listsEditable", editable);
    v->addWidget(labelFor(I18n::text("&File lists in the index:"), list));
    auto *row = new QHBoxLayout;
    row->addWidget(list, 1);
    auto *column = new QVBoxLayout;
    auto *add = button(I18n::text("A&dd..."), editable);
    add->setObjectName(QStringLiteral("extraFileListAdd"));
    auto *remove = button(I18n::text("&Remove"), editable);
    remove->setObjectName(QStringLiteral("extraFileListRemove"));
    column->addWidget(add);
    column->addWidget(remove);
    column->addStretch(1);
    row->addLayout(column);
    v->addLayout(row);
    QObject::connect(add, &QPushButton::clicked, list, [list] {
        const QString file = QFileDialog::getOpenFileName(list, I18n::text("Add File List"), QString(), I18n::text("File lists (*.efu *.txt);;All files (*)"));
        if (!file.isEmpty()) list->addItem(QDir::toNativeSeparators(file));
    });
    QObject::connect(remove, &QPushButton::clicked, list, [list] { delete list->currentItem(); });
    return g;
}

bool extraChanged(QWidget *root) {
#ifdef Q_OS_WIN
    if (!root->findChild<QWidget *>(QStringLiteral("extraFoldersBox")) && !root->findChild<QListWidget *>(QStringLiteral("volumes:ntfs"))) return false;
    return extraLines(root) != root->property("extraSaved").toString();
#else
    // Of these pages only Properties and File Lists are set here; the others are the administrator's.
    QWidget *page = propertiesPage(root);
    return (page && page->property("propertiesEditable").toBool() && propertyLines(page) != page->property("propertiesSaved").toString()) || fileListsChanged(root);
#endif
}

QList<QStringList> usnCommands(QWidget *root) {
    QList<QStringList> out;
#ifdef Q_OS_WIN
    for (const QString &kind : {QStringLiteral("ntfs"), QStringLiteral("refs")})
        if (auto *volumes = root->findChild<QListWidget *>(QStringLiteral("volumes:") + kind))
            for (int i = 0; i < volumes->count(); ++i) {
                const QListWidgetItem *item = volumes->item(i);
                const bool on = item->data(UsnRole).toBool();
                const QString now = QStringLiteral("%1 %2 %3").arg(on).arg(item->data(UsnMaxRole).toInt()).arg(item->data(UsnDeltaRole).toInt());
                if (now == item->data(UsnSavedRole).toString()) continue;
                const QString drive = item->data(Qt::UserRole).toString().left(2).toUpper();
                out << (on ? QStringList{QStringLiteral("--usn-journal"), drive, QStringLiteral("enable"), QString::number(item->data(UsnMaxRole).toInt()),
                                         QString::number(item->data(UsnDeltaRole).toInt())}
                           : QStringList{QStringLiteral("--usn-journal"), drive, QStringLiteral("disable")});
            }
#else
    Q_UNUSED(root);
#endif
    return out;
}

void rememberUsn(QWidget *root) {
#ifdef Q_OS_WIN
    for (const QString &kind : {QStringLiteral("ntfs"), QStringLiteral("refs")})
        if (auto *volumes = root->findChild<QListWidget *>(QStringLiteral("volumes:") + kind))
            for (int i = 0; i < volumes->count(); ++i) {
                QListWidgetItem *item = volumes->item(i);
                item->setData(UsnSavedRole, QStringLiteral("%1 %2 %3").arg(item->data(UsnRole).toBool()).arg(item->data(UsnMaxRole).toInt()).arg(item->data(UsnDeltaRole).toInt()));
            }
#else
    Q_UNUSED(root);
#endif
}

bool applyExtraChanges(QWidget *root, QString *error) {
#ifdef Q_OS_WIN
    const QString lines = extraLines(root);
    const QStringList only = [root] {
        QStringList wrong;
        for (QLineEdit *e : root->findChildren<QLineEdit *>())
            if (e->objectName().startsWith(QLatin1String("volumeOnly:")))
                for (const QString &folder : e->text().split(QLatin1Char(';'), Qt::SkipEmptyParts))
                    if (QDir::isRelativePath(folder.trimmed())) wrong << folder.trimmed();
        return wrong;
    }();
    if (!only.isEmpty()) {
        if (error) *error = QStringLiteral("\"%1\" is not a full folder path.").arg(only.first());
        return false;
    }
    if (!writeConfigLines({QStringLiteral("folder"), QStringLiteral("file-list"), QStringLiteral("volume"), QStringLiteral("auto-include-fixed"),
                           QStringLiteral("auto-include-ntfs"), QStringLiteral("auto-include-removable"), QStringLiteral("auto-include-network"), QStringLiteral("network-index"),
                           QStringLiteral("auto-remove-offline"), QStringLiteral("properties-only-folders"), QStringLiteral("properties-exclude-folders"), QStringLiteral("properties-only-files"),
                           QStringLiteral("properties-exclude-files"), QStringLiteral("properties-skip-not-indexed"), QStringLiteral("properties-skip-recall"),
                           QStringLiteral("properties-max-size"), QStringLiteral("indexed-properties"), QStringLiteral("property-folders"),
                           QStringLiteral("property-no-files"), QStringLiteral("property-fast-sort"), QStringLiteral("usn")},
                          lines, error))
        return false;
    root->setProperty("extraSaved", lines);
    return true;
#else
    // Both in one command, so the password is asked for once.
    QWidget *page = propertiesPage(root);
    if (page && (!page->property("propertiesEditable").toBool() || propertyLines(page) == page->property("propertiesSaved").toString())) page = nullptr;
    auto *lists = fileListsChanged(root) ? root->findChild<QListWidget *>(QStringLiteral("extraFileLists")) : nullptr;
    const QString properties = page ? propertyLines(page) : QString(), files = lists ? fileListLines(lists) : QString();
    if (!page && !lists) return true;
    if (!writeConfigLines((page ? PropertyKeys : QStringList()) + (lists ? QStringList{QStringLiteral("file-list")} : QStringList()), properties + files, error)) return false;
    if (page) page->setProperty("propertiesSaved", properties);
    if (lists) lists->setProperty("listsSaved", files);
    return true;
#endif
}

void rememberExtra(QWidget *root) {
#ifdef Q_OS_WIN
    root->setProperty("extraSaved", extraLines(root));
#else
    Q_UNUSED(root);
#endif
}

QWidget *folders(const Actions &a) {
#ifdef Q_OS_WIN
    auto *w = new QWidget;
    w->setProperty("optionsResettable", false);
    auto *v = new QVBoxLayout(w);
    v->setContentsMargins(0, 0, 0, 0);
    v->addWidget(volumes(QString(), a), 1);
    v->addWidget(extraFoldersBox(a));
    return w;
#else
    QVBoxLayout *box;
    QWidget *w = root(&box);
    auto *rescanFolder = button(I18n::text("Rescan N&ow"));
    auto *folderList = volumeList_(QString(), rescanFolder, a);
    box->addWidget(labelFor(I18n::text("&Folders:"), folderList));
    auto *middle = new QHBoxLayout;
    middle->addWidget(folderList, 1);
    auto *column = new QVBoxLayout;
    column->addWidget(button(I18n::text("A&dd...")));
    column->addWidget(button(I18n::text("Add C&ustom...")));
    column->addWidget(button(I18n::text("&Remove")));
    column->addWidget(rescanFolder);
    auto *all = button(I18n::text("Rescan All &Now"), static_cast<bool>(a.rescanAll));
    if (a.rescanAll) QObject::connect(all, &QPushButton::clicked, all, [a] { a.rescanAll(); });
    column->addWidget(all);
    column->addStretch(1);
    middle->addLayout(column);
    box->addLayout(middle, 1);
    auto *g = new QGroupBox(I18n::text("Settings for the folder"));
    auto *v = new QVBoxLayout(g);
    v->addWidget(check(I18n::text("&Index subfolders"), true));
    v->addWidget(check(I18n::text("Attempt to &monitor changes"), true));
    v->addLayout(numberRow(I18n::text("Buffer si&ze:"), QStringLiteral("KB"), 64));
    v->addWidget(check(I18n::text("Rescan on full &buffer"), false));
    v->addWidget(check(I18n::text("Fast re&scan"), false));
    for (const QString &text : {QStringLiteral("Res&can"), QStringLiteral("Rescan &every"), QStringLiteral("Ne&ver rescan")}) {
        auto *r = new QRadioButton(I18n::text(text));
        r->setEnabled(false);
        r->setChecked(text == QLatin1String("Ne&ver rescan"));
        v->addWidget(r);
    }
    box->addWidget(g);
    box->addWidget(reason(QString::fromLatin1(WhyFixed)));
    return withHelp(w, QStringLiteral("folders"));
#endif
}

// File Lists: the ones opened lately, Add... and Monitor changes (E0 indexes them; here they are searched), the editor.
QWidget *fileLists(const Actions &a) {
    QVBoxLayout *box;
    QWidget *w = root(&box);
    // The lists chosen here are read into the index; the ones opened lately are in File > Open Recent.
    box->addWidget(extraFileListsBox(), 1);
    // The Linux service follows its lists, always; the Windows backend reads them when it starts.
    box->addWidget(check(I18n::text("&Monitor changes"), !WindowsStandalone::enabled));
    auto *editor = button(I18n::text("File List &Editor"), static_cast<bool>(a.fileListEditor));
    if (a.fileListEditor) QObject::connect(editor, &QPushButton::clicked, editor, [a] { a.fileListEditor(); });
    box->addWidget(editor, 0, Qt::AlignLeft);
    box->addWidget(reason(WindowsStandalone::enabled
                              ? I18n::text("Their entries are read into the index with the drives or the chosen folder, applied by restarting it. File > Open File List searches one list on its own.")
                              : QStringLiteral("Their entries are in the index beside this machine's files, for the accounts that may read the list. Changing the lists asks for the administrator's password and restarts the service; a list that changes is read again within a minute. File > Open File List searches one list on its own.")));
    return withHelp(w, QStringLiteral("file-lists"));
}

#ifdef Q_OS_WIN

// Windows: other computers' indexes read over ETP into this one (network-index lines of the backend's config).
QWidget *networkIndexesWindows() {
    QVBoxLayout *box;
    QWidget *w = root(&box);
    auto *servers = new QListWidget;
    servers->setObjectName(QStringLiteral("networkIndexes"));
    for (const QString &value : configValues(QStringLiteral("network-index"))) {
        const QStringList parts = value.split(QLatin1Char('|'));
        auto *item = new QListWidgetItem(parts.value(0).trimmed(), servers);
        item->setData(NetRefreshRole, 0);
        for (const QString &part : parts.mid(1)) {
            const QString p = part.trimmed();
            const QString rest = p.section(QLatin1Char(' '), 1).trimmed();
            if (p.startsWith(QLatin1String("user "))) item->setData(NetUserRole, rest);
            else if (p.startsWith(QLatin1String("password "))) item->setData(NetPasswordRole, rest);
            else if (p.startsWith(QLatin1String("only "))) item->setData(NetOnlyRole, rest);
            else if (p.startsWith(QLatin1String("map "))) item->setData(NetMapRole, rest);
            else if (p.startsWith(QLatin1String("refresh "))) item->setData(NetRefreshRole, rest.toInt());
        }
    }
    box->addWidget(labelFor(I18n::text("Remote inde&xes (ETP servers):"), servers));
    auto *middle = new QHBoxLayout;
    middle->addWidget(servers, 1);
    auto *column = new QVBoxLayout;
    auto *add = button(I18n::text("A&dd..."), true);
    add->setObjectName(QStringLiteral("networkIndexAdd"));
    auto *remove = button(I18n::text("&Remove"), true);
    remove->setObjectName(QStringLiteral("networkIndexRemove"));
    column->addWidget(add);
    column->addWidget(remove);
    column->addStretch(1);
    middle->addLayout(column);
    box->addLayout(middle, 1);
    auto *g = new QGroupBox;
    auto *form = new QFormLayout(g);
    auto *user = edit(QString(), false);
    user->setObjectName(QStringLiteral("networkUser"));
    auto *password = edit(QString(), false);
    password->setObjectName(QStringLiteral("networkPassword"));
    password->setEchoMode(QLineEdit::Password);
    auto *only = edit(QString(), false);
    only->setObjectName(QStringLiteral("networkOnly"));
    only->setPlaceholderText(I18n::text("Every folder; or the server's folders separated by ;"));
    auto *map = edit(QString(), false);
    map->setObjectName(QStringLiteral("networkMap"));
    map->setPlaceholderText(QStringLiteral("C:\\=\\\\server\\c\\"));
    Tooltips::set(map, I18n::text("How the server's paths are reached from here: its start, = and what it is here (a share or a mapped drive). Several are separated by ;."),
                  QStringLiteral("options/networkMap"));
    auto *monitor = check(I18n::text("&Monitor changes"), false, false);
    monitor->setObjectName(QStringLiteral("networkMonitor"));
    auto *minutes = new QSpinBox;
    minutes->setObjectName(QStringLiteral("networkMinutes"));
    setSpokenName(minutes, QStringLiteral("&Monitor changes"));
    minutes->setRange(1, 7 * 24 * 60);
    minutes->setValue(30);
    minutes->setSuffix(I18n::text(" minutes"));
    minutes->setEnabled(false);
    form->addRow(I18n::text("&Username:"), user);
    form->addRow(I18n::text("&Password:"), password);
    form->addRow(I18n::text("&Include only:"), only);
    form->addRow(I18n::text("&Remap:"), map);
    auto *monitorRow = new QHBoxLayout;
    monitorRow->addWidget(monitor);
    monitorRow->addWidget(new QLabel(I18n::text("every")));
    monitorRow->addWidget(minutes);
    monitorRow->addStretch(1);
    form->addRow(monitorRow);
    box->addWidget(g);
    auto show = [=](QListWidgetItem *item) {
        for (QWidget *control : std::initializer_list<QWidget *>{user, password, only, map, monitor, minutes}) control->setEnabled(item != nullptr);
        remove->setEnabled(item != nullptr);
        if (!item) return;
        const QSignalBlocker a(user), b(password), c(only), d(map), e(monitor), f(minutes);
        user->setText(item->data(NetUserRole).toString());
        password->setText(item->data(NetPasswordRole).toString());
        only->setText(item->data(NetOnlyRole).toString());
        map->setText(item->data(NetMapRole).toString());
        monitor->setChecked(item->data(NetRefreshRole).toInt() > 0);
        if (item->data(NetRefreshRole).toInt() > 0) minutes->setValue(item->data(NetRefreshRole).toInt());
    };
    auto keep = [=] {
        if (QListWidgetItem *item = servers->currentItem()) {
            item->setData(NetUserRole, user->text().trimmed());
            item->setData(NetPasswordRole, password->text());
            item->setData(NetOnlyRole, only->text().trimmed());
            item->setData(NetMapRole, map->text().trimmed());
            item->setData(NetRefreshRole, monitor->isChecked() ? minutes->value() : 0);
        }
    };
    QObject::connect(servers, &QListWidget::currentItemChanged, w, show);
    for (QLineEdit *e : {user, password, only, map}) QObject::connect(e, &QLineEdit::textChanged, w, keep);
    QObject::connect(monitor, &QCheckBox::toggled, w, keep);
    QObject::connect(minutes, &QSpinBox::valueChanged, w, keep);
    QObject::connect(add, &QPushButton::clicked, servers, [servers] {
        bool ok = false;
        const QString server = QInputDialog::getText(servers, I18n::text("Add Network Index"), I18n::text("ETP server (host or host:port):"), QLineEdit::Normal, QString(), &ok).trimmed();
        if (!ok || server.isEmpty()) return;
        auto *item = new QListWidgetItem(server, servers);
        item->setData(NetRefreshRole, 0);
        servers->setCurrentItem(item);
    });
    QObject::connect(remove, &QPushButton::clicked, servers, [servers] { delete servers->currentItem(); });
    show(nullptr);
    box->addWidget(reason(I18n::text("Each server's index is read over ETP, from Everywhere or Everything, and searched with this one; applied by restarting the index. The password is kept in the backend's settings file.")));
    return withHelp(w, QStringLiteral("network-indexes"));
}
#endif

QWidget *networkIndexes() {
#ifdef Q_OS_WIN
    return networkIndexesWindows();
#endif
    QVBoxLayout *box;
    QWidget *w = root(&box);
    auto *remote = list({});
    box->addWidget(labelFor(I18n::text("Remote Everything inde&xes:"), remote));
    auto *middle = new QHBoxLayout;
    middle->addWidget(remote, 1);
    auto *column = new QVBoxLayout;
    column->addWidget(button(I18n::text("A&dd...")));
    column->addWidget(button(I18n::text("&Remove")));
    column->addStretch(1);
    middle->addLayout(column);
    box->addLayout(middle, 1);
    auto *g = new QGroupBox;
    auto *v = new QVBoxLayout(g);
    auto *password = edit();
    auto *passwordRow = new QHBoxLayout;
    passwordRow->addWidget(labelFor(I18n::text("&Password:"), password, false));
    passwordRow->addWidget(password, 1);
    v->addLayout(passwordRow);
    auto *included = list({});
    v->addWidget(labelFor(I18n::text("&Include only:"), included, false));
    auto *foldersRow = new QHBoxLayout;
    foldersRow->addWidget(included, 1);
    auto *foldersColumn = new QVBoxLayout;
    foldersColumn->addWidget(button(I18n::text("Add &Folder...")));
    foldersColumn->addWidget(button(I18n::text("&Edit...")));
    foldersColumn->addWidget(button(I18n::text("Remo&ve")));
    foldersColumn->addStretch(1);
    foldersRow->addLayout(foldersColumn);
    v->addLayout(foldersRow);
    v->addWidget(check(I18n::text("&Monitor changes"), false));
    box->addWidget(g);
    box->addWidget(reason(QStringLiteral("Everywhere has no remote index client yet. Its own service can answer an ETP client (etp-port in /etc/everywhere/everywhered.conf).")));
    return withHelp(w, QStringLiteral("network-indexes"));
}

QWidget *properties() {
    QVBoxLayout *box;
    QWidget *w = root(&box);
    // The backend reads the tags of media and documents in the background. The list is the
    // properties it keeps (indexed-properties; with no line, every one, for files and folders), each for files, folders
    // or both and with or without a fast sort; the others are read when a row is shown.
#ifdef Q_OS_WIN
    const bool editable = true, windows = true;
    auto saved = [](const char *key) { return configValues(QString::fromLatin1(key)).value(0); };
    const bool listed = !configValues(QStringLiteral("indexed-properties")).isEmpty();
#else
    // On Linux the same settings are in the service's file, which an administrator may change. Not content indexed and
    // recall on data access are Windows' attributes, and every property sort is fast without being chosen.
    const bool editable = !QStandardPaths::findExecutable(QStringLiteral("pkexec")).isEmpty(), windows = false;
    QMap<QString, QString> given;
    if (QFile conf(excludeConfigPath()); conf.open(QIODevice::ReadOnly | QIODevice::Text))
        while (!conf.atEnd()) {
            const QString line = withoutComment(QString::fromUtf8(conf.readLine()));
            if (const int eq = line.indexOf(QLatin1Char('=')); eq > 0) given.insert(line.left(eq).trimmed(), line.mid(eq + 1).trimmed());
        }
    auto saved = [&given](const char *key) { return given.value(QString::fromLatin1(key)); };
    const bool listed = given.contains(QStringLiteral("indexed-properties"));
#endif
    const QStringList all = propertyTitles();
    auto titlesOf = [&](const char *key) {
        QStringList out;
        for (const QString &name : saved(key).split(QRegularExpression(QStringLiteral("[;,]")), Qt::SkipEmptyParts))
            if (const QString title = propertyTitle(name); !title.isEmpty() && !out.contains(title)) out << title;
        return out;
    };
    const QStringList names = listed ? titlesOf("indexed-properties") : all;
    const QStringList folders = listed ? titlesOf("property-folders") : all, noFiles = titlesOf("property-no-files"), fast = titlesOf("property-fast-sort");
    auto *propertyList = list({});
    propertyList->setObjectName(QStringLiteral("propIndexed"));
    auto addItem = [propertyList](const QString &title, bool forFolders, bool forFiles, bool fastSort) {
        auto *item = new QListWidgetItem(I18n::text(title.toUtf8().constData()), propertyList);
        item->setData(PropTitleRole, title);
        item->setData(PropFoldersRole, forFolders);
        item->setData(PropFilesRole, forFiles);
        item->setData(PropFastRole, fastSort);
        return item;
    };
    for (const QString &title : names) addItem(title, folders.contains(title), !noFiles.contains(title), fast.contains(title));
    box->addWidget(labelFor(I18n::text("&Properties"), propertyList));
    auto *middle = new QHBoxLayout;
    middle->addWidget(propertyList, 1);
    auto *column = new QVBoxLayout;
    auto *add = button(I18n::text("A&dd..."), editable);
    auto *remove = button(I18n::text("&Remove"), editable);
    add->setObjectName(QStringLiteral("propAdd"));
    remove->setObjectName(QStringLiteral("propRemove"));
    column->addWidget(add);
    column->addWidget(remove);
    column->addStretch(1);
    middle->addLayout(column);
    box->addLayout(middle, 1);
    w->setObjectName(QStringLiteral("propertiesPage"));
    auto *g = new QGroupBox(editable ? I18n::text("Settings for the selected property") : I18n::text("Settings for the property"));
    auto *v = new QGridLayout(g);
    auto *forFolders = check(I18n::text("Include &folders"), false, editable);
    auto *forFiles = check(I18n::text("Include fi&les"), true, editable);
    auto *fastSort = check(I18n::text("Fast &sort"), !windows, editable && windows);
    forFolders->setObjectName(QStringLiteral("propFolders"));
    forFiles->setObjectName(QStringLiteral("propFiles"));
    fastSort->setObjectName(QStringLiteral("propFastSort"));
    Tooltips::set(fastSort, I18n::text("Keeps the order of this property ready, so sorting a broad search by it is instant."), QStringLiteral("options/propFastSort"));
    v->addWidget(forFolders, 0, 0);
    v->addWidget(forFiles, 0, 1);
    v->addWidget(fastSort, 1, 0);
    if (editable) {
        // The boxes show and change the selected property's settings.
        // Add is for a property not listed; with every one listed (the default) there is none, which it says.
        auto show = [=] {
            const bool full = propertyList->count() >= all.size();
            add->setEnabled(!full);
            add->setToolTip(full ? I18n::text("Every property is in the list. Remove one to add it back.") : QString());
            remove->setEnabled(propertyList->currentItem());
            QListWidgetItem *item = propertyList->currentItem();
            for (auto [box, role] : {std::pair{forFolders, PropFoldersRole}, {forFiles, PropFilesRole}, {fastSort, PropFastRole}}) {
                if (box == fastSort && !windows) continue;
                const QSignalBlocker quiet(box);
                box->setEnabled(item);
                box->setChecked(item && item->data(role).toBool());
            }
        };
        QObject::connect(propertyList, &QListWidget::currentItemChanged, w, show);
        for (auto [box, role] : {std::pair{forFolders, PropFoldersRole}, {forFiles, PropFilesRole}, {fastSort, PropFastRole}})
            QObject::connect(box, &QCheckBox::toggled, w, [propertyList, role](bool on) {
                if (QListWidgetItem *item = propertyList->currentItem()) item->setData(role, on);
            });
        QObject::connect(add, &QPushButton::clicked, w, [=] {
            QStringList left;
            for (const QString &title : all)
                if (propertyList->findItems(I18n::text(title.toUtf8().constData()), Qt::MatchExactly).isEmpty()) left << title;
            if (left.isEmpty()) return;
            QInputDialog pick(w);
            pick.setObjectName(QStringLiteral("propAddDialog"));
            pick.setWindowTitle(I18n::text("Add Property"));
            pick.setLabelText(I18n::text("&Property:"));
            pick.setComboBoxItems(left);
            pick.setComboBoxEditable(false);
            if (pick.exec() != QDialog::Accepted) return;
            propertyList->setCurrentItem(addItem(pick.textValue(), false, true, false));
            show();
        });
        QObject::connect(remove, &QPushButton::clicked, w, [=] {
            delete propertyList->currentItem();
            show();
        });
        propertyList->setCurrentRow(0);
        show();
    }
    int row = 2;
    const struct { const char *text; const char *name; const char *key; } fields[] = {
        {"Include &only folders:", "propOnlyFolders", "properties-only-folders"}, {"&Exclude folders:", "propExcludeFolders", "properties-exclude-folders"},
        {"&Include only files:", "propOnlyFiles", "properties-only-files"}, {"E&xclude files:", "propExcludeFiles", "properties-exclude-files"}};
    for (const auto &field : fields) {
        auto *e = edit(saved(field.key), editable);
        e->setObjectName(QString::fromLatin1(field.name));
        v->addWidget(labelFor(I18n::text(field.text), e, editable), row, 0);
        v->addWidget(e, row, 1);
        ++row;
    }
    auto *notIndexed = check(I18n::text("Exclude &not content indexed"), saved("properties-skip-not-indexed") == QLatin1String("yes"), windows);
    notIndexed->setObjectName(QStringLiteral("propSkipNotIndexed"));
    v->addWidget(notIndexed, row++, 0);
    auto *recall = check(I18n::text("Exclude re&call on data access"), saved("properties-skip-recall") != QLatin1String("no"), windows);
    recall->setObjectName(QStringLiteral("propSkipRecall"));
    Tooltips::set(recall, I18n::text("A file kept online (OneDrive and the like) is not downloaded just to read its tags."), QStringLiteral("options/propSkipRecall"));
    v->addWidget(recall, row++, 0);
    auto *maxRow = new QHBoxLayout;
    auto *maxSize = new QSpinBox;
    maxSize->setObjectName(QStringLiteral("propMaxSize"));
    maxSize->setRange(0, 1 << 20);
    maxSize->setSuffix(QStringLiteral(" MB"));
    maxSize->setSpecialValueText(I18n::text("No limit"));
    maxSize->setValue(saved("properties-max-size").toInt());
    maxSize->setEnabled(editable);
    maxRow->addWidget(labelFor(I18n::text("Maximum si&ze:"), maxSize, editable));
    maxRow->addWidget(maxSize);
    maxRow->addStretch(1);
    v->addLayout(maxRow, row++, 0, 1, 2);
    box->addWidget(g);
    // Said on Linux when it cannot be changed here, too: it is what the service does.
    box->addWidget(reason(I18n::text("The listed properties are read in the background and searched at once; the others are read when a row shows them. The folder, file and size settings are the same for every property. Changes apply by restarting the index, and a changed list reads the properties again.")));
#ifndef Q_OS_WIN
    w->setProperty("propertiesEditable", editable);
    w->setProperty("propertiesSaved", propertyLines(w));
#endif
    return withHelp(w, QStringLiteral("properties"));
}

QWidget *exclude() {
    QVBoxLayout *box;
    QWidget *w = root(&box);
    w->setObjectName(QStringLiteral("excludePage"));
    const ExcludeSettings s = readExcludeSettings();
    // On Windows the settings are the window's own backend's, in the user's profile, and are edited here; on Linux the
    // administrator sets them in the service's file.
#ifdef Q_OS_WIN
    const bool editable = true;
#else
    const bool editable = !QStandardPaths::findExecutable(QStringLiteral("pkexec")).isEmpty();
#endif
    w->setProperty("excludeEditable", editable);
    w->setProperty("excludeSaved", excludeLines(s));
    auto *hidden = check(I18n::text("Exclude &hidden files and folders"), s.hidden, editable);
    hidden->setObjectName(QStringLiteral("excludeHidden"));
    box->addWidget(hidden);
    auto *system = check(I18n::text("Exclude &system files and folders"), s.system, editable);
    system->setObjectName(QStringLiteral("excludeSystem"));
    box->addWidget(system);
    auto *listEnabled = check(I18n::text("&Enable exclude list"), s.listEnabled, editable);
    listEnabled->setObjectName(QStringLiteral("excludeListEnabled"));
    box->addWidget(listEnabled);
    auto *excluded = list(s.readable ? s.folders : QStringList());
    excluded->setObjectName(QStringLiteral("excludeFolders"));
    box->addWidget(labelFor(I18n::text("Exclude f&olders:"), excluded));
    auto *middle = new QHBoxLayout;
    middle->addWidget(excluded, 1);
    auto *column = new QVBoxLayout;
    auto *addFolder = button(I18n::text("Add &Folder..."), editable);
    auto *addFilter = button(I18n::text("Add Fi&lter..."), editable);
    auto *editFolder = button(I18n::text("E&dit..."));
    auto *remove = button(I18n::text("&Remove"));
    addFolder->setObjectName(QStringLiteral("excludeAddFolder"));
    addFilter->setObjectName(QStringLiteral("excludeAddFilter"));
    editFolder->setObjectName(QStringLiteral("excludeEdit"));
    remove->setObjectName(QStringLiteral("excludeRemove"));
    for (QPushButton *b : {addFolder, addFilter, editFolder, remove}) column->addWidget(b);
    column->addStretch(1);
    middle->addLayout(column);
    box->addLayout(middle, 1);
    auto *include = edit(s.includeOnlyFiles, editable);
    include->setObjectName(QStringLiteral("excludeIncludeFiles"));
    box->addWidget(labelFor(I18n::text("&Include only files:"), include, editable));
    auto *includeRow = new QHBoxLayout;
    includeRow->addWidget(include, 1);
    auto *includeEditor = button(I18n::text("..."), editable);
    Tooltips::set(includeEditor, QStringLiteral("Edit the include patterns in a separate list editor."), QStringLiteral("options/indexes/exclude/1572"), 1572);
    includeRow->addWidget(includeEditor);
    box->addLayout(includeRow);
    auto *files = edit(s.excludeFiles, editable);
    files->setObjectName(QStringLiteral("excludeFiles"));
    box->addWidget(labelFor(I18n::text("E&xclude files:"), files, editable));
    auto *filesRow = new QHBoxLayout;
    filesRow->addWidget(files, 1);
    auto *excludeEditor = button(I18n::text("..."), editable);
    Tooltips::set(excludeEditor, QStringLiteral("Edit the exclude patterns in a separate list editor."), QStringLiteral("options/indexes/exclude/1571"), 1571);
    filesRow->addWidget(excludeEditor);
    box->addLayout(filesRow);
    if (editable) {
        QObject::connect(excluded, &QListWidget::currentRowChanged, w, [excluded, editFolder, remove](int row) {
            editFolder->setEnabled(row >= 0 && excluded->item(row));
            remove->setEnabled(row >= 0 && excluded->item(row));
        });
        QObject::connect(addFolder, &QPushButton::clicked, w, [w, excluded] {
            const QString folder = QFileDialog::getExistingDirectory(w, I18n::text("Add Folder"));
            if (!folder.isEmpty()) excluded->addItem(QDir::toNativeSeparators(folder));
        });
        QObject::connect(addFilter, &QPushButton::clicked, w, [w, excluded] {
            const QString filter = QInputDialog::getText(w, I18n::text("Add Filter"), QStringLiteral("Folder path, with * for any name and ** for any folders (C:\\**\\node_modules):")).trimmed();
            if (!filter.isEmpty()) excluded->addItem(filter);
        });
        QObject::connect(editFolder, &QPushButton::clicked, w, [w, excluded] {
            QListWidgetItem *item = excluded->currentItem();
            if (!item) return;
            const QString text = QInputDialog::getText(w, I18n::text("Edit"), QStringLiteral("Folder path, with * for any name and ** for any folders (C:\\**\\node_modules):"), QLineEdit::Normal, item->text()).trimmed();
            if (!text.isEmpty()) item->setText(text);
        });
        QObject::connect(remove, &QPushButton::clicked, w, [excluded] { delete excluded->takeItem(excluded->currentRow()); });
        // The "..." buttons: the patterns one per line.
        for (const auto &pair : {std::pair{includeEditor, include}, std::pair{excludeEditor, files}})
            QObject::connect(pair.first, &QPushButton::clicked, w, [w, line = pair.second] {
                bool ok = false;
                const QString text = QInputDialog::getMultiLineText(w, QString(), QStringLiteral("One pattern per line:"), line->text().split(QLatin1Char(';'), Qt::SkipEmptyParts).join(QLatin1Char('\n')), &ok);
                if (ok) line->setText(text.split(QLatin1Char('\n'), Qt::SkipEmptyParts).join(QLatin1Char(';')));
            });
        box->addWidget(reason(QStringLiteral("These settings are kept in %1. The index is read again after a change.").arg(QDir::toNativeSeparators(excludeConfigPath()))));
    } else {
        box->addWidget(reason(s.readable ? QStringLiteral("From /etc/everywhere/everywhered.conf (exclude-folder, exclude-files, include-only-files, exclude-hidden). The administrator changes it there and restarts the service.")
                                         : QStringLiteral("/etc/everywhere/everywhered.conf cannot be read, so nothing is shown. The administrator keeps files out of the index there (exclude-folder, exclude-files, include-only-files, exclude-hidden).")));
    }
    return withHelp(w, QStringLiteral("exclude"));
}

}  // namespace IndexPages
