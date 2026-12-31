#include "selfinstall.h"

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <algorithm>

#include "behavior.h"
#include "shellintegration.h"

#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace SelfInstall {
namespace {
const QString Program = QStringLiteral("everywhere.exe");

bool samePath(const QString &a, const QString &b) {
    if (a.isEmpty() || b.isEmpty()) return false;
    const QString left = QFileInfo(a).canonicalFilePath(), right = QFileInfo(b).canonicalFilePath();
    return !left.isEmpty() && left.compare(right, Qt::CaseInsensitive) == 0;
}

bool keep(const QString &relative) {
    const QString lower = relative.toLower();
    const QString top = lower.section(QLatin1Char('/'), 0, 0);
    if (top == QLatin1String("portable-settings") || top == QLatin1String("indexing-mode") || top == QLatin1String("everywhere") ||
        top == QLatin1String("thumbnails") || top.startsWith(QLatin1String("unins")) || top.startsWith(QLatin1String("object_script.")) ||
        top.startsWith(QLatin1String("makefile")))
        return false;
    const QString suffix = QFileInfo(lower).suffix();
    for (const char *skipped : {"o", "obj", "a", "cpp", "h", "moc", "log", "tmp"})
        if (suffix == QLatin1String(skipped)) return false;
    return true;
}

// Sets one value in a copy's settings file.
bool setSetting(const QString &file, const QString &key, const QVariant &value, QString *error) {
    QDir().mkpath(QFileInfo(file).absolutePath());
    QSettings settings(file, QSettings::IniFormat);
    settings.setValue(key, value);
    settings.sync();
    if (settings.status() == QSettings::NoError) return true;
    if (error) *error = QStringLiteral("Cannot write %1").arg(QDir::toNativeSeparators(file));
    return false;
}
}  // namespace

QStringList programFiles(const QString &folder) {
    QStringList files;
    const QDir root(folder);
    QDirIterator it(folder, QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString relative = root.relativeFilePath(it.next());
        if (keep(relative)) files << relative;
    }
    files.sort(Qt::CaseInsensitive);
    return files;
}

bool install(const QString &from, const QString &to, QString *error) {
    if (samePath(from, to)) {
        if (error) *error = QStringLiteral("The program is in %1 already").arg(QDir::toNativeSeparators(to));
        return false;
    }
    const QStringList files = programFiles(from);
    if (!files.contains(Program, Qt::CaseInsensitive)) {
        if (error) *error = QStringLiteral("%1 is not beside this program").arg(Program);
        return false;
    }
    const QDir source(from), target(to);
    for (const QString &relative : files) {
        const QString destination = target.filePath(relative);
        if (!QDir().mkpath(QFileInfo(destination).absolutePath())) {
            if (error) *error = QStringLiteral("Cannot make %1").arg(QDir::toNativeSeparators(QFileInfo(destination).absolutePath()));
            return false;
        }
        QFile::remove(destination);
        if (!QFile::copy(source.filePath(relative), destination)) {
            if (error) *error = QStringLiteral("Cannot copy %1 to %2 (a protected folder needs the program run as administrator)").arg(relative, QDir::toNativeSeparators(to));
            return false;
        }
    }
    return true;
}

QString settingsFileFor(const QString &folder, const QString &appData) {
    const bool portable = QFileInfo(QDir(folder).filePath(QStringLiteral("portable-settings"))).isFile();
    return QDir(portable ? folder : appData).filePath(QStringLiteral("Everywhere/Everywhere.ini"));
}

bool installConfig(const QString &config, const QString &folder, const QString &appData, QString *error) {
    const QString target = settingsFileFor(folder, appData);
    if (!QFileInfo(config).isFile()) {
        if (error) *error = QStringLiteral("No settings file %1").arg(QDir::toNativeSeparators(config));
        return false;
    }
    QDir().mkpath(QFileInfo(target).absolutePath());
    QFile::remove(target);
    if (QFile::copy(config, target)) return true;
    if (error) *error = QStringLiteral("Cannot write %1").arg(QDir::toNativeSeparators(target));
    return false;
}

QString languageForId(int id) {
#ifdef Q_OS_WIN
    if (id <= 0) return QString();
    wchar_t name[LOCALE_NAME_MAX_LENGTH] = {};
    if (LCIDToLocaleName(static_cast<LCID>(id), name, LOCALE_NAME_MAX_LENGTH, 0) <= 0) return QString();
    return QString::fromWCharArray(name).replace(QLatin1Char('-'), QLatin1Char('_'));
#else
    Q_UNUSED(id);
    return QString();
#endif
}

bool installLanguage(int id, const QString &folder, const QString &appData, QString *error) {
    const QString language = languageForId(id);
    if (language.isEmpty()) {
        if (error) *error = QStringLiteral("No language has the id %1").arg(id);
        return false;
    }
    return setSetting(settingsFileFor(folder, appData), QStringLiteral("options/language"), language, error);
}

