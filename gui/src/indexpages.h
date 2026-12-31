// The Indexes pages of Options (Indexes, FAT, NTFS, ReFS, Network Drives, Folders, File Lists, Network Indexes,
// Properties, Exclude) in E0's layout and words. Everywhere's service indexes every local file system it can read and
// is configured by the administrator (/etc/everywhere/everywhered.conf), so these pages show its state: what is
// there is filled in, what the window cannot change is disabled, and the actions that exist (rescan, the File List
// Editor) work.
#pragma once

#include <QString>
#include <QStringList>
#include <QJsonObject>
#include <QMap>
#include <functional>

class QWidget;
struct Omission;

namespace IndexPages {

struct Actions {
    std::function<void()> rescanAll;       // Force Rebuild, Rescan All Now
    std::function<void()> restartService;
    std::function<void()> fileListEditor;  // File List Editor
    std::function<void(const QString &)> rescanMount;  // Rescan Now: the mount point of the volume chosen
    std::function<void(const QString &)> indexVolume;  // Windows: replace the current scan root
    bool indexNetworkVolumes = false;
    QString socketPath;
    QStringList recentFileLists;
};

QWidget *indexes(const Actions &a);
// "fat", "ntfs", "refs" or "network": the volumes of those file systems that are mounted.
QWidget *volumes(const QString &kind, const Actions &a);
QWidget *folders(const Actions &a);
QWidget *fileLists(const Actions &a);
QWidget *networkIndexes();
QWidget *properties();
QWidget *exclude();

// The exclude settings of the service's configuration file (empty values when it has none or cannot be read).
struct ExcludeSettings {
    bool hidden = false;
    bool system = false;
    // Enable exclude list (`exclude-list = no` when off): the folders and file patterns are kept but not used.
    bool listEnabled = true;
    QStringList folders;
    QString includeOnlyFiles, excludeFiles;
    bool readable = false;
};
// The configuration file with the exclude settings: the service's on Linux, the backend's
// (%LOCALAPPDATA%\Everywhere\everywhered.conf) on Windows.
QString excludeConfigPath();
// A line of that file without its comment: a # starts one at the start of the line or after a space, as `without_comment` of
// the engine has it.
QString withoutComment(const QString &line);
ExcludeSettings readExcludeSettings(const QString &path = excludeConfigPath());
// Windows: whether the Exclude page under root differs from the file, and saving it there (the other lines of the
// file are kept). False with a reason when a folder pattern is not a full path or the file cannot be written.
bool excludeChanged(QWidget *root);
bool applyExcludeChanges(QWidget *root, QString *error);
// Adds what a result omission leaves out to the exclude settings. False when the exclude list cannot say it: a search other
// than ext: or a wildcard, a pattern for whole paths, or a name with a character that ends a value in the file.
bool addToExcludes(const Omission &omission, ExcludeSettings *settings);
// Writes them all to the configuration file, keeping its other lines.
bool saveExcludeSettings(const ExcludeSettings &settings, QString *error);
// Windows: the same for the Indexes page's database location, multi-user file name and journal.
bool storeChanged(QWidget *root);
bool applyStoreChanges(QWidget *root, QString *error);
// Windows: the extra folders (Folders page) and the file lists (File Lists page) read into the index; whether they
// differ from the file (rememberExtra marks what was loaded), and saving them.
bool extraChanged(QWidget *root);
bool applyExtraChanges(QWidget *root, QString *error);
void rememberExtra(QWidget *root);
// Windows: the elevated backend commands (`--usn-journal X: enable MAX DELTA` or `disable`) for the USN journals the
// NTFS and ReFS pages turned on, off or resized; rememberUsn marks them done.
QList<QStringList> usnCommands(QWidget *root);
void rememberUsn(QWidget *root);
// Replaces the lines with these keys in the configuration file (excludeConfigPath) by `lines`, keeping the others.
bool writeConfigLines(const QStringList &keys, const QString &lines, QString *error);
// The titles of the columns read from file contents, the properties the Properties page lists; and the one a name
// says (case, spaces and dashes aside), or empty.
QStringList propertyTitles();
QString propertyTitle(const QString &name);

// The mounted volumes of a kind, as "mount point (type, device)". On Linux "*" is every mount.
QStringList mountedVolumes(const QString &kind);
// The same as mount points, for the Rescan menu.
QStringList mountPoints(const QString &kind = QString());

struct FilesystemSettings {
    QJsonObject values;
    QString error;
    // Optional mount inventory supplied by a backend; otherwise use the local mount table.
    QMap<QString, QStringList> mounts;
};
FilesystemSettings readFilesystemSettings();
QWidget *linuxFilesystem(const QString &kind, const Actions &a, const FilesystemSettings &settings);
// Options > Indexes > Network Drives on Linux: which network mounts are indexed, how often, and as whom.
QWidget *linuxNetwork(const Actions &a, const FilesystemSettings &settings);
// Gives the controls of a page their native help, by caption.
QWidget *withHelp(QWidget *page, const QString &route);
QStringList filesystemChanges(QWidget *root);
bool resetFilesystemPage(QWidget *page);
void acceptFilesystemChanges(QWidget *root);
bool applyFilesystemChanges(const QStringList &changes, QWidget *parent);
bool restartService(QWidget *parent);
// Linux: replaces one server's lines (`prefix` is "http" or "etp") in the service's file as the administrator
// (pkexec es -set-server-settings), which restarts the service. The lines go through standard input.
bool applyServerSettings(const QString &prefix, const QString &lines, QWidget *parent);
// Linux: replaces the lines of these exclusion keys in the service's file as the administrator
// (pkexec es -set-exclude-settings), which restarts the service. The lines go through standard input.
bool applyExcludeSettings(const QStringList &keys, const QString &lines, QWidget *parent);
// The same for the fields the index keeps and its fast sorts (pkexec es -set-store-settings).
bool applyStoreSettings(const QStringList &keys, const QString &lines, QWidget *parent);
void refreshFilesystemVolumes(QWidget *root);

}  // namespace IndexPages