bool uninstall(const QString &folder, const QString &ownFolder, QString *error) {
    const QDir dir(folder);
    const QString program = dir.filePath(Program);
    if (!QFileInfo(program).isFile()) {
        if (error) *error = QStringLiteral("Everywhere is not in %1").arg(QDir::toNativeSeparators(folder));
        return false;
    }
    // What the installer put there, its uninstaller takes out (the service and the machine's entries too).
    const QString uninstaller = dir.filePath(QStringLiteral("unins000.exe"));
    if (QFileInfo(uninstaller).isFile())
        return QProcess::startDetached(uninstaller, {QStringLiteral("/VERYSILENT"), QStringLiteral("/SUPPRESSMSGBOXES"), QStringLiteral("/NORESTART")});
    // This user's entries for the program there; another program's are left alone.
    for (auto item : {ShellIntegration::Item::FolderMenu, ShellIntegration::Item::UrlProtocol, ShellIntegration::Item::EfuAssociation})
        ShellIntegration::setInstalled(item, false, program);
    for (const QString &folderOfLinks : {ShellIntegration::startMenuFolder(), ShellIntegration::desktopFolder()}) {
        const QString link = ShellIntegration::shortcutPath(folderOfLinks);
        if (samePath(ShellIntegration::shortcutTarget(link), program)) ShellIntegration::setShortcut(link, program, QString(), false);
    }
#ifdef Q_OS_WIN
    {
        const QSettings run(ShellIntegration::runKey(), QSettings::NativeFormat);
        const QString command = run.value(QStringLiteral("Everywhere")).toString();
        if (command.contains(QDir::toNativeSeparators(program), Qt::CaseInsensitive))
            Behavior::setRunEntry(ShellIntegration::runKey(), QStringLiteral("Everywhere"), command, false);
    }
#endif
    // The files: those this program has, and the markers a copy keeps beside it.
    QStringList files = programFiles(ownFolder);
    files << QStringLiteral("portable-settings") << QStringLiteral("indexing-mode");
    QStringList folders;
    for (const QString &relative : std::as_const(files))
        for (QString parent = QFileInfo(relative).path(); parent != QLatin1String("."); parent = QFileInfo(parent).path())
            if (!folders.contains(parent)) folders << parent;
    // Deepest first, so a folder is empty by the time it is reached.
    std::sort(folders.begin(), folders.end(), [](const QString &a, const QString &b) { return a.count(QLatin1Char('/')) > b.count(QLatin1Char('/')); });
    if (!samePath(folder, ownFolder)) {
        bool ok = true;
        for (const QString &relative : std::as_const(files))
            if (QFileInfo::exists(dir.filePath(relative))) ok &= QFile::remove(dir.filePath(relative));
        for (const QString &sub : std::as_const(folders)) dir.rmdir(sub);
        QDir().rmdir(folder);
        if (!ok && error) *error = QStringLiteral("Some files in %1 could not be removed").arg(QDir::toNativeSeparators(folder));
        return ok;
    }
    // The running program's own folder: a script removes the files once this program has exited, then itself.
    QTemporaryFile script(QDir::tempPath() + QStringLiteral("/everywhere-uninstall-XXXXXX.cmd"));
    script.setAutoRemove(false);
    if (!script.open()) {
        if (error) *error = QStringLiteral("Cannot write the uninstall script");
        return false;
    }
    QStringList lines{QStringLiteral("@echo off"), QStringLiteral("ping -n 4 127.0.0.1 >nul")};
    for (const QString &relative : std::as_const(files))
        lines << QStringLiteral("del /f /q \"%1\" 2>nul").arg(QDir::toNativeSeparators(dir.filePath(relative)));
    for (const QString &sub : std::as_const(folders)) lines << QStringLiteral("rd \"%1\" 2>nul").arg(QDir::toNativeSeparators(dir.filePath(sub)));
    lines << QStringLiteral("rd \"%1\" 2>nul").arg(QDir::toNativeSeparators(dir.absolutePath()));
    lines << QStringLiteral("del /f /q \"%~f0\"");
    script.write(lines.join(QStringLiteral("\r\n")).toLocal8Bit() + "\r\n");
    script.close();
    return QProcess::startDetached(QStringLiteral("cmd.exe"), {QStringLiteral("/d"), QStringLiteral("/c"), QDir::toNativeSeparators(script.fileName())}, QDir::tempPath());
}

bool uninstallUser(const QString &appData, const QString &localAppData, const QString &programFolder, QString *error) {
    // Only absolute folders: an empty %APPDATA% must not become a folder relative to wherever this runs.
    QStringList places;
    for (const QString &base : {appData, localAppData})
        if (!base.isEmpty() && QDir::isAbsolutePath(base)) places << QDir(base).filePath(QStringLiteral("Everywhere"));
    if (QDir::isAbsolutePath(programFolder) && QFileInfo(QDir(programFolder).filePath(QStringLiteral("portable-settings"))).isFile())
        places << QDir(programFolder).filePath(QStringLiteral("Everywhere"));
    bool ok = true;
    for (const QString &place : std::as_const(places)) {
        QDir dir(place);
        if (dir.exists() && !dir.removeRecursively()) {
            ok = false;
            if (error) *error = QStringLiteral("Cannot remove %1").arg(QDir::toNativeSeparators(place));
        }
    }
    return ok;
}

}  // namespace SelfInstall
